#include "player.h"

#include <QCryptographicHash>
#include <QAudioDevice>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif
#include <QJsonObject>
#include <QMediaDevices>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QtConcurrentRun>

#ifdef Q_OS_WIN
#include <mmdeviceapi.h>
#include <objbase.h>

#include <atomic>
#endif

#include <algorithm>
#include <utility>

#include "listeningstats.h"
#include "playbacklog.h"
#include <QPointer>

#ifdef Q_OS_WIN
namespace {
const CLSID kDeviceEnumeratorClsid = {0xBCDE0395, 0xE52F, 0x467C,
                                      {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const IID kDeviceEnumeratorIid = {0xA95664D2, 0x9614, 0x4F35,
                                  {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const IID kNotificationClientIid = {0x7991EEC9, 0x7E89, 0x4D85,
                                    {0x83, 0x90, 0x6C, 0x70, 0x3C, 0xEC, 0x60, 0xC0}};
const IID kUnknownIid = {0x00000000, 0x0000, 0x0000,
                         {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
} // namespace

// Слушатель системных уведомлений WASAPI о смене устройства вывода по
// умолчанию (подключение наушников, Bluetooth-колонки или выбор другого
// устройства в настройках Windows).
//
// QMediaDevices::audioOutputsChanged здесь намеренно не используется:
// перечисление устройств на некоторых системах (виртуальные аудиодрайверы)
// само порождает поток уведомлений об изменении свойств эндпоинтов, и
// реакция на них очередным перечислением зацикливает приложение. Этот
// слушатель реагирует только на смену устройства по умолчанию.
class PlayerAudioDeviceNotifier final : public IMMNotificationClient
{
public:
    explicit PlayerAudioDeviceNotifier(Player *player)
        : m_player(player)
    {
    }

    ~PlayerAudioDeviceNotifier()
    {
        if (m_enumerator) {
            // Отписываемся, пока COM ещё инициализирован: Qt освобождает его
            // позже, в деструкторе QGuiApplication.
            m_enumerator->UnregisterEndpointNotificationCallback(this);
            m_enumerator->Release();
            m_enumerator = nullptr;
        }
    }

    bool start()
    {
        const HRESULT hr = CoCreateInstance(kDeviceEnumeratorClsid, nullptr, CLSCTX_ALL,
                                            kDeviceEnumeratorIid,
                                            reinterpret_cast<void **>(&m_enumerator));
        if (FAILED(hr) || !m_enumerator)
            return false;
        return SUCCEEDED(m_enumerator->RegisterEndpointNotificationCallback(this));
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) override
    {
        if (!object)
            return E_POINTER;
        if (IsEqualIID(riid, kUnknownIid) || IsEqualIID(riid, kNotificationClientIid)) {
            *object = static_cast<IMMNotificationClient *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++m_refCount;
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG refCount = --m_refCount;
        if (refCount == 0)
            delete this;
        return refCount;
    }

    // IMMNotificationClient: нужна только смена устройства по умолчанию.
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override
    {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role,
                                                     LPCWSTR deviceId) override
    {
        Q_UNUSED(role);
        // Реагируем на смену устройства по умолчанию для любой роли
        // (eConsole/eMultimedia/eCommunications): Windows меняет их отдельными
        // вызовами, и на некоторых драйверах приходит не только eMultimedia.
        // Роль Qt не важна: применяется всё равно устройство из её списка.
        if (flow != eRender)
            return S_OK;
        // Всплеск уведомлений (дубли и разные роли) сворачиваем в один вызов.
        if (m_notified.exchange(true))
            return S_OK;

        const QString id = deviceId ? QString::fromWCharArray(deviceId) : QString();

        // Уведомление приходит из потока MMDevAPI, применяем его в GUI-потоке.
        // Если Player будет уничтожен, отложенный вызов отбрасывается.
        QMetaObject::invokeMethod(
            m_player,
            [this, id] {
                m_notified = false;
                m_player->handleDefaultAudioOutputChanged(id);
            },
            Qt::QueuedConnection);
        return S_OK;
    }

private:
    Player *m_player;
    IMMDeviceEnumerator *m_enumerator = nullptr;
    std::atomic<ULONG> m_refCount{1};
    std::atomic<bool> m_notified{false};
};
#endif // Q_OS_WIN

namespace {
// Как часто накопленное время отправляется в хранилище во время
// воспроизведения. Минутная гранулярность достаточна для статистики и
// заметно экономит записи на флеш-память Android.
constexpr int kListeningFlushIntervalMs = 60000;

// Cache files older than this are removed at startup.
constexpr int kMediaCacheMaxAgeDays = 7;
// Upper bound for the whole HLS cache so that a long listening history
// cannot grow it without limit (tracks are ~4 MB each).
constexpr qint64 kMediaCacheMaxBytes = 400LL * 1024 * 1024;

QString hlsUriAttribute(const QString &line)
{
    const QRegularExpression re(QStringLiteral("URI=\"([^\"]+)\""));
    const QRegularExpressionMatch match = re.match(line);
    return match.hasMatch() ? match.captured(1) : QString();
}

// Чистка кэша HLS-треков. Выполняется в фоновом потоке: обход каталога и
// stat() каждого файла — это обращения к флеш-памяти, которые на холодном
// старте Android заметно откладывали бы появление окна.
void cleanupMediaCacheAt(const QString &cacheDir)
{
    QDir dir(cacheDir);
    if (!dir.exists())
        return;

    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime maxAgeCutoff = now.addDays(-kMediaCacheMaxAgeDays);
    // Файл, изменённый только что, может быть текущей загрузкой или
    // воспроизведением — его трогать нельзя.
    const QDateTime inUseCutoff = now.addSecs(-3600);

    QFileInfoList files = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo &file : files) {
        if (file.lastModified() >= inUseCutoff)
            continue;
        // Недокачанный фрагмент после перезапуска бесполезен (его нельзя
        // продолжить), а старые файлы просто занимают место.
        if (file.suffix() == QStringLiteral("part")
            || file.lastModified() < maxAgeCutoff) {
            QFile::remove(file.absoluteFilePath());
        }
    }

    // Держим общий размер кэша в разумных пределах: удаляем самые старые
    // файлы, пока не уложимся в бюджет. Свежие файлы не трогаем.
    files = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    qint64 total = 0;
    for (const QFileInfo &file : files)
        total += file.size();
    if (total <= kMediaCacheMaxBytes)
        return;

    std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) {
        return a.lastModified() < b.lastModified();
    });
    for (const QFileInfo &file : files) {
        if (total <= kMediaCacheMaxBytes)
            break;
        if (file.lastModified() >= inUseCutoff)
            continue;
        total -= file.size();
        QFile::remove(file.absoluteFilePath());
    }
}
} // namespace

#ifdef Q_OS_ANDROID
static QPointer<Player> g_playerInstance;

extern "C" JNIEXPORT void JNICALL
Java_org_somesic_SomeSicActivity_nativeOnMediaAction(JNIEnv *env, jclass, jstring action)
{
    const char *chars = env->GetStringUTFChars(action, nullptr);
    const QString value = chars ? QString::fromUtf8(chars) : QString();
    if (chars)
        env->ReleaseStringUTFChars(action, chars);

    QPointer<Player> player = g_playerInstance;
    if (!player)
        return;
    QMetaObject::invokeMethod(player.data(), [player, value]() {
        if (player)
            player->handleMediaAction(value);
    }, Qt::QueuedConnection);
}

extern "C" JNIEXPORT void JNICALL
Java_org_somesic_SomeSicActivity_nativeOnMediaSeek(JNIEnv *, jclass, jlong positionMs)
{
    QPointer<Player> player = g_playerInstance;
    if (!player)
        return;
    const qint64 pos = static_cast<qint64>(positionMs);
    QMetaObject::invokeMethod(player.data(), [player, pos]() {
        if (player)
            player->seek(pos);
    }, Qt::QueuedConnection);
}
#endif

Player::Player(QObject *parent)
    : QObject(parent)
    , m_audioOutput(this)
    , m_player(this)
{
#ifdef Q_OS_ANDROID
    g_playerInstance = this;
#endif
    m_player.setAudioOutput(&m_audioOutput);
    m_audioOutput.setVolume(1.0);

#ifdef Q_OS_WIN
    // Следуем системному устройству вывода по умолчанию, как обычное
    // Windows-приложение. Когда пользователь подключает наушники или
    // Bluetooth-колонку, Windows делает их устройством по умолчанию.
    // QAudioOutput сам устройство не меняет — оно зафиксировано при
    // создании, поэтому переключаем вручную. На Android этого не делаем:
    // там маршрутизацией звука занимается система.
    m_audioOutputCheckTimer.setSingleShot(true);
    // Qt обновляет кэш устройств примерно через 200 мс после уведомления,
    // поэтому первая проверка выполняется чуть позже. Для Bluetooth/USB
    // устройство может появляться в списке ещё позже — тогда проверка
    // повторяется (см. applyDefaultAudioOutput()).
    m_audioOutputCheckTimer.setInterval(250);
    connect(&m_audioOutputCheckTimer, &QTimer::timeout, this,
            &Player::applyDefaultAudioOutput);

    m_audioDeviceNotifier = new PlayerAudioDeviceNotifier(this);
    if (!m_audioDeviceNotifier->start()) {
        qWarning() << "SomeSic: cannot subscribe to audio endpoint notifications";
        delete m_audioDeviceNotifier;
        m_audioDeviceNotifier = nullptr;
    }
    applyDefaultAudioOutput();
#endif

    m_flushTimer.setInterval(kListeningFlushIntervalMs);
    m_flushTimer.setSingleShot(false);
    connect(&m_flushTimer, &QTimer::timeout, this, &Player::flushListeningTime);

    connect(&m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
                if (state == QMediaPlayer::PlayingState) {
                    if (!m_clockRunning) {
                        m_playClock.start();
                        m_clockRunning = true;
                    }
                    m_flushTimer.start();
                } else {
                    // Сворачиваем реально проигранное время в текущую сессию.
                    if (m_clockRunning) {
                        m_sessionMilliseconds += m_playClock.elapsed();
                        m_clockRunning = false;
                    }
                    m_flushTimer.stop();

                    if (state == QMediaPlayer::PausedState)
                        flushListeningTime();
                }
                emit playbackStateChanged();
                syncSystemMediaControls(true);
            });
    connect(this, &Player::trackChanged, this, [this]() { syncSystemMediaControls(true); });
    connect(&m_player, &QMediaPlayer::positionChanged, this,
            [this](qint64) {
                emit positionChanged();
                syncSystemMediaControls();
            });
    connect(&m_player, &QMediaPlayer::durationChanged, this,
            [this](qint64) {
                emit durationChanged();
                syncSystemMediaControls(true);
            });
    connect(&m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error error, const QString &message) {
                // Пока трек скачивается в кэш, движок уже остановлен, и его
                // ошибки ни на что не влияют: исход определит загрузка.
                if (m_downloading) {
                    logPlaybackIssue(
                            QStringLiteral("media error while downloading, "
                                           "ignored: \"%1\"").arg(message));
                    return;
                }

                // Один и тот же сбой сетевого потока Qt присылает на каждом
                // шаге демуксера: пока доигрывается буфер, сигнал повторяется
                // десятки раз в секунду (в логе — до 150 повторов за 4 с).
                // Обрабатываем сбой один раз за попытку воспроизведения,
                // иначе один обрыв не только показывал бы ошибку, но и
                // перелистывал бы весь плейлист (playNext на каждый повтор),
                // а на конце трека — повторял запрос свежей ссылки у VK.
                if (error != QMediaPlayer::NoError && !m_source.isEmpty()
                    && m_handledErrorSource == m_source) {
                    return;
                }
                if (error != QMediaPlayer::NoError)
                    m_handledErrorSource = m_source;

                // A cached HLS file may be corrupt or use an unsupported
                // codec. Drop it and download it again with a fresh
                // (re-resolved) SoundCloud URL.
                bool retrying = false;
                const QUrl current = m_player.source();
                if (current.isLocalFile() && !m_cacheDir.isEmpty()
                    && current.toLocalFile().startsWith(m_cacheDir + QLatin1Char('/'))
                    && m_cacheRetrySource != m_source) {
                    QFile::remove(current.toLocalFile());
                    const QString source = m_source;
                    if (!source.isEmpty()) {
                        retrying = true;
                        m_cacheRetrySource = source;
                        QTimer::singleShot(0, this, [this, source]() {
                            if (source != m_source)
                                return;
                            m_player.stop();
                            m_player.setSource(QUrl());
                            ensureLocalMedia(source);
                        });
                    }
                }

                // Сетевой поток иногда обрывается в последние секунды трека:
                // демуксер сообщает об ошибке (обычно «Demuxing failed»)
                // вместо чистого конца файла. Для пользователя это обычное
                // окончание песни — переходим к следующей, не показывая
                // ошибку. Допуск нужен потому, что позиция в момент ошибки
                // отстаёт от реального конца файла: демуксер идёт впереди
                // воспроизведения и узнаёт об обрыве заранее. Всё, что не
                // попало в этот допуск, докачивается и доигрывается (см.
                // ниже), поэтому запас можно держать небольшим.
                const qint64 duration = m_player.duration();
                const qint64 position = m_player.position();
                const bool endOfStream = error != QMediaPlayer::NoError
                        && duration > 0 && position > 0
                        && duration - position <= 4000;
                if (endOfStream && !retrying) {
                    qWarning() << "SomeSic: treating playback error as end of track:"
                               << message << position << "/" << duration;
                }

                // Обрыв посреди трека — это не конец песни: сеть или прокси
                // закрыли соединение, а демуксер FFmpeg не умеет продолжать
                // поток (Qt сообщает об ошибке на каждом шаге, пока не
                // кончится буфер, после чего звук просто замирает). Ссылка
                // ещё подписана и действительна, поэтому докачиваем файл в
                // локальный кэш и продолжаем трек с прерванного места.
                const bool networkStream = current.scheme() == QLatin1String("http")
                        || current.scheme() == QLatin1String("https");
                const bool canRecover = !retrying && !endOfStream
                        && error == QMediaPlayer::ResourceError && networkStream
                        && position > 5000
                        && (duration <= 0 || duration - position > 4000)
                        && m_streamRecoveryAttempts < 1;

                logPlaybackIssue(
                        QStringLiteral("media error=%1 \"%2\" pos=%3 dur=%4 "
                                       "status=%5 state=%6 endOfTrack=%7 "
                                       "recovering=%8 attempt=%9 retrying=%10 "
                                       "loading=%11 source=%12 "
                                       "playerSource=%13")
                                .arg(int(error))
                                .arg(message)
                                .arg(position)
                                .arg(duration)
                                .arg(int(m_player.mediaStatus()))
                                .arg(int(m_player.playbackState()))
                                .arg(endOfStream ? 1 : 0)
                                .arg(canRecover ? 1 : 0)
                                .arg(m_streamRecoveryAttempts)
                                .arg(retrying ? 1 : 0)
                                .arg(m_loadingTrack ? 1 : 0)
                                .arg(m_source)
                                .arg(current.toString()));

                if (canRecover) {
                    // Сессию прослушивания не закрываем: трек тот же и
                    // продолжается с прерванного места.
                    recoverNetworkStream(position);
                    return;
                }

                if (!retrying && !endOfStream) {
                    setErrorText(message);
                    // Удалённые каталоги (VK) могут обновить истёкшую
                    // подписанную ссылку и повторить запуск. Сброс ошибки
                    // произойдёт автоматически в Player::play().
                    if (error != QMediaPlayer::NoError && !message.isEmpty())
                        emit playbackFailed(m_source);
                } else if (endOfStream) {
                    setErrorText({});
                }
                endListeningSession();
                emit playbackStateChanged();

                // playNext() перезапускает QMediaPlayer, поэтому вызываем его
                // вне обработчика errorOccurred.
                if (endOfStream && !retrying)
                    QTimer::singleShot(0, this, [this]() { playNext(); });
            });
    connect(&m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                if (status == QMediaPlayer::EndOfMedia)
                    playNext();

                // Продолжение после обрыва потока: перемотка возможна только
                // когда демуксер уже открыл источник (во время LoadingMedia
                // QMediaPlayer игнорирует setPosition).
                if (m_pendingResumePosition > 0
                    && (status == QMediaPlayer::LoadedMedia
                        || status == QMediaPlayer::BufferedMedia
                        || status == QMediaPlayer::BufferingMedia
                        || status == QMediaPlayer::StalledMedia)) {
                    const qint64 target = m_pendingResumePosition;
                    m_pendingResumePosition = 0;
                    logPlaybackIssue(QStringLiteral("resume at %1 ms").arg(target));
                    m_player.setPosition(target);
                }
            });

    // На Android при уходе в фон процесс может быть убит без вызова
    // деструкторов, поэтому сохраняемся сразу.
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state == Qt::ApplicationActive) {
#ifdef Q_OS_ANDROID
                        // Некоторые Android-оболочки ставят воспроизведение на
                        // паузу при уходе приложения в фон. Возобновляем только
                        // тот трек, который реально играл до сворачивания, чтобы
                        // не отменять явную паузу/остановку пользователя.
                        if (m_resumePlaybackOnBackground
                            && m_player.playbackState() == QMediaPlayer::PausedState
                            && !m_source.isEmpty() && !m_loadingTrack) {
                            m_player.play();
                        }
                        m_resumePlaybackOnBackground = false;
#endif
                        return;
                    }
                    flushListeningTime();
                    if (m_listeningStats)
                        m_listeningStats->saveNow();
#ifdef Q_OS_ANDROID
                    // Запоминаем подлинно играющее состояние: в фоне служба
                    // воспроизведения продолжает играть, а паузу пользователя
                    // трогать не нужно.
                    m_resumePlaybackOnBackground =
                            m_player.playbackState() == QMediaPlayer::PlayingState
                            && !m_source.isEmpty() && !m_loadingTrack;
                    if (m_resumePlaybackOnBackground) {
                        QTimer::singleShot(300, this, [this]() {
                            if (m_resumePlaybackOnBackground
                                && m_player.playbackState() == QMediaPlayer::PausedState
                                && !m_source.isEmpty() && !m_loadingTrack) {
                                m_player.play();
                            }
                        });
                    }
#endif
                });
    }

    m_network.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);

    // Каталог создаётся синхронно (это дешёво), а обход и удаление старых
    // файлов уходят в пул потоков, чтобы не задерживать первый кадр на Android.
    const QString cacheDir = mediaCacheDir();
    (void)QtConcurrent::run([cacheDir]() { cleanupMediaCacheAt(cacheDir); });
}

