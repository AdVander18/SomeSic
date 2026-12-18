#include "vkclient.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrlQuery>

#include "playbacklog.h"

// Размер одной страницы выдачи VK. audio.search принимает до 300, но 100
// даёт разумный баланс между скоростью ответа и объёмом трафика на Android.
static const int kSearchPageSize = 100;
static const QString kAccessTokenSettingKey = QStringLiteral("vk/accessToken");
static const QString kCookiePSettingKey = QStringLiteral("vk/cookieP");
static const QString kCookieRemixsidSettingKey = QStringLiteral("vk/cookieRemixsid");
static const QString kWebTokenSettingKey = QStringLiteral("vk/webToken");
static const QString kWebTokenExpiresSettingKey = QStringLiteral("vk/webTokenExpires");

// VK отдаёт методы музыки только web-клиенту. Токен для него получается
// обменом cookies p + remixsid на login.vk.ru; запросы идут с браузерным
// User-Agent, иначе VK считает клиента неизвестным.
static const char kWebUserAgent[] =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:153.0) "
    "Gecko/20100101 Firefox/153.0";
static const QString kWebTokenUrl = QStringLiteral("https://login.vk.ru/?act=web_token");
static const QString kWebSearchUrl = QStringLiteral("https://api.vk.ru/method/audio.search");
static const QString kWebClientId = QStringLiteral("6287487");

// Пользователь может вставить как сам токен, так и скопированный фрагмент
// адресной строки VK вида «access_token=...&expires_in=0&user_id=...».
static QString normalizeAccessToken(const QString &raw)
{
    QString token = raw.trimmed();
    if (token.startsWith(QLatin1Char('"')) && token.endsWith(QLatin1Char('"'))
        && token.size() >= 2) {
        token = token.mid(1, token.size() - 2).trimmed();
    }

    // Токен может быть в новом формате (vk1.a....) или старом (длинная
    // hex-строка), поэтому забираем всё до разделителя '&' или пробела,
    // а не только «безопасные» символы.
    const QRegularExpression re(QStringLiteral("access_token=([^&\\s\"']+)"));
    const QRegularExpressionMatch match = re.match(token);
    if (match.hasMatch())
        return match.captured(1);

    // Если вставили голый параметр без имени (редкий случай) — не трогаем.
    return token;
}

// Пользователь может вставить значение cookie целиком, фрагмент
// «p=...;» или строку «p=...; remixsid=...». Оставляем только значение.
static QString normalizeCookie(const QString &raw, const QString &name)
{
    QString value = raw.trimmed();
    if (value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"'))
        && value.size() >= 2) {
        value = value.mid(1, value.size() - 2).trimmed();
    }

    // Если вставили всю строку Cookie: «remixsid=...; p=...; ...», забираем
    // из неё нужную пару, а не первое значение.
    const QStringList parts = value.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString pair = part.trimmed();
        const int equals = pair.indexOf(QLatin1Char('='));
        if (equals <= 0)
            continue;
        if (pair.left(equals).trimmed().compare(name, Qt::CaseInsensitive) == 0)
            return pair.mid(equals + 1).trimmed();
    }

    const QString prefix = name + QLatin1Char('=');
    if (value.startsWith(prefix, Qt::CaseInsensitive))
        value = value.mid(prefix.size());

    const int separator = value.indexOf(QLatin1Char(';'));
    if (separator >= 0)
        value = value.left(separator);

    return value.trimmed();
}

// Web-token можно вставить как сам токен, как фрагмент
// «access_token=...&expires_in=...» или как весь JSON ответа
// login.vk.ru/?act=web_token с полями access_token и expires.
static QString normalizeWebToken(const QString &raw, qint64 *expiresAt)
{
    QString value = raw.trimmed();
    if (value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"'))
        && value.size() >= 2) {
        value = value.mid(1, value.size() - 2).trimmed();
    }

    const QRegularExpression jsonToken(
        QStringLiteral("\"access_token\"\\s*:\\s*\"([^\"]+)\""));
    const QRegularExpressionMatch jsonMatch = jsonToken.match(value);
    if (jsonMatch.hasMatch()) {
        const QRegularExpression jsonExpires(
            QStringLiteral("\"expires\"\\s*:\\s*(\\d+)"));
        const QRegularExpressionMatch expiresMatch = jsonExpires.match(value);
        if (expiresAt) {
            *expiresAt = expiresMatch.hasMatch()
                             ? expiresMatch.captured(1).toLongLong()
                             : 0;
        }
        return jsonMatch.captured(1).trimmed();
    }

    const QRegularExpression queryToken(
        QStringLiteral("access_token=([^&\\s\"']+)"));
    const QRegularExpressionMatch queryMatch = queryToken.match(value);
    if (queryMatch.hasMatch()) {
        if (expiresAt)
            *expiresAt = 0;
        return queryMatch.captured(1).trimmed();
    }

    if (expiresAt)
        *expiresAt = 0;
    return value;
}

// VK выдаёт два вида токенов: анонимный (префикс «anonym.») и
// пользовательский. Анонимный позволяет лишь часть методов (users.get),
// а музыку ищет только пользовательский web-token.
static bool isAnonymousWebToken(const QString &token)
{
    return token.startsWith(QStringLiteral("anonym."), Qt::CaseInsensitive);
}

// --- Импорт web-token из localStorage браузера --------------------------
// VK обновляет web-token сам, пока в браузере открыта любая страница vk.ru,
// и складывает его в localStorage. Читать это хранилище проще и безопаснее,
// чем повторять cookies: сессия браузера не затрагивается, а токен всегда
// свежий. Поддерживаются Gecko-браузеры (Firefox, Zen, LibreWolf, Waterfox):
// у них localStorage лежит в обычном SQLite-файле.

struct BrowserTokenCandidate
{
    QString token;
    qint64 expires = 0;
};

static int browserConnectionCounter = 0;

static QStringList geckoProfileRoots()
{
    QStringList roots;
#if defined(Q_OS_WIN)
    const QString appData = qEnvironmentVariable("APPDATA");
    if (!appData.isEmpty()) {
        roots << appData + QStringLiteral("/Mozilla/Firefox/Profiles")
              << appData + QStringLiteral("/zen/Profiles")
              << appData + QStringLiteral("/LibreWolf/Profiles")
              << appData + QStringLiteral("/Waterfox/Profiles")
              << appData + QStringLiteral("/Floorp/Profiles");
    }
#elif defined(Q_OS_MACOS)
    const QString home = QDir::homePath();
    roots << home + QStringLiteral("/Library/Application Support/Firefox/Profiles")
          << home + QStringLiteral("/Library/Application Support/zen/Profiles")
          << home + QStringLiteral("/Library/Application Support/LibreWolf/Profiles")
          << home + QStringLiteral("/Library/Application Support/Waterfox/Profiles");
#else
    const QString home = QDir::homePath();
    roots << home + QStringLiteral("/.mozilla/firefox")
          << home + QStringLiteral("/.zen")
          << home + QStringLiteral("/.librewolf")
          << home + QStringLiteral("/.waterfox")
          << home + QStringLiteral("/.var/app/io.github.zen_browser.zen/.zen")
          << home + QStringLiteral("/.var/app/io.github.zen_browser.zen/.config/zen");
#endif
    return roots;
}