Player::~Player()
{
#ifdef Q_OS_ANDROID
    if (g_playerInstance == this)
        g_playerInstance = nullptr;
#endif
#ifdef Q_OS_WIN
    m_audioOutputCheckTimer.stop();
    delete m_audioDeviceNotifier;
    m_audioDeviceNotifier = nullptr;
#endif
    cancelDownload();
    endListeningSession();
    if (m_listeningStats)
        m_listeningStats->saveNow();
}

void Player::setListeningStats(ListeningStats *stats)
{
    if (m_listeningStats == stats)
        return;

    endListeningSession();
    m_listeningStats = stats;
}

#ifdef Q_OS_WIN
void Player::handleDefaultAudioOutputChanged(const QString &deviceId)
{
    // Запоминаем, на какое устройство переключилась Windows, и запускаем
    // проверку. Устройство ищем по id, а не через defaultAudioOutput():
    // если Qt ещё не увидел новый эндпоинт, defaultAudioOutput() вернёт
    // первое устройство из списка, и переключение будет потеряно.
    m_pendingAudioOutputId = deviceId;
    // Bluetooth/USB-эндпоинт может появляться в списке Qt с задержкой,
    // поэтому повторяем проверку примерно 10 секунд.
    m_audioOutputRetriesLeft = 40;
    m_audioOutputCheckTimer.start();
}

void Player::applyDefaultAudioOutput()
{
    QAudioDevice target;
    const QList<QAudioDevice> outputs = QMediaDevices::audioOutputs();
    if (!m_pendingAudioOutputId.isEmpty()) {
        for (const QAudioDevice &candidate : outputs) {
            if (candidate.id() == m_pendingAudioOutputId) {
                target = candidate;
                break;
            }
        }
    }

    if (target.isNull()) {
        // Новый эндпоинт ещё не появился в списке — повторяем проверку.
        if (m_audioOutputRetriesLeft > 0) {
            --m_audioOutputRetriesLeft;
            m_audioOutputCheckTimer.start();
            return;
        }
        // Устройство так и не появилось. Запасной вариант — системное
        // устройство по умолчанию, но только если Qt действительно помечает
        // его как default: без этой метки defaultAudioOutput() возвращает
        // просто первое устройство в списке.
        const QAudioDevice fallback = QMediaDevices::defaultAudioOutput();
        if (fallback.isNull() || !fallback.isDefault())
            return;
        target = fallback;
    }

    m_pendingAudioOutputId.clear();
    m_audioOutputRetriesLeft = 0;

    // QAudioDevice сравнивается по идентификатору эндпоинта, поэтому лишних
    // переключений (и щелчков в звуке) не будет.
    if (target == m_audioOutput.device())
        return;

    // QMediaPlayer (FFmpeg-бэкенд) пересоздаёт аудиосink на новом устройстве,
    // сохраняя позицию воспроизведения, поэтому переключать можно на лету.
    qInfo() << "SomeSic: audio output device changed to" << target.description();
    m_audioOutput.setDevice(target);
}
#endif