// Копируем базу во временную папку: браузер держит её открытой, а читать
// чужой файл «на живую» на Windows нельзя. Вместе с базой переносим -wal,
// иначе можно не увидеть последние записи.
static void collectBrowserTokens(const QString &databasePath,
                                 QVector<BrowserTokenCandidate> &tokens)
{
    if (databasePath.isEmpty() || !QFile::exists(databasePath))
        return;

    QTemporaryDir tempDir;
    if (!tempDir.isValid())
        return;
    const QString copyPath = tempDir.filePath(QStringLiteral("ls-data.sqlite"));
    if (!QFile::copy(databasePath, copyPath))
        return;
    for (const char *suffix : {"-wal", "-shm"}) {
        const QString sidePath = databasePath + QLatin1String(suffix);
        if (QFile::exists(sidePath))
            QFile::copy(sidePath, copyPath + QLatin1String(suffix));
    }

    const QString connection = QStringLiteral("vk-browser-%1")
                                   .arg(++browserConnectionCounter);
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(
            QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(copyPath);
        database.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if (database.open()) {
            QSqlQuery query(database);
            query.setForwardOnly(true);
            // Ключ включает id web-приложения: в том же профиле могут лежать
            // токены других VK-приложений (id., dev.), они для музыки не годятся.
            query.prepare(QStringLiteral(
                "SELECT value FROM data WHERE key = ?"));
            query.addBindValue(kWebClientId
                               + QStringLiteral(":web_token:login:auth"));
            if (query.exec()) {
                while (query.next()) {
                    const QJsonDocument document = QJsonDocument::fromJson(
                        query.value(0).toString().toUtf8());
                    if (!document.isObject())
                        continue;
                    const QJsonObject object = document.object();
                    const QString token = object.value(QStringLiteral("access_token"))
                                              .toString().trimmed();
                    if (token.isEmpty() || isAnonymousWebToken(token))
                        continue;
                    BrowserTokenCandidate candidate;
                    candidate.token = token;
                    candidate.expires = object.value(QStringLiteral("expires"))
                                            .toVariant().toLongLong();
                    tokens.append(candidate);
                }
            }
            database.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
}

#ifdef Q_OS_ANDROID
namespace {
VkClient *s_vkClientInstance = nullptr;
}
#endif

VkClient::VkClient(QObject *parent)
    : QObject(parent)
{
#ifdef Q_OS_ANDROID
    s_vkClientInstance = this;
#endif
    QSettings settings;
    const QString saved = normalizeAccessToken(
        settings.value(kAccessTokenSettingKey).toString());
    const QString fromEnvironment = normalizeAccessToken(
        qEnvironmentVariable("VK_ACCESS_TOKEN"));
    m_accessToken = fromEnvironment.isEmpty() ? saved : fromEnvironment;

    const QString savedP = normalizeCookie(
        settings.value(kCookiePSettingKey).toString(), QStringLiteral("p"));
    const QString savedRemixsid = normalizeCookie(
        settings.value(kCookieRemixsidSettingKey).toString(),
        QStringLiteral("remixsid"));
    const QString envP = normalizeCookie(
        qEnvironmentVariable("VK_COOKIE_P"), QStringLiteral("p"));
    const QString envRemixsid = normalizeCookie(
        qEnvironmentVariable("VK_COOKIE_REMIXSID"), QStringLiteral("remixsid"));
    m_webCookieP = envP.isEmpty() ? savedP : envP;
    m_webCookieRemixsid = envRemixsid.isEmpty() ? savedRemixsid : envRemixsid;

    qint64 savedExpires = 0;
    const QString savedWebToken = normalizeWebToken(
        settings.value(kWebTokenSettingKey).toString(), &savedExpires);
    if (!savedWebToken.isEmpty()) {
        savedExpires = settings.value(kWebTokenExpiresSettingKey, savedExpires)
                           .toLongLong();
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        // Просроченный токен не загружаем: пусть пользователь вставит новый.
        if (savedExpires > 0 && savedExpires <= now) {
            settings.remove(kWebTokenSettingKey);
            settings.remove(kWebTokenExpiresSettingKey);
        } else {
            m_webToken = savedWebToken;
            m_webTokenExpiresAt = savedExpires;
        }
    }

    const QString envWebToken = normalizeWebToken(
        qEnvironmentVariable("VK_WEB_TOKEN"), &savedExpires);
    if (!envWebToken.isEmpty()) {
        m_webToken = envWebToken;
        m_webTokenExpiresAt = savedExpires;
    }

    // Если сохранённого токена нет или он вот-вот истечёт, сразу пробуем
    // взять свежий из localStorage браузера: тогда поиск работает без
    // ручного копирования токена.
    if (!webTokenValid())
        importBrowserToken();

    m_network.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

VkClient::~VkClient()
{
#ifdef Q_OS_ANDROID
    if (s_vkClientInstance == this)
        s_vkClientInstance = nullptr;
#endif
}
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QPointer>
#include <jni.h>


extern "C" JNIEXPORT void JNICALL
Java_org_somesic_SomeSicActivity_nativeOnVkTokenReceived(JNIEnv *, jclass, jstring token)
{
    const QString value = QJniObject::fromLocalRef(token).toString();
    VkClient *client = s_vkClientInstance;
    if (!client)
        return;
    QPointer<VkClient> guard(client);
    QMetaObject::invokeMethod(client, [guard, value]() {
        if (guard)
            guard->handleAndroidLoginResult(value);
    }, Qt::QueuedConnection);
}
#endif

int VkClient::searchResultLimit()
{
    // VK не ограничивает общее число результатов поиска, поэтому предела нет.
    return 0;
}

void VkClient::setAccessToken(const QString &accessToken)
{
    const QString normalized = normalizeAccessToken(accessToken);
    if (m_accessToken == normalized)
        return;

    m_accessToken = normalized;
    QSettings settings;
    if (normalized.isEmpty())
        settings.remove(kAccessTokenSettingKey);
    else
        settings.setValue(kAccessTokenSettingKey, normalized);
    emit accessTokenChanged();
}

void VkClient::setWebCookieP(const QString &value)
{
    const QString normalized = normalizeCookie(value, QStringLiteral("p"));
    if (m_webCookieP == normalized)
        return;

    m_webCookieP = normalized;
    m_webToken.clear();
    m_webTokenExpiresAt = 0;

    QSettings settings;
    if (normalized.isEmpty())
        settings.remove(kCookiePSettingKey);
    else
        settings.setValue(kCookiePSettingKey, normalized);
    emit webCookiesChanged();
}

void VkClient::setWebCookieRemixsid(const QString &value)
{
    const QString normalized = normalizeCookie(value, QStringLiteral("remixsid"));
    if (m_webCookieRemixsid == normalized)
        return;

    m_webCookieRemixsid = normalized;
    m_webToken.clear();
    m_webTokenExpiresAt = 0;

    QSettings settings;
    if (normalized.isEmpty())
        settings.remove(kCookieRemixsidSettingKey);
    else
        settings.setValue(kCookieRemixsidSettingKey, normalized);
    emit webCookiesChanged();
}

void VkClient::setWebToken(const QString &value)
{
    qint64 expires = 0;
    const QString normalized = normalizeWebToken(value, &expires);
    if (m_webToken == normalized && m_webTokenExpiresAt == expires)
        return;

    m_webToken = normalized;
    m_webTokenExpiresAt = expires;

    QSettings settings;
    if (normalized.isEmpty()) {
        settings.remove(kWebTokenSettingKey);
        settings.remove(kWebTokenExpiresSettingKey);
    } else {
        settings.setValue(kWebTokenSettingKey, normalized);
        settings.setValue(kWebTokenExpiresSettingKey, expires);
    }
    emit webTokenChanged();
}

bool VkClient::importBrowserToken()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    // Не перечитываем диск на каждый запрос: одной попытки в 15 секунд
    // достаточно, чтобы подхватить токен, обновлённый браузером.
    if (now - m_lastBrowserTokenAttempt < 15)
        return false;
    m_lastBrowserTokenAttempt = now;

    QVector<BrowserTokenCandidate> candidates;
    const QStringList roots = geckoProfileRoots();
    for (const QString &root : roots) {
        const QDir profilesDir(root);
        if (!profilesDir.exists())
            continue;
        const QStringList profiles = profilesDir.entryList(
            QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &profile : profiles) {
            const QDir storageDir(profilesDir.filePath(
                profile + QStringLiteral("/storage/default")));
            if (!storageDir.exists())
                continue;
            // Разные вкладки/контейнеры хранят токены в отдельных origin-папках.
            const QStringList origins = storageDir.entryList(
                QStringList{QStringLiteral("https+++vk*")},
                QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QString &origin : origins) {
                collectBrowserTokens(
                    storageDir.filePath(origin + QStringLiteral("/ls/data.sqlite")),
                    candidates);
            }
        }
    }

    BrowserTokenCandidate best;
    for (const BrowserTokenCandidate &candidate : candidates) {
        // Просроченный токен браузер обновит при следующем открытии vk.ru;
        // такой кандидат бесполезен.
        if (candidate.expires > 0 && candidate.expires <= now + 60)
            continue;
        if (best.token.isEmpty() || candidate.expires > best.expires)
            best = candidate;
    }

    if (best.token.isEmpty())
        return false;

    // Не перезаписываем токен, который живёт не меньше найденного.
    if (!m_webToken.isEmpty() && best.expires <= m_webTokenExpiresAt)
        return false;

    QJsonObject stored;
    stored.insert(QStringLiteral("access_token"), best.token);
    stored.insert(QStringLiteral("expires"), best.expires);
    setWebToken(QString::fromUtf8(
        QJsonDocument(stored).toJson(QJsonDocument::Compact)));
    return true;
}

bool VkClient::hasWebCookies() const
{
    // Для сессии достаточно remixsid; p нужен не во всех аккаунтах и
    // добавляется в Cookie, только если он есть.
    return !m_webCookieRemixsid.isEmpty();
}

bool VkClient::webTokenValid() const
{
    if (m_webToken.isEmpty())
        return false;
    // 0 означает «срок неизвестен» (токен вставлен вручную): пробуем его,
    // а при ошибке 5 попросим вставить новый.
    if (m_webTokenExpiresAt == 0)
        return true;
    // Обновляем заранее, чтобы запрос не упал на истечении токена.
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    return m_webTokenExpiresAt - now > 600;
}

void VkClient::search(const QString &query)
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        clearSearch();
        return;
    }

    // Новый запрос отменяет предыдущий: ответы старой генерации игнорируются.
    ++m_searchGeneration;
    const quint64 generation = m_searchGeneration;
    m_searchAuthRetried = false;

    setSearchError({});
    m_searchKeys.clear();
    m_searchSongs.clear();
    m_searchResults.clear();
    m_searchQuery = trimmed;
    m_searchOffset = 0;
    setHasMoreResults(false);
    setLoadingMore(false);
    setTotalResults(0);
    setSearching(true);

    if (m_accessToken.isEmpty() && !hasWebCookies() && m_webToken.isEmpty()
        && !importBrowserToken()) {
        setSearching(false);
        setSearchError(tr("Укажите web-token в настройках Vk или откройте "
                          "vk.ru в Firefox/Zen — приложение само возьмёт "
                          "токен из браузера."));
        return;
    }

    fetchSearchPage(generation, /*firstPage=*/true);
}