void Player::setPlaylist(const QVector<Song> &songs)
{
    m_playlist = songs;
    m_currentIndex = m_source.isEmpty() ? -1 : indexOfSource(m_source);
    rebuildQueue(/*anchorCurrent=*/true);
    emit upcomingSongsChanged();
}

void Player::setShuffleEnabled(bool enabled)
{
    if (m_shuffleEnabled == enabled)
        return;
    m_shuffleEnabled = enabled;
    // Якорь удерживает текущую песню на месте «сейчас играет»,
    // поэтому список следующих всегда = N-1 (или 0, если ничего не играет).
    rebuildQueue(/*anchorCurrent=*/true);
    emit shuffleEnabledChanged();
    emit upcomingSongsChanged();
}

void Player::toggleShuffle()
{
    setShuffleEnabled(!m_shuffleEnabled);
}

void Player::rebuildQueue(bool anchorCurrent)
{
    m_playQueue.clear();
    m_queuePosition = -1;

    if (m_playlist.isEmpty())
        return;

    const bool hasCurrent = anchorCurrent
                            && m_currentIndex >= 0
                            && m_currentIndex < m_playlist.size();

    m_playQueue.reserve(m_playlist.size());

    if (m_shuffleEnabled) {
        // 1) Текущая песня — в начало (если её нужно удержать).
        if (hasCurrent) {
            m_playQueue.append(m_currentIndex);
            m_queuePosition = 0;
        }

        // 2) Остальные — в отдельный буфер и Fisher–Yates.
        QVector<int> rest;
        rest.reserve(m_playlist.size() - (hasCurrent ? 1 : 0));
        for (int i = 0; i < m_playlist.size(); ++i) {
            if (hasCurrent && i == m_currentIndex)
                continue;
            rest.append(i);
        }

        for (int i = rest.size() - 1; i > 0; --i) {
            const int j = int(QRandomGenerator::global()->bounded(i + 1));
            if (i != j)
                std::swap(rest[i], rest[j]);
        }

        m_playQueue.append(rest);
    } else {
        // Линейный порядок. В этом режиме позиция текущей всегда
        // равна её индексу в плейлисте — количество «следующих»
        // детерминировано и совпадает с ожиданиями пользователя.
        m_playQueue.resize(m_playlist.size());
        for (int i = 0; i < m_playlist.size(); ++i)
            m_playQueue[i] = i;

        if (m_currentIndex >= 0 && m_currentIndex < m_playlist.size())
            m_queuePosition = m_currentIndex;
    }
}

QVariantList Player::upcomingSongs() const
{
    QVariantList result;

    // Панель очереди отображается только при player.hasTrack (см. QML),
    // значит текущая песня гарантированно есть. Если её вдруг нет
    // (плейлист заменили ресканом, а source не найден) — пустой список,
    // QML покажет «Нет следующих песен»; это корректное состояние.
    if (m_playQueue.isEmpty() || m_queuePosition < 0)
        return result;

    result.reserve(m_playQueue.size() - m_queuePosition - 1);
    for (int i = m_queuePosition + 1; i < m_playQueue.size(); ++i) {
        const int index = m_playQueue.at(i);
        if (index < 0 || index >= m_playlist.size())
            continue;

        const Song &song = m_playlist.at(index);
        QVariantMap map;
        map.insert(QStringLiteral("title"), song.title);
        map.insert(QStringLiteral("artist"), song.artist);
        map.insert(QStringLiteral("source"), song.source);
        result.append(map);
    }
    return result;
}

void Player::play(const QString &source, const QString &title, const QString &artist)
{
    if (source.isEmpty())
        return;

    setErrorText({});
    resetStreamRecovery();

    const int index = indexOfSource(source);
    if (index < 0) {
        // Песня не из плейлиста (например, прямой вызов) — играем без очереди.
        const bool sourceChanged = source != m_source;
        const bool startFresh = sourceChanged || !m_sessionActive
                                || m_player.playbackState() != QMediaPlayer::PausedState;

        if (sourceChanged) {
            m_source = source;
            m_title = title;
            m_artist = artist;
            m_cacheRetrySource.clear();
            startListeningSession(m_source, m_title, m_artist);
            emit trackChanged();
        } else if (startFresh) {
            startListeningSession(m_source, m_title, m_artist);
        }

        startPlayback(source, startFresh);
        return;
    }

    const int position = m_playQueue.indexOf(index);
    if (position < 0)
        return;

    playQueuePosition(position, false);
}

void Player::playQueuePosition(int position, bool restart)
{
    if (position < 0 || position >= m_playQueue.size())
        return;

    const int index = m_playQueue.at(position);
    if (index < 0 || index >= m_playlist.size())
        return;

    const Song &song = m_playlist.at(index);
    setErrorText({});
    resetStreamRecovery();
    m_queuePosition = position;
    m_currentIndex = index;

    const bool sourceChanged = song.source != m_source;
    const bool startFresh = restart || sourceChanged || !m_sessionActive
                            || m_player.playbackState() != QMediaPlayer::PausedState;

    if (sourceChanged) {
        m_source = song.source;
        m_title = song.title;
        m_artist = song.artist;
        m_cacheRetrySource.clear();
    }

    // Принудительный restart (next/prev), смена трека или запуск
    // с начала — новая сессия прослушивания с позиции 0.
    // Пауза того же трека продолжает уже начатую сессию.
    if (startFresh)
        startListeningSession(m_source, m_title, m_artist);

    if (sourceChanged)
        emit trackChanged();

    startPlayback(song.source, startFresh);
    emit upcomingSongsChanged();
}

void Player::playIndex(int index, bool restart)
{
    if (index < 0 || index >= m_playlist.size())
        return;

    const int position = m_playQueue.indexOf(index);
    if (position < 0)
        return;

    playQueuePosition(position, restart);
}

void Player::playNext()
{
    if (m_playQueue.isEmpty() || m_queuePosition < 0) {
        if (m_player.mediaStatus() == QMediaPlayer::EndOfMedia) {
            endListeningSession();
            m_player.setPosition(0);
        }
        return;
    }

    if (m_queuePosition + 1 >= m_playQueue.size()) {
        if (m_shuffleEnabled && m_playQueue.size() > 1) {
            // Конец shuffle-цикла. Делаем полную перетасовку БЕЗ anchor,
            // чтобы не зацикливаться на только что сыгравшей песне.
            const int endedIndex = m_currentIndex;
            m_currentIndex = -1;
            rebuildQueue(/*anchorCurrent=*/false);

            // Если тасовка случайно поставила закончившуюся песню в начало —
            // перекидываем её в конец, чтобы она не повторилась сразу.
            if (!m_playQueue.isEmpty()
                && m_playQueue.first() == endedIndex
                && m_playQueue.size() > 1) {
                m_playQueue.move(0, m_playQueue.size() - 1);
            }

            playQueuePosition(0, true);
            return;
        }
        endListeningSession();
        m_player.stop();
        m_player.setPosition(0);
        return;
    }

    playQueuePosition(m_queuePosition + 1, true);
}

void Player::stop()
{
    if (m_player.playbackState() == QMediaPlayer::StoppedState
        && m_player.mediaStatus() == QMediaPlayer::NoMedia)
        return;

    m_player.stop();
    cancelDownload();
    endListeningSession();
    emit playbackStateChanged();
    syncSystemMediaControls();
}

void Player::playPrevious()
{
    if (m_playQueue.isEmpty() || m_queuePosition < 0) {
        if (!m_source.isEmpty())
            m_player.setPosition(0);
        return;
    }

    if (m_queuePosition == 0) {
        m_player.setPosition(0);
        return;
    }

    playQueuePosition(m_queuePosition - 1, true);
}

void Player::togglePlayPause()
{
    if (m_source.isEmpty() || m_loadingTrack)
        return;

    switch (m_player.playbackState()) {
    case QMediaPlayer::PlayingState:
        m_player.pause();
        break;
    case QMediaPlayer::PausedState:
        if (!m_sessionActive)
            startListeningSession(m_source, m_title, m_artist);
        m_player.play();
        break;
    case QMediaPlayer::StoppedState:
        if (m_player.mediaStatus() == QMediaPlayer::EndOfMedia)
            m_player.setPosition(0);
        if (!m_sessionActive)
            startListeningSession(m_source, m_title, m_artist);
        m_player.play();
        break;
    }
}

void Player::seek(qint64 position)
{
    if (m_source.isEmpty())
        return;
    m_player.setPosition(qMax<qint64>(0, position));
}

bool Player::isHlsSource(const QString &source)
{
    if (!source.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
        && !source.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
        return false;
    }
    const QString path = QUrl(source).path().toLower();
    return path.endsWith(QStringLiteral(".m3u8"))
           || source.contains(QStringLiteral(".m3u8"), Qt::CaseInsensitive);
}

QString Player::mediaCacheDir()
{
    if (!m_cacheDir.isEmpty())
        return m_cacheDir;

    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty())
        base = QDir::tempPath();

    QDir dir(base + QStringLiteral("/soundcloud-hls"));
    if (!dir.exists())
        dir.mkpath(QStringLiteral("."));
    m_cacheDir = dir.absolutePath();
    return m_cacheDir;
}

QString Player::cachedMediaPath(const QString &source)
{
    const QUrl url(source);
    const QByteArray key = url.host().toUtf8() + '|' + url.path().toUtf8();
    const QByteArray hash =
        QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex();
    return mediaCacheDir() + QLatin1Char('/') + QString::fromLatin1(hash)
           + QStringLiteral(".mp4");
}

void Player::setLoadingTrack(bool loading)
{
    if (m_loadingTrack == loading)
        return;
    m_loadingTrack = loading;
    emit loadingTrackChanged();
}

void Player::resetDownloadState()
{
    if (m_downloadReply) {
        m_downloadReply->disconnect(this);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }

    if (m_downloadFile.isOpen())
        m_downloadFile.close();
    if (!m_downloadPartPath.isEmpty()) {
        QFile::remove(m_downloadPartPath);
        m_downloadPartPath.clear();
    }

    m_downloading = false;
    m_downloadSource.clear();
    m_downloadPath.clear();
    m_downloadMediaUrl.clear();
    m_downloadSegments.clear();
    m_downloadMap = QUrl();
    m_downloadIndex = 0;
}

void Player::cancelDownload()
{
    ++m_downloadGeneration;
    resetDownloadState();
    setLoadingTrack(false);
}

void Player::startPlayback(const QString &source, bool restart)
{
    logPlaybackIssue(QStringLiteral("play \"%1 - %2\" restart=%3 source=%4")
                             .arg(m_title, m_artist)
                             .arg(restart ? 1 : 0)
                             .arg(source));

    // Новая попытка воспроизведения: сбой этого источника ещё не обработан.
    m_handledErrorSource.clear();

    const QString refresh = refreshUrlForSource(source);
    const QUrl sourceUrl = urlFromSource(source);
    const bool remote = sourceUrl.scheme() == QLatin1String("http")
            || sourceUrl.scheme() == QLatin1String("https");
    // Сетевые треки сначала целиком скачиваются в кэш. Причина не только в
    // перемотке: прокси на этой сети рвёт долгие соединения (в журнале —
    // примерно через две минуты потока), поэтому поток доживает до конца
    // только у коротких треков. Загрузка через QNetworkAccessManager идёт
    // короткими соединениями, занимает секунды, и с диска трек доигрывает
    // без обрывов.
    if (isHlsSource(source) || !refresh.isEmpty() || remote) {
        const QString cacheKey = refresh.isEmpty() ? source : refresh;
        const QString cached = cachedMediaPath(cacheKey);
        const QFileInfo info(cached);
        if (info.exists() && info.size() > 4096) {
            // The whole track already lives in the local cache. Seeking in
            // a regular file is instant and reliable.
            cancelDownload();
            const QUrl local = QUrl::fromLocalFile(cached);
            if (m_player.source() != local) {
                m_player.stop();
                m_player.setSource(local);
            }
            if (restart)
                m_player.setPosition(0);
            m_player.play();
            return;
        }

        // SoundCloud only offers HLS, and Qt's FFmpeg HLS demuxer freezes
        // when seeking (especially to the middle of a track). Download the
        // track into one local fMP4 file first, then play it from disk.
        if (m_player.playbackState() != QMediaPlayer::StoppedState)
            m_player.stop();
        m_player.setSource(QUrl());
        ensureLocalMedia(source);
        return;
    }

    cancelDownload();

    const QUrl url = urlFromSource(source);
    // QMediaPlayer::setSource() игнорирует источник, который уже установлен,
    // а play() без загруженного движка ничего не делает. Если предыдущая
    // попытка открыть этот же адрес завершилась ошибкой (например, VK
    // вернул тот же подписанный адрес после сбоя), источник нужно сбросить,
    // иначе повторный запуск молча не сработает.
    if (m_player.source() == url && m_player.error() != QMediaPlayer::NoError)
        m_player.setSource(QUrl());
    if (m_player.source() != url) {
        m_player.stop();
        m_player.setSource(url);
    }
    if (restart)
        m_player.setPosition(0);
    m_player.play();
}