void VkClient::loadMoreSearchResults()
{
    if (m_searchQuery.isEmpty() || !m_searchHasMore || m_searching || m_searchLoadingMore)
        return;

    setLoadingMore(true);
    fetchSearchPage(m_searchGeneration, /*firstPage=*/false);
}

void VkClient::fetchSearchPage(quint64 generation, bool firstPage)
{
    setSearchError({});

    // Самый быстрый путь — свежий web-token из localStorage браузера: он
    // обновляется сам, пока открыта любая страница vk.ru.
    if (!webTokenValid())
        importBrowserToken();

    if (webTokenValid()) {
        sendSearchRequest(generation, firstPage);
        return;
    }

    // Если есть cookies, обмениваем их на web-token: обычный OAuth-токен VK
    // больше не пускает в методы музыки (ошибка 3 «Unknown method»).
    if (hasWebCookies()) {
        requestWebToken(generation, firstPage, /*comFallback=*/false);
        return;
    }

    sendSearchRequest(generation, firstPage);
}

void VkClient::requestWebToken(quint64 generation, bool firstPage, bool comFallback)
{
    // VK привязывает web_token к паре «хост + Origin»: login.vk.ru принимает
    // только https://vk.ru, login.vk.com — только https://vk.com. Если
    // сессия пользователя живёт на vk.com, первый вариант ответит
    // unauthorized, и мы автоматически пробуем второй.
    const QUrl tokenUrl(comFallback ? QStringLiteral("https://login.vk.com/?act=web_token")
                                    : kWebTokenUrl);
    const QByteArray origin = comFallback ? QByteArrayLiteral("https://vk.com")
                                          : QByteArrayLiteral("https://vk.ru");

    QNetworkRequest request{tokenUrl};
    request.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kWebUserAgent));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/x-www-form-urlencoded"));
    request.setRawHeader("Origin", origin);
    request.setRawHeader("Referer", origin + '/');
    QString cookie = QStringLiteral("remixsid=%1").arg(m_webCookieRemixsid);
    if (!m_webCookieP.isEmpty())
        cookie.prepend(QStringLiteral("p=%1; ").arg(m_webCookieP));
    request.setRawHeader("Cookie", cookie.toUtf8());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = m_network.post(
        request, QByteArrayLiteral("version=1&app_id=6287487"));
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, generation, firstPage, comFallback]() {
                handleWebTokenReply(reply, generation, firstPage, comFallback);
            });
}