void Player::resetStreamRecovery()
{
    m_streamRecoveryAttempts = 0;
    m_pendingResumePosition = 0;
    m_handledErrorSource.clear();
}

void Player::recoverNetworkStream(qint64 position)
{
    const QString source = m_source;
    if (source.isEmpty() || position <= 0)
        return;

    ++m_streamRecoveryAttempts;
    m_handledErrorSource = source;

    // Продолжать прерванный HTTP-поток бессмысленно: демуксер FFmpeg после
    // ошибки мёртв, а перемотка внутри заново открытого потока снова
    // упирается в тот же обрыв. Надёжнее один раз скачать файл целиком через
    // QNetworkAccessManager (он ходит через системный прокси, перебирает
    // адреса DNS и сообщает об ошибке вместо зависания) и доиграть трек с
    // диска — уже без участия сети.
    logPlaybackIssue(
            QStringLiteral("recovering \"%1 - %2\" from %3 ms (attempt %4, cache)")
                    .arg(m_title, m_artist)
                    .arg(position)
                    .arg(m_streamRecoveryAttempts));

    // Перезапуск внутри обработчика errorOccurred нельзя: QMediaPlayer
    // разрушает движок, из сигнала которого мы пришли.
    QTimer::singleShot(0, this, [this, source, position]() {
        if (source != m_source)
            return;

        m_player.stop();
        m_player.setSource(QUrl());
        // Позиция применяется, когда новый источник откроется
        // (см. обработчик mediaStatusChanged).
        m_pendingResumePosition = position;
        ensureLocalMedia(source);
    });
}

void Player::ensureLocalMedia(const QString &source)
{
    if (source.isEmpty())
        return;

    if (m_downloading && m_downloadSource == source)
        return;

    cancelDownload();
    m_handledErrorSource.clear();

    const QString refresh = refreshUrlForSource(source);
    const QString path = cachedMediaPath(refresh.isEmpty() ? source : refresh);
    const QFileInfo info(path);
    if (info.exists() && info.size() > 4096) {
        applyLocalMedia(source, path);
        return;
    }

    m_downloadSource = source;
    m_downloadPath = path;
    m_downloading = true;
    setLoadingTrack(true);
    // Для SoundCloud начинаем со стабильного locator: он отвечает JSON с
    // подписанной ссылкой, срок жизни которой — всего несколько минут.
    // Поэтому ссылку получаем здесь, прямо перед загрузкой трека.
    fetchHlsPlaylist(source, refresh.isEmpty() ? source : refresh, 0);
}

void Player::fetchHlsPlaylist(const QString &source, const QString &playlistUrl, int depth)
{
    const quint64 generation = m_downloadGeneration;

    QNetworkRequest request{QUrl(playlistUrl)};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);

    QNetworkReply *reply = m_network.get(request);
    m_downloadReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, source, depth, generation]() {
        m_downloadReply = nullptr;
        reply->deleteLater();
        if (generation != m_downloadGeneration || !m_downloading)
            return;

        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "SomeSic: HLS playlist request failed:" << reply->errorString()
                       << reply->url().toString();
            failLocalMedia(source);
            return;
        }

        const QByteArray body = reply->readAll();
        const QString contentType =
            reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        if (contentType.startsWith(QStringLiteral("audio/"))
            && !contentType.contains(QStringLiteral("mpegurl"))) {
            // Прогрессивный поток (MP3/OGG, в том числе треки VK): сохраняем
            // его в кэш целиком. С диска воспроизведение не оборвётся сетевой
            // ошибкой, а перемотка работает мгновенно.
            saveDirectMedia(source, body);
            return;
        }

        const QString text = QString::fromUtf8(body).trimmed();
        if (!text.contains(QStringLiteral("#EXTM3U"))) {
            // SoundCloud transcoding locators answer with JSON {"url": ...},
            // where the signed media URL lives only a few minutes. Resolve it
            // now, immediately before the track is downloaded.
            if (depth < 2) {
                const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
                QString mediaUrl;
                if (doc.isObject())
                    mediaUrl = doc.object().value(QStringLiteral("url")).toString();
                if (mediaUrl.isEmpty() && text.startsWith(QStringLiteral("http"),
                                                          Qt::CaseInsensitive))
                    mediaUrl = text.section(QLatin1Char('\n'), 0, 0).trimmed();
                if (!mediaUrl.isEmpty()) {
                    m_downloadMediaUrl = mediaUrl;
                    fetchHlsPlaylist(source, mediaUrl, depth + 1);
                    return;
                }
            }
            // Не плейлист и не ссылка: некоторые CDN отдают сам медиафайл с
            // невнятным Content-Type (application/octet-stream). Если ответ не
            // похож на текст, сохраняем его как медиа и играем с диска.
            if (body.size() > 4096 && !contentType.startsWith(QStringLiteral("text/"))
                && !text.startsWith(QLatin1Char('{'))
                && !text.startsWith(QLatin1Char('['))) {
                saveDirectMedia(source, body);
                return;
            }
            qWarning() << "SomeSic: HLS playlist is not an m3u8:" << reply->url().toString();
            failLocalMedia(source);
            return;
        }

        // Encrypted or byte-range playlists need a real HLS demuxer. Fall
        // back to online playback instead of writing a broken file.
        if (text.contains(QStringLiteral("#EXT-X-KEY"))
            || text.contains(QStringLiteral("#EXT-X-BYTERANGE"))) {
            qWarning() << "SomeSic: encrypted/byte-range HLS is not cached";
            failLocalMedia(source);
            return;
        }

        const QUrl baseUrl = reply->url();
        const QStringList lines = text.split(QLatin1Char('\n'));

        if (text.contains(QStringLiteral("#EXT-X-STREAM-INF"))) {
            // Master playlist: pick the highest-bandwidth variant.
            QUrl best;
            qint64 bestBandwidth = -1;
            for (int i = 0; i < lines.size(); ++i) {
                const QString line = lines.at(i).trimmed();
                if (!line.startsWith(QStringLiteral("#EXT-X-STREAM-INF:")))
                    continue;

                qint64 bandwidth = 0;
                const QRegularExpression re(QStringLiteral("BANDWIDTH=(\\d+)"));
                const QRegularExpressionMatch match = re.match(line);
                if (match.hasMatch())
                    bandwidth = match.captured(1).toLongLong();

                for (int j = i + 1; j < lines.size(); ++j) {
                    const QString candidate = lines.at(j).trimmed();
                    if (candidate.isEmpty() || candidate.startsWith(QLatin1Char('#')))
                        continue;
                    if (bandwidth > bestBandwidth) {
                        bestBandwidth = bandwidth;
                        best = baseUrl.resolved(QUrl(candidate));
                    }
                    break;
                }
            }

            if (best.isEmpty() || depth >= 2) {
                qWarning() << "SomeSic: HLS master playlist has no usable variant:"
                           << reply->url().toString();
                failLocalMedia(source);
                return;
            }
            fetchHlsPlaylist(source, best.toString(), depth + 1);
            return;
        }

        QUrl mapUrl;
        QVector<QUrl> segments;
        segments.reserve(lines.size());
        for (const QString &rawLine : lines) {
            const QString line = rawLine.trimmed();
            if (line.isEmpty())
                continue;
            if (line.startsWith(QStringLiteral("#EXT-X-MAP:"))) {
                const QString uri = hlsUriAttribute(line);
                if (!uri.isEmpty())
                    mapUrl = baseUrl.resolved(QUrl(uri));
            } else if (!line.startsWith(QLatin1Char('#'))) {
                segments.append(baseUrl.resolved(QUrl(line)));
            }
        }

        if (segments.isEmpty()) {
            qWarning() << "SomeSic: HLS playlist has no segments:" << reply->url().toString();
            failLocalMedia(source);
            return;
        }

        startHlsSegments(source, baseUrl, mapUrl, segments);
    });
}