void VkClient::handleWebTokenReply(QNetworkReply *reply, quint64 generation,
                                   bool firstPage, bool comFallback)
{
    reply->deleteLater();
    if (generation != m_searchGeneration)
        return;

    auto fail = [this, firstPage](const QString &message) {
        if (firstPage)
            setSearching(false);
        else
            setLoadingMore(false);
        setSearchError(message);
    };

    if (reply->error() != QNetworkReply::NoError) {
        fail(tr("Не удалось получить web-token VK: %1")
                 .arg(reply->errorString()));
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        fail(tr("Неверный ответ VK при получении web-token"));
        return;
    }

    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("type")).toString() != QStringLiteral("okay")) {
        const QString info = root.value(QStringLiteral("error_info")).toString();
        if (info.compare(QStringLiteral("unauthorized"), Qt::CaseInsensitive) == 0) {
            fail(tr("VK не принял cookies. Войдите на vk.ru заново и обновите "
                    "remixsid либо возьмите web-token из localStorage "
                    "(Console на vk.ru/music)."));
        } else {
            fail(tr("VK не выдал web-token: %1")
                     .arg(info.isEmpty() ? tr("неизвестная ошибка") : info));
        }
        return;
    }

    const QJsonObject data = root.value(QStringLiteral("data")).toObject();
    const QString token = data.value(QStringLiteral("access_token")).toString().trimmed();
    if (token.isEmpty()) {
        fail(tr("VK вернул пустой web-token"));
        return;
    }

    qint64 expires = data.value(QStringLiteral("expires")).toVariant().toLongLong();
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    // В web_token поле expires — абсолютное unix-время; на всякий случай
    // поддерживаем и относительный срок жизни.
    if (expires < 1000000000LL)
        expires = now + qMax<qint64>(expires, 3600);

    // Сохраняем токен в настройках: иначе полученный по cookies web-token
    // теряется при перезапуске, и приложение снова вынуждено обменивать
    // cookies (или остаётся без доступа, если cookies не заданы).
    QJsonObject stored;
    stored.insert(QStringLiteral("access_token"), token);
    stored.insert(QStringLiteral("expires"), expires);
    setWebToken(QString::fromUtf8(
        QJsonDocument(stored).toJson(QJsonDocument::Compact)));

    sendSearchRequest(generation, firstPage);
}

void VkClient::sendSearchRequest(quint64 generation, bool firstPage)
{
    const bool useWebToken = !m_webToken.isEmpty();

    if (useWebToken && isAnonymousWebToken(m_webToken)) {
        // Анонимный токен VK выдаёт для публичных страниц, но поиск музыки
        // с ним закрыт (код 28/1114). Не тратим запрос — объясняем, что нужно.
        if (firstPage)
            setSearching(false);
        else
            setLoadingMore(false);
        setSearchError(tr("Вставлен анонимный токен — VK не разрешает с ним "
                          "поиск музыки. Нужен пользовательский web-token: "
                          "на vk.ru/music откройте Console и выполните "
                          "copy(localStorage['6287487:web_token:login:auth'])."));
        return;
    }

    QNetworkRequest request;
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);
    QNetworkReply *reply = nullptr;

    if (useWebToken) {
        QUrl url(kWebSearchUrl);
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("v"), QStringLiteral("5.282"));
        params.addQueryItem(QStringLiteral("access_token"), m_webToken);
        params.addQueryItem(QStringLiteral("client_id"), kWebClientId);
        params.addQueryItem(QStringLiteral("lang"), QStringLiteral("ru"));
        url.setQuery(params);
        request.setUrl(url);
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QString::fromLatin1(kWebUserAgent));
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/x-www-form-urlencoded"));

        QUrlQuery form;
        form.addQueryItem(QStringLiteral("q"), m_searchQuery);
        form.addQueryItem(QStringLiteral("count"), QString::number(kSearchPageSize));
        form.addQueryItem(QStringLiteral("offset"), QString::number(m_searchOffset));
        reply = m_network.post(request, form.toString(QUrl::FullyEncoded).toUtf8());
    } else {
        QUrl url(QStringLiteral("https://api.vk.com/method/audio.search"));
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("q"), m_searchQuery);
        params.addQueryItem(QStringLiteral("count"), QString::number(kSearchPageSize));
        params.addQueryItem(QStringLiteral("offset"), QString::number(m_searchOffset));
        params.addQueryItem(QStringLiteral("access_token"), m_accessToken);
        // audio.search стабильно работает на версии 5.131.
        params.addQueryItem(QStringLiteral("v"), QStringLiteral("5.131"));
        params.addQueryItem(QStringLiteral("https"), QStringLiteral("1"));
        url.setQuery(params);
        request.setUrl(url);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SomeSic/0.1"));
        reply = m_network.get(request);
    }

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, generation, firstPage]() {
                handleSearchReply(reply, generation, firstPage);
            });
}

void VkClient::handleSearchReply(QNetworkReply *reply, quint64 generation, bool firstPage)
{
    reply->deleteLater();
    if (generation != m_searchGeneration)
        return;

    if (firstPage)
        setSearching(false);
    else
        setLoadingMore(false);

    if (reply->error() != QNetworkReply::NoError) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 401 || status == 403) {
            setSearchError(tr("VK отклонил поиск (HTTP %1). "
                              "Проверьте access token в настройках.")
                               .arg(status));
        } else {
            setSearchError(tr("Не удалось выполнить поиск в VK: %1")
                               .arg(reply->errorString()));
        }
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        setSearchError(tr("Неверный ответ поиска от VK"));
        return;
    }

    const QJsonObject root = doc.object();

    // Ошибки VK API приходят с HTTP 200 в виде {"error": {...}}.
    if (root.contains(QStringLiteral("error"))) {
        const QJsonObject error = root.value(QStringLiteral("error")).toObject();
        const int code = error.value(QStringLiteral("error_code")).toInt();
        const QString message = error.value(QStringLiteral("error_msg")).toString();
        if (code == 5) {
            // Web-token мог истечь раньше срока: убираем его, чтобы в
            // следующий раз взять свежий из браузера или запросить новый.
            if (!m_webToken.isEmpty())
                setWebToken(QString());
            m_lastBrowserTokenAttempt = 0;
            // Одна автоматическая попытка восстановить доступ: свежий токен
            // из браузера (VK обновляет его сам) или обмен cookies на новый.
            if (!m_searchAuthRetried) {
                m_searchAuthRetried = true;
                if (importBrowserToken() && webTokenValid()) {
                    fetchSearchPage(generation, firstPage);
                    return;
                }
                if (hasWebCookies()) {
                    requestWebToken(generation, firstPage, /*comFallback=*/false);
                    return;
                }
            }
            setSearchError(tr("VK отклонил токен (web-token мог истечь). "
                              "Обновите страницу vk.ru в Firefox/Zen и "
                              "повторите поиск — приложение подхватит "
                              "свежий токен из браузера."));
        } else if (code == 1114 || code == 28) {
            if (isAnonymousWebToken(m_webToken))
                setWebToken(QString());
            setSearchError(tr("Это анонимный токен — VK не разрешает с ним "
                              "поиск музыки. Нужен пользовательский web-token: "
                              "на vk.ru/music откройте Console и выполните "
                              "copy(localStorage['6287487:web_token:login:auth'])."));
        } else if (code == 3) {
            setSearchError(tr("VK отключил поиск музыки для обычного токена. "
                              "Укажите в настройках Vk пользовательский "
                              "web-token с vk.ru."));
        } else if (code == 15) {
            setSearchError(tr("VK не дал доступ к аудио. Проверьте, что cookies "
                              "p и remixsid действующие и аккаунт залогинен."));
        } else if (message.isEmpty()) {
            setSearchError(tr("Ошибка VK API (код %1)").arg(code));
        } else {
            setSearchError(tr("Ошибка VK API: %1 (код %2)").arg(message).arg(code));
        }
        return;
    }

    const QJsonValue responseValue = root.value(QStringLiteral("response"));
    const QJsonObject response = responseValue.toObject();
    // На случай нестандартного ответа: items может лежать прямо в response.
    const QJsonArray items = response.value(QStringLiteral("items")).toArray();
    const int count = response.value(QStringLiteral("count")).toInt();

    QVector<Song> newSongs;
    newSongs.reserve(items.size());

    for (const QJsonValue &value : items) {
        const QJsonObject track = value.toObject();
        const QString title = track.value(QStringLiteral("title")).toString().trimmed();
        const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
        const QString mediaUrl = track.value(QStringLiteral("url")).toString().trimmed();
        const qint64 id = track.value(QStringLiteral("id"))
                              .toVariant().toLongLong();
        const qint64 ownerId = track.value(QStringLiteral("owner_id"))
                                   .toVariant().toLongLong();

        // Треки без прямой ссылки (недоступны по лицензии/региону) пропускаем.
        if (title.isEmpty() || mediaUrl.isEmpty())
            continue;

        const QString stableKey =
            id > 0 ? QStringLiteral("vk:%1_%2").arg(ownerId).arg(id)
                   : mediaUrl;
        if (m_searchKeys.contains(stableKey))
            continue;
        m_searchKeys.insert(stableKey);

        Song song;
        song.title = title;
        song.artist = artist.isEmpty() ? QStringLiteral("VK") : artist;
        // VK отдаёт прямую MP3-ссылку. Её срок жизни ограничен, поэтому
        // плеер и загрузчик получают свежий адрес сразу после поиска.
        song.source = mediaUrl;
        song.downloadSource = mediaUrl;
        if (id > 0)
            song.downloadKey = stableKey;
        newSongs.append(song);
    }

    const int requestOffset = m_searchOffset;
    m_searchOffset = requestOffset + items.size();

    if (firstPage) {
        m_searchSongs = newSongs;
        m_searchResults.setSongs(newSongs);
    } else if (!newSongs.isEmpty()) {
        m_searchSongs += newSongs;
        m_searchResults.appendSongs(newSongs);
    }

    setTotalResults(count);
    // Если сервер вернул пустую страницу или уже отдал всё, догружать нечего.
    setHasMoreResults(!items.isEmpty() && count > 0 && m_searchOffset < count);
}

void VkClient::clearSearch()
{
    ++m_searchGeneration;
    setSearching(false);
    setLoadingMore(false);
    setHasMoreResults(false);
    setTotalResults(0);
    setSearchError({});
    m_searchQuery.clear();
    m_searchOffset = 0;
    m_searchKeys.clear();
    m_searchSongs.clear();
    m_searchResults.clear();
    m_pendingFailureSource.clear();
    m_trackUrlRefreshedAt.clear();
}

void VkClient::playSearchResult(int index)
{
    if (index < 0 || index >= m_searchSongs.size())
        return;

    // Результаты поиска становятся очередью воспроизведения, пока
    // пользователь не вернётся к локальной библиотеке.
    setActive(true);
    m_pendingFailureSource.clear();
    emit searchPlaybackRequested(m_searchSongs, index);
}