void Player::startHlsSegments(const QString &source, const QUrl &baseUrl,
                              const QUrl &mapUrl, const QVector<QUrl> &segments)
{
    Q_UNUSED(baseUrl);

    m_downloadPartPath = m_downloadPath + QStringLiteral(".part");
    m_downloadFile.setFileName(m_downloadPartPath);
    if (!m_downloadFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qWarning() << "SomeSic: cannot open HLS cache file:" << m_downloadPath
                   << m_downloadFile.errorString();
        failLocalMedia(source);
        return;
    }

    m_downloadSegments = segments;
    m_downloadMap = mapUrl;
    m_downloadIndex = 0;

    // The init segment carries codec metadata; it must be the first bytes
    // of the resulting fMP4 file.
    if (!mapUrl.isEmpty())
        m_downloadSegments.prepend(mapUrl);

    downloadNextSegment();
}

void Player::downloadNextSegment()
{
    if (!m_downloading)
        return;

    if (m_downloadIndex >= m_downloadSegments.size()) {
        const QString source = m_downloadSource;
        const QString path = m_downloadPath;
        const QString partPath = m_downloadPartPath;
        m_downloadFile.close();

        if (QFile::exists(path) && !QFile::remove(path)) {
            qWarning() << "SomeSic: cannot replace HLS cache file:" << path;
            QFile::remove(partPath);
            failLocalMedia(source);
            return;
        }
        if (partPath.isEmpty() || !QFile::rename(partPath, path)) {
            qWarning() << "SomeSic: HLS cache rename failed:" << partPath << "->" << path;
            QFile::remove(partPath);
            failLocalMedia(source);
            return;
        }

        m_downloadPartPath.clear();
        resetDownloadState();
        setLoadingTrack(false);
        applyLocalMedia(source, path);
        return;
    }

    const quint64 generation = m_downloadGeneration;
    const QString source = m_downloadSource;
    QNetworkRequest request{m_downloadSegments.at(m_downloadIndex)};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);

    QNetworkReply *reply = m_network.get(request);
    m_downloadReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, source, generation]() {
        m_downloadReply = nullptr;
        reply->deleteLater();
        if (generation != m_downloadGeneration || !m_downloading)
            return;

        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "SomeSic: HLS segment failed:" << reply->errorString()
                       << reply->url().toString();
            failLocalMedia(source);
            return;
        }

        const QByteArray data = reply->readAll();
        if (data.isEmpty() || m_downloadFile.write(data) != data.size()) {
            qWarning() << "SomeSic: HLS segment write failed:" << reply->url().toString()
                       << m_downloadFile.errorString();
            failLocalMedia(source);
            return;
        }

        ++m_downloadIndex;
        downloadNextSegment();
    });
}

void Player::applyLocalMedia(const QString &source, const QString &path)
{
    if (source != m_source || path.isEmpty())
        return;

    m_handledErrorSource.clear();
    const QUrl local = QUrl::fromLocalFile(path);
    if (m_player.source() != local)
        m_player.setSource(local);
    m_player.play();
}

void Player::saveDirectMedia(const QString &source, const QByteArray &data)
{
    if (data.size() <= 4096) {
        qWarning() << "SomeSic: progressive stream is empty or too small:"
                   << source << data.size();
        failLocalMedia(source);
        return;
    }

    const QString partPath = m_downloadPath + QStringLiteral(".part");
    QFile part(partPath);
    if (!part.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || part.write(data) != data.size()) {
        qWarning() << "SomeSic: cannot write media cache file:" << partPath
                   << part.errorString();
        part.close();
        QFile::remove(partPath);
        failLocalMedia(source);
        return;
    }
    part.close();

    const QString path = m_downloadPath;
    if (QFile::exists(path) && !QFile::remove(path)) {
        QFile::remove(partPath);
        failLocalMedia(source);
        return;
    }
    if (!QFile::rename(partPath, path)) {
        QFile::remove(partPath);
        failLocalMedia(source);
        return;
    }

    logPlaybackIssue(QStringLiteral("cached %1 bytes: %2").arg(data.size()).arg(source));
    resetDownloadState();
    setLoadingTrack(false);
    applyLocalMedia(source, path);
}

void Player::failLocalMedia(const QString &source)
{
    qWarning() << "SomeSic: media cache failed, falling back to online stream:" << source;
    // The freshest signed media URL (if we managed to resolve one) must
    // survive the download-state reset below.
    const QString remote = m_downloadMediaUrl;
    // Прямой адрес (например, MP3 от VK) можно попробовать играть онлайн;
    // для SoundCloud-locator без разрешённой ссылки это бессмысленно.
    const bool canStreamSource =
            isHlsSource(source) || refreshUrlForSource(source).isEmpty();

    resetDownloadState();
    setLoadingTrack(false);

    // Fallback: let QMediaPlayer play the online stream. Sequential playback
    // works; only seeking is limited on this path.
    if (!source.isEmpty() && source == m_source) {
        const QString fallback =
            !remote.isEmpty() ? remote
                              : (canStreamSource ? source : QString());
        if (!fallback.isEmpty()) {
            m_player.setSource(QUrl(fallback));
            m_player.play();
            return;
        }
    }

    setErrorText(tr("Не удалось загрузить трек. "
                    "Проверьте подключение к интернету и повторите попытку."));
    // Подписанная ссылка VK могла истечь: у сетевого источника есть шанс
    // получить свежую (см. VkClient::refreshTrackUrl).
    logPlaybackIssue(QStringLiteral("media cache failed: %1").arg(source));
    if (!source.isEmpty())
        emit playbackFailed(source);
}