int VkClient::indexOfSearchSource(const QString &source) const
{
    if (source.isEmpty())
        return -1;
    for (int i = 0; i < m_searchSongs.size(); ++i) {
        if (m_searchSongs.at(i).source == source)
            return i;
    }
    return -1;
}

QString VkClient::audiosKeyForSource(const QString &source) const
{
    const int index = indexOfSearchSource(source);
    if (index < 0)
        return {};

    const QString key = m_searchSongs.at(index).downloadKey;
    if (!key.startsWith(QStringLiteral("vk:")))
        return {};

    // downloadKey имеет вид «vk:<owner_id>_<audio_id>» — ровно то, что
    // принимает параметр audios у audio.getById.
    const QString ids = key.mid(3);
    const QStringList parts = ids.split(QLatin1Char('_'));
    if (parts.size() != 2 || parts.at(0).isEmpty() || parts.at(1).isEmpty())
        return {};
    return ids;
}

void VkClient::refreshTrackUrl(const QString &source)
{
    const QString audios = audiosKeyForSource(source);
    if (audios.isEmpty()) {
        logPlaybackIssue(QStringLiteral("vk refresh: no track id for source %1")
                                 .arg(source));
        return;
    }

    // Не чаще одной попытки в минуту на трек. Ключ — стабильный id трека,
    // а не ссылка: каждая попытка приносит новую подписанную ссылку, и
    // привязка к адресу позволила бы повторять запрос бесконечно, если
    // трек не открывается по другой причине.
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const auto previous = m_trackUrlRefreshedAt.constFind(audios);
    if (previous != m_trackUrlRefreshedAt.constEnd()
        && now - previous.value() < 60) {
        logPlaybackIssue(QStringLiteral("vk refresh: throttled for %1").arg(audios));
        return;
    }
    m_trackUrlRefreshedAt.insert(audios, now);
    m_pendingFailureSource = source;

    logPlaybackIssue(QStringLiteral("vk refresh: requested %1").arg(audios));
    requestTrackUrl(source, /*retriedAfterAuth=*/false);
}

void VkClient::requestTrackUrl(const QString &source, bool retriedAfterAuth)
{
    const QString audios = audiosKeyForSource(source);
    if (audios.isEmpty())
        return;

    bool haveWebToken = webTokenValid();
    if (!haveWebToken)
        haveWebToken = importBrowserToken() && webTokenValid();

    if (!haveWebToken) {
        // Причина, по которой пришлось идти через access_token: обычно это
        // истёкший web-токен (его обновляет только браузер на vk.ru).
        logPlaybackIssue(
                QStringLiteral("vk refresh: web token unavailable (%1), "
                               "using access token")
                        .arg(m_webToken.isEmpty()
                                     ? QStringLiteral("none")
                                     : QStringLiteral("expired at %1")
                                               .arg(m_webTokenExpiresAt)));
    }

    if (!haveWebToken && m_accessToken.isEmpty()) {
        qWarning() << "SomeSic: cannot refresh VK track URL: no token";
        logPlaybackIssue(QStringLiteral("vk refresh: no token"));
        return;
    }

    QNetworkRequest request;
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);

    QNetworkReply *reply = nullptr;
    if (haveWebToken) {
        QUrl url(QStringLiteral("https://api.vk.ru/method/audio.getById"));
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("v"), QStringLiteral("5.282"));
        params.addQueryItem(QStringLiteral("access_token"), m_webToken);
        params.addQueryItem(QStringLiteral("client_id"), kWebClientId);
        params.addQueryItem(QStringLiteral("lang"), QStringLiteral("ru"));
        url.setQuery(params);
        request.setUrl(url);
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QString::fromLatin1(kWebUserAgent));
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/x-www-form-urlencoded"));

        QUrlQuery form;
        form.addQueryItem(QStringLiteral("audios"), audios);
        reply = m_network.post(request,
                               form.toString(QUrl::FullyEncoded).toUtf8());
    } else {
        QUrl url(QStringLiteral("https://api.vk.com/method/audio.getById"));
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("audios"), audios);
        params.addQueryItem(QStringLiteral("access_token"), m_accessToken);
        params.addQueryItem(QStringLiteral("v"), QStringLiteral("5.131"));
        params.addQueryItem(QStringLiteral("https"), QStringLiteral("1"));
        url.setQuery(params);
        request.setUrl(url);
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QStringLiteral("SomeSic/0.1"));
        reply = m_network.get(request);
    }

    if (!reply)
        return;
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, source, retriedAfterAuth]() {
                handleTrackUrlReply(reply, source, retriedAfterAuth);
            });
}