int Player::indexOfSource(const QString &source) const
{
    for (int i = 0; i < m_playlist.size(); ++i) {
        if (m_playlist.at(i).source == source)
            return i;
    }
    return -1;
}

QString Player::refreshUrlForSource(const QString &source) const
{
    if (source.isEmpty())
        return {};

    for (const Song &song : m_playlist) {
        if (song.source == source)
            return song.refreshSource;
    }
    return {};
}

void Player::setErrorText(const QString &text)
{
    if (m_errorText == text)
        return;

    m_errorText = text;
    if (!text.isEmpty())
        qWarning() << "SomeSic: playback error:" << text;
    emit errorTextChanged();
}

QUrl Player::urlFromSource(const QString &source)
{
    if (source.contains(QStringLiteral("://")))
        return QUrl(source);
    return QUrl::fromLocalFile(source);
}

void Player::stopListeningClock()
{
    if (m_clockRunning) {
        m_sessionMilliseconds += m_playClock.elapsed();
        m_clockRunning = false;
    }
    m_flushTimer.stop();
}

void Player::flushListeningTime()
{
    if (m_clockRunning)
        m_sessionMilliseconds += m_playClock.restart();

    // Qualify first so the same flush can persist accumulated time.
    maybeQualifySession();

    // Persist listening time only for sessions that qualified (Last.fm rule).
    if (m_listeningStats && m_sessionActive && m_sessionCounted
        && !m_sessionSource.isEmpty() && m_sessionMilliseconds > 0) {
        m_listeningStats->addListeningTime(m_sessionSource, m_sessionMilliseconds,
                                           m_sessionRefreshSource);
        m_sessionMilliseconds = 0;
    }
}

void Player::handleMediaAction(const QString &action)
{
    const QString a = action.trimmed().toLower();
    const bool isPlaying = m_player.playbackState() == QMediaPlayer::PlayingState;
    if (a == QStringLiteral("play")) {
        if (!isPlaying)
            togglePlayPause();
    } else if (a == QStringLiteral("pause")) {
        if (isPlaying)
            togglePlayPause();
    } else if (a == QStringLiteral("toggle")) {
        togglePlayPause();
    } else if (a == QStringLiteral("next")) {
        playNext();
    } else if (a == QStringLiteral("previous") || a == QStringLiteral("prev")) {
        playPrevious();
    } else if (a == QStringLiteral("stop")) {
        stop();
    }
}

void Player::syncSystemMediaControls(bool force)
{
#ifdef Q_OS_ANDROID
    if (QNativeInterface::QAndroidApplication::sdkVersion() < 21)
        return;

    const bool active = !m_source.isEmpty();
    const bool playing = m_player.playbackState() == QMediaPlayer::PlayingState;
    const qint64 position = m_player.position();
    const qint64 duration = m_player.duration();
    const QString title = m_title.isEmpty() ? QStringLiteral("SomeSic") : m_title;
    const QString artist = m_artist;

    // Position updates arrive frequently; throttle Android notification/session sync.
    // Always sync on important state transitions (force), track changes, play/pause,
    // duration changes, or when position jumped (seek).
    const bool stateChanged = (playing != m_lastAndroidSyncPlaying)
            || (m_source != m_lastAndroidSyncSource)
            || (duration != m_lastAndroidSyncDuration);
    const bool seeked = !stateChanged && m_lastAndroidSyncPosition >= 0
            && qAbs(position - m_lastAndroidSyncPosition) > 2500;
    const bool periodic = !stateChanged && !seeked
            && (m_lastAndroidSyncPosition < 0
                || qAbs(position - m_lastAndroidSyncPosition) >= 5000);
    if (!force && !stateChanged && !seeked && !periodic)
        return;

    m_lastAndroidSyncPlaying = playing;
    m_lastAndroidSyncPosition = position;
    m_lastAndroidSyncDuration = duration;
    m_lastAndroidSyncSource = m_source;

    QJniObject::callStaticMethod<void>(
            "org/somesic/SomeSicActivity",
            "setPlaybackState",
            "(ZLjava/lang/String;Ljava/lang/String;ZJJ)V",
            active,
            QJniObject::fromString(title).object<jstring>(),
            QJniObject::fromString(artist).object<jstring>(),
            playing,
            static_cast<jlong>(qMax<qint64>(0, position)),
            static_cast<jlong>(duration > 0 ? duration : -1));
#else
    Q_UNUSED(force);
#endif
}

void Player::syncAndroidPlaybackService(bool force)
{
    // Kept for compatibility with older call sites; logic is unified.
    syncSystemMediaControls(force);
}
void Player::startListeningSession(const QString &source, const QString &title,
                                   const QString &artist)
{
    stopListeningClock();
    flushListeningTime();

    m_sessionActive = !source.isEmpty();
    m_sessionSource = source;
    m_sessionRefreshSource = source.isEmpty() ? QString()
                                              : refreshUrlForSource(source);
    m_sessionTitle = title;
    m_sessionArtist = artist;
    m_sessionMilliseconds = 0;
    m_sessionCounted = false;

    // Play count is recorded later, once the Last.fm rule is met (half duration or 4 min).
}


void Player::maybeQualifySession()
{
    if (!m_sessionActive || m_sessionCounted || !m_listeningStats)
        return;
    if (m_sessionSource.isEmpty())
        return;

    const qint64 duration = m_player.duration();
    // Last.fm rule: only tracks longer than 30 seconds are eligible.
    if (duration <= 30000)
        return;

    qint64 listened = m_sessionMilliseconds;
    if (m_clockRunning)
        listened += m_playClock.elapsed();

    // Last.fm rule: count as listened after half the duration or 4 minutes,
    // whichever comes first.
    const qint64 halfDuration = duration / 2;
    const qint64 fourMinutes = 4LL * 60 * 1000;
    const qint64 threshold = std::min(halfDuration, fourMinutes);
    if (listened < threshold)
        return;

    m_sessionCounted = true;
    m_listeningStats->recordPlay(m_sessionSource, m_sessionTitle, m_sessionArtist,
                                 m_sessionRefreshSource);
    // Persist accumulated listening time now that the session is qualified.
    flushListeningTime();
}
void Player::endListeningSession()
{
    stopListeningClock();
    flushListeningTime();

    m_sessionActive = false;
    m_sessionSource.clear();
    m_sessionRefreshSource.clear();
    m_sessionTitle.clear();
    m_sessionArtist.clear();
    m_sessionMilliseconds = 0;
    m_sessionCounted = false;
}