void VkClient::handleTrackUrlReply(QNetworkReply *reply, const QString &source,
                                   bool retriedAfterAuth)
{
    reply->deleteLater();

    if (reply->error() != QNetworkReply::NoError) {
        qWarning() << "SomeSic: VK audio.getById failed:" << reply->errorString();
        logPlaybackIssue(QStringLiteral("vk refresh: request failed: %1")
                                 .arg(reply->errorString()));
        return;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        logPlaybackIssue(QStringLiteral("vk refresh: unparsable response: %1")
                                 .arg(parseError.errorString()));
        return;
    }

    const QJsonObject root = doc.object();
    if (root.contains(QStringLiteral("error"))) {
        const QJsonObject error = root.value(QStringLiteral("error")).toObject();
        const int code = error.value(QStringLiteral("error_code")).toInt();
        qWarning() << "SomeSic: VK audio.getById error" << code
                   << error.value(QStringLiteral("error_msg")).toString();
        logPlaybackIssue(
                QStringLiteral("vk refresh: api error %1: %2")
                        .arg(code)
                        .arg(error.value(QStringLiteral("error_msg")).toString()));
        if (code == 5 && !retriedAfterAuth) {
            // Токен мог истечь: пробуем один раз взять свежий и повторить.
            if (!m_webToken.isEmpty())
                setWebToken(QString());
            m_lastBrowserTokenAttempt = 0;
            const bool imported = importBrowserToken() && webTokenValid();
            logPlaybackIssue(
                    QStringLiteral("vk refresh: fresh token %1")
                            .arg(imported ? QStringLiteral("imported, retrying")
                                          : QStringLiteral("is not available; "
                                                           "open vk.ru in the browser "
                                                           "or update the token")));
            if (imported)
                requestTrackUrl(source, /*retriedAfterAuth=*/true);
        }
        return;
    }

    const QJsonArray response = root.value(QStringLiteral("response")).toArray();
    if (response.isEmpty()) {
        logPlaybackIssue(QStringLiteral("vk refresh: empty response"));
        return;
    }

    const QString url = response.first().toObject()
                            .value(QStringLiteral("url")).toString().trimmed();
    if (url.isEmpty()) {
        logPlaybackIssue(QStringLiteral("vk refresh: response has no url"));
        return;
    }

    const int index = indexOfSearchSource(source);
    if (index < 0) {
        logPlaybackIssue(QStringLiteral("vk refresh: track is no longer in search results"));
        return;
    }

    Song song = m_searchSongs.at(index);
    song.source = url;
    song.downloadSource = url;
    m_searchSongs[index] = song;
    m_searchResults.replaceSource(source, song);

    // Повторно запускаем трек только если пользователь всё ещё слушает
    // именно его: за время запроса он мог выбрать другой.
    const bool restart = source == m_pendingFailureSource && m_active;
    logPlaybackIssue(QStringLiteral("vk refresh: got new url (%1), active=%2 restart=%3")
                             .arg(QUrl(url).host())
                             .arg(m_active ? 1 : 0)
                             .arg(restart ? 1 : 0));
    if (restart) {
        m_pendingFailureSource.clear();
        emit searchPlaybackRequested(m_searchSongs, index);
    }
}

bool VkClient::loginSupported() const
{
#ifdef Q_OS_ANDROID
    return true;
#else
    return false;
#endif
}

void VkClient::setLoginInProgress(bool value)
{
    if (m_loginInProgress == value)
        return;
    m_loginInProgress = value;
    emit loginInProgressChanged();
}

void VkClient::loginInBrowser()
{
#ifdef Q_OS_ANDROID
    if (m_loginInProgress)
        return;
    setSearchError({});
    const jboolean started = QJniObject::callStaticMethod<jboolean>(
        "org/somesic/SomeSicActivity", "startVkLogin", "()Z");
    if (!started) {
        setSearchError(tr("Не удалось открыть экран входа VK."));
        return;
    }
    setLoginInProgress(true);
#else
    setSearchError(tr("Вход через браузер в приложении поддерживается на Android. "
                      "На ПК используйте импорт web-token из браузера или вставьте token/cookies вручную."));
#endif
}

#ifdef Q_OS_ANDROID
void VkClient::handleAndroidLoginResult(const QString &token)
{
    setLoginInProgress(false);
    const QString trimmed = token.trimmed();
    if (trimmed.isEmpty()) {
        setSearchError(tr("Вход в VK не завершён: токен не получен. "
                          "Войдите в аккаунт и откройте раздел музыки, затем повторите."));
        return;
    }

    // JS возвращает JSON из localStorage: {"access_token":...,"expires":...}.
    // setWebToken() умеет нормализовать этот формат.
    setWebToken(trimmed);
    if (m_webToken.isEmpty() || isAnonymousWebToken(m_webToken)) {
        setSearchError(tr("Получен пустой или анонимный web-token. "
                          "Убедитесь, что вы вошли в свой аккаунт VK и открыли аудио."));
        return;
    }
    setSearchError({});
}
#endif
void VkClient::deactivate()
{
    if (!m_active)
        return;
    setActive(false);
}

void VkClient::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    emit activeChanged(active);
}

void VkClient::setSearching(bool searching)
{
    if (m_searching == searching)
        return;
    m_searching = searching;
    emit searchingChanged();
}

void VkClient::setSearchError(const QString &message)
{
    if (m_searchError == message)
        return;
    m_searchError = message;
    emit searchErrorChanged();
}

void VkClient::setLoadingMore(bool loading)
{
    if (m_searchLoadingMore == loading)
        return;
    m_searchLoadingMore = loading;
    emit loadingMoreChanged();
}

void VkClient::setHasMoreResults(bool hasMore)
{
    if (m_searchHasMore == hasMore)
        return;
    m_searchHasMore = hasMore;
    emit hasMoreResultsChanged();
}

void VkClient::setTotalResults(int total)
{
    if (m_searchTotal == total)
        return;
    m_searchTotal = total;
    emit totalResultsChanged();
}


