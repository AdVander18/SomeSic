#include <QNetworkProxyFactory>
#include <QNetworkProxyQuery>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QTimer>
#include <QColor>
#include <QStyleHints>
#include <QGuiApplication>
#include <QPainter>
#include <QPixmap>
#include <QElapsedTimer>
#include <QtMath>
#ifndef Q_OS_ANDROID
#include <QSplashScreen>
#endif

#ifdef Q_OS_ANDROID
#include <QGuiApplication>
#else
// QApplication РІРєР»СЋС‡Р°РµС‚ QGuiApplication Рё РґРѕР±Р°РІР»СЏРµС‚ РїРѕРґРґРµСЂР¶РєСѓ РІРёРґР¶РµС‚РѕРІ,
// РЅРµРѕР±С…РѕРґРёРјСѓСЋ РґР»СЏ РЅР°С‚РёРІРЅРѕРіРѕ РґРёР°Р»РѕРіР° РІС‹Р±РѕСЂР° РїР°РїРєРё (QFileDialog).
#include <QApplication>
#endif

#include "downloadmanager.h"
#include "listeningstats.h"
#include "musiclibrary.h"
#include "player.h"
#include "soundcloudclient.h"
#include "spotifyclient.h"
#include "vkclient.h"

// Qt-РїР»РµРµСЂ РѕС‚РєСЂС‹РІР°РµС‚ СЃРµС‚РµРІС‹Рµ С‚СЂРµРєРё С‡РµСЂРµР· libavformat (FFmpeg), Р° С‚РѕС‚ РЅРµ С‡РёС‚Р°РµС‚
// СЃРёСЃС‚РµРјРЅС‹Рµ РЅР°СЃС‚СЂРѕР№РєРё РїСЂРѕРєСЃРё вЂ” РІ РѕС‚Р»РёС‡РёРµ РѕС‚ QNetworkAccessManager, С‡РµСЂРµР·
// РєРѕС‚РѕСЂС‹Р№ РїСЂРёР»РѕР¶РµРЅРёРµ РєР°С‡Р°РµС‚ HLS Рё РѕР±С‰Р°РµС‚СЃСЏ СЃ API. Р•СЃР»Рё СЃРµС‚СЊ РїСѓСЃРєР°РµС‚ РјРµРґРёР°-CDN
// VK С‚РѕР»СЊРєРѕ С‡РµСЂРµР· СЃРёСЃС‚РµРјРЅС‹Р№ РїСЂРѕРєСЃРё (С‚РёРїРёС‡РЅР°СЏ СЃРёС‚СѓР°С†РёСЏ РїСЂРё РІРєР»СЋС‡С‘РЅРЅРѕРј
// VPN/РїСЂРѕРєСЃРё-РєР»РёРµРЅС‚Рµ), libavformat РїС‹С‚Р°РµС‚СЃСЏ РёРґС‚Рё РЅР°РїСЂСЏРјСѓСЋ: СЃРѕРµРґРёРЅРµРЅРёРµ РІРёСЃРёС‚
// РґРѕ СЃРµС‚РµРІРѕРіРѕ С‚Р°Р№РјР°СѓС‚Р° (20 СЃ) Рё РїР»РµРµСЂ РІС‹РґР°С‘С‚ В«Could not open fileВ». РџРѕСЌС‚РѕРјСѓ
// РїРµСЂРµРґР°С‘Рј СЃРёСЃС‚РµРјРЅС‹Р№ РїСЂРѕРєСЃРё РІ РїРµСЂРµРјРµРЅРЅСѓСЋ РѕРєСЂСѓР¶РµРЅРёСЏ, РєРѕС‚РѕСЂСѓСЋ РїРѕРЅРёРјР°РµС‚ FFmpeg.
static void shareSystemProxyWithFfmpeg()
{
    if (qEnvironmentVariableIsSet("http_proxy")
        || qEnvironmentVariableIsSet("HTTP_PROXY")) {
        return;
    }

    // Avoid slow WPAD/PAC auto-detect when system proxy is not configured.
    if (!QNetworkProxyFactory::usesSystemConfiguration())
        return;

    const QList<QNetworkProxy> proxies = QNetworkProxyFactory::systemProxyForQuery(
            QNetworkProxyQuery(QUrl(QStringLiteral("https://psv4.vkuseraudio.ru"))));
    for (const QNetworkProxy &proxy : proxies) {
        // libavformat СѓРјРµРµС‚ С…РѕРґРёС‚СЊ С‚РѕР»СЊРєРѕ С‡РµСЂРµР· HTTP-РїСЂРѕРєСЃРё (CONNECT).
        if (proxy.type() != QNetworkProxy::HttpProxy
            && proxy.type() != QNetworkProxy::HttpCachingProxy) {
            continue;
        }
        if (proxy.hostName().isEmpty())
            continue;

        QString proxyUrl = QStringLiteral("http://");
        if (!proxy.user().isEmpty()) {
            proxyUrl += proxy.user();
            if (!proxy.password().isEmpty())
                proxyUrl += QLatin1Char(':') + proxy.password();
            proxyUrl += QLatin1Char('@');
        }
        proxyUrl += proxy.hostName();
        if (proxy.port() > 0)
            proxyUrl += QLatin1Char(':') + QString::number(proxy.port());

        qputenv("http_proxy", proxyUrl.toUtf8());
        qInfo().noquote() << "SomeSic: using system proxy for media playback:"
                          << proxyUrl;
        return;
    }
}

int main(int argc, char *argv[])
{
#ifdef Q_OS_ANDROID
    QGuiApplication app(argc, argv);
#else
    QApplication app(argc, argv);
#endif

    QCoreApplication::setApplicationName(QStringLiteral("SomeSic"));
    QCoreApplication::setOrganizationName(QStringLiteral("SomeSic"));

#ifndef Q_OS_ANDROID
    // Show loading immediately (before heavy backend init / QML module load) so startup
    // doesn't appear as a blank/hanging window. Same visual style as the in-app overlay.
    const bool darkSplash =
        QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light;
    const QColor splashBg = darkSplash ? QColor(QStringLiteral("#14161a")) : QColor(QStringLiteral("#f4f5f7"));
    const QColor splashTrack = darkSplash ? QColor(QStringLiteral("#2d333d")) : QColor(QStringLiteral("#d9dde3"));
    const QColor splashAccent = darkSplash ? QColor(QStringLiteral("#6ea8fe")) : QColor(QStringLiteral("#255bd1"));
    const QColor splashCard = darkSplash ? QColor(QStringLiteral("#20242a")) : QColor(QStringLiteral("#ffffff"));
    const QColor splashBorder = darkSplash ? QColor(QStringLiteral("#3a404a")) : QColor(QStringLiteral("#d7dbe1"));

    auto makeSplashPixmap = [&](qreal progress) {
        QPixmap pm(420, 420);
        pm.fill(splashBg);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF ringRect(144, 144, 132, 132);
        QPen trackPen(splashTrack, 6, Qt::SolidLine, Qt::RoundCap);
        p.setPen(trackPen);
        p.drawArc(ringRect.adjusted(4, 4, -4, -4), 0, 360 * 16);
        QPen arcPen(splashAccent, 6, Qt::SolidLine, Qt::RoundCap);
        p.setPen(arcPen);
        const int span = int(-360 * 16 * qBound<qreal>(0.05, progress, 1.0));
        p.drawArc(ringRect.adjusted(4, 4, -4, -4), 90 * 16, span);
        const QRectF inner(168, 168, 84, 84);
        p.setPen(QPen(splashBorder, 1));
        p.setBrush(splashCard);
        p.drawEllipse(inner);
        p.setPen(splashAccent);
        QFont f = p.font();
        f.setPixelSize(34);
        p.setFont(f);
        p.drawText(inner, Qt::AlignCenter, QString(QChar(0x266A)));
        return pm;
    };

    QSplashScreen splash(makeSplashPixmap(0.12));
    splash.setWindowFlag(Qt::WindowStaysOnTopHint, false);
    splash.show();
    splash.repaint();
    app.processEvents();

    QElapsedTimer splashAnim;
    splashAnim.start();
    auto pumpSplash = [&]() {
        const qreal t = qBound<qreal>(0.0, splashAnim.elapsed() / 2200.0, 1.0);
        const qreal progress = 0.12 + (0.80 * (1.0 - qPow(1.0 - t, 3.0))); // ease-out, no fake 100%
        splash.setPixmap(makeSplashPixmap(progress));
        splash.repaint();
        app.processEvents();
    };
    pumpSplash();
#endif

#ifndef Q_OS_ANDROID
    shareSystemProxyWithFfmpeg();
    pumpSplash();
#else
    shareSystemProxyWithFfmpeg();
#endif

    ListeningStats listeningStats;
#ifndef Q_OS_ANDROID
    pumpSplash();
#endif
    MusicLibrary library;
    Player player;
    player.setListeningStats(&listeningStats);

    SoundCloudClient soundCloudClient;
    SpotifyClient spotifyClient;
    VkClient vkClient;
    DownloadManager downloader;

    QObject::connect(&soundCloudClient, &SoundCloudClient::playlistReady,
                     &player, [&player, &vkClient](const QVector<Song> &songs) {
                         // SoundCloud-РїР»РµР№Р»РёСЃС‚ Р·Р°РјРµРЅСЏРµС‚ РѕС‡РµСЂРµРґСЊ VK-РїРѕРёСЃРєР°.
                         vkClient.deactivate();
                         player.stop();
                         player.setPlaylist(songs);
                         if (!songs.isEmpty())
                             player.play(songs.first().source, songs.first().title,
                                         songs.first().artist);
                     });

    QObject::connect(&soundCloudClient, &SoundCloudClient::searchPlaybackRequested,
                     &player, [&player, &vkClient, &spotifyClient](const QVector<Song> &songs, int index) {
                         if (index < 0 || index >= songs.size())
                             return;
                         const Song song = songs.at(index);
                         vkClient.deactivate();
                         spotifyClient.deactivate();
                         player.stop();
                         player.setPlaylist(songs);
                         player.play(song.source, song.title, song.artist);
                     });

    QObject::connect(&spotifyClient, &SpotifyClient::searchPlaybackRequested,
                     &player, [&player, &soundCloudClient, &vkClient](const QVector<Song> &songs,
                                                                      int index) {
                         if (index < 0 || index >= songs.size())
                             return;
                         const Song song = songs.at(index);
                         soundCloudClient.deactivate();
                         vkClient.deactivate();
                         player.stop();
                         player.setPlaylist(songs);
                         player.play(song.source, song.title, song.artist);
                     });

    QObject::connect(&vkClient, &VkClient::searchPlaybackRequested,
                     &player, [&player, &soundCloudClient, &spotifyClient](const QVector<Song> &songs,
                                                                           int index) {
                         if (index < 0 || index >= songs.size())
                             return;
                         const Song song = songs.at(index);
                         soundCloudClient.deactivate();
                         spotifyClient.deactivate();
                         player.stop();
                         player.setPlaylist(songs);
                         player.play(song.source, song.title, song.artist);
                     });

    // VK РїРѕРґРїРёСЃС‹РІР°РµС‚ РїСЂСЏРјС‹Рµ СЃСЃС‹Р»РєРё РЅР° С‚СЂРµРєРё, Рё СЃСЂРѕРє РїРѕРґРїРёСЃРё РѕРіСЂР°РЅРёС‡РµРЅ.
    // Р•СЃР»Рё РїР»РµРµСЂ РЅРµ СЃРјРѕРі РѕС‚РєСЂС‹С‚СЊ СЃРѕС…СЂР°РЅС‘РЅРЅС‹Р№ Р°РґСЂРµСЃ, VkClient Р·Р°РїСЂР°С€РёРІР°РµС‚
    // СЃРІРµР¶РёР№ РїРѕ id С‚СЂРµРєР° Рё РїРѕРІС‚РѕСЂРЅРѕ Р·Р°РїСѓСЃРєР°РµС‚ РµРіРѕ С‚РµРј Р¶Рµ СЃРёРіРЅР°Р»РѕРј
    // searchPlaybackRequested (СЃРј. VkClient::refreshTrackUrl).
    QObject::connect(&player, &Player::playbackFailed, &vkClient,
                     [&vkClient](const QString &source) {
                         if (vkClient.active())
                             vkClient.refreshTrackUrl(source);
                     });

    // Р’РѕР·РІСЂР°С‚ Рє Р»РѕРєР°Р»СЊРЅРѕР№ Р±РёР±Р»РёРѕС‚РµРєРµ РґРѕР»Р¶РµРЅ РІРµСЂРЅСѓС‚СЊ Рё Р»РѕРєР°Р»СЊРЅСѓСЋ РѕС‡РµСЂРµРґСЊ,
    // РєРѕРіРґР° РЅРё РѕРґРёРЅ СЃРµС‚РµРІРѕР№ РёСЃС‚РѕС‡РЅРёРє Р±РѕР»СЊС€Рµ РЅРµ Р°РєС‚РёРІРµРЅ.
    const auto restoreLocalPlaylistIfIdle = [&library, &player, &soundCloudClient,
                                             &vkClient]() {
        if (soundCloudClient.active() || vkClient.active())
            return;
        player.stop();
        player.setPlaylist(library.songList());
    };
    QObject::connect(&soundCloudClient, &SoundCloudClient::activeChanged, &player,
                     [restoreLocalPlaylistIfIdle](bool) { restoreLocalPlaylistIfIdle(); });
    QObject::connect(&vkClient, &VkClient::activeChanged, &player,
                     [restoreLocalPlaylistIfIdle](bool) { restoreLocalPlaylistIfIdle(); });

    QObject::connect(&library, &MusicLibrary::songsChanged, &player,
                     [&library, &player, &soundCloudClient, &vkClient, &spotifyClient]() {
                         if (soundCloudClient.active() || vkClient.active() || spotifyClient.active())
                             return;
                         player.setPlaylist(library.songList());
                     });
    player.setPlaylist(library.songList());

    QQmlApplicationEngine engine;
#ifndef Q_OS_ANDROID
    pumpSplash();
#endif
    engine.rootContext()->setContextProperty(QStringLiteral("library"), &library);
    engine.rootContext()->setContextProperty(QStringLiteral("player"), &player);
    engine.rootContext()->setContextProperty(QStringLiteral("listeningStats"),
                                             &listeningStats);
    engine.rootContext()->setContextProperty(QStringLiteral("soundCloudClient"),
                                             &soundCloudClient);
    engine.rootContext()->setContextProperty(QStringLiteral("spotifyClient"), &spotifyClient);
    engine.rootContext()->setContextProperty(QStringLiteral("vkClient"), &vkClient);
    engine.rootContext()->setContextProperty(QStringLiteral("downloader"), &downloader);
    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection);
#ifndef Q_OS_ANDROID
    pumpSplash();
#endif
    engine.loadFromModule("SomeSic", "Main");

    if (engine.rootObjects().isEmpty())
        return -1;

    // Show main window (it starts hidden so splash is visible first), then hide splash.
    const auto roots = engine.rootObjects();
    if (!roots.isEmpty()) {
        if (auto *win = qobject_cast<QQuickWindow *>(roots.first())) {
            win->show();
            win->requestActivate();
        }
    }
#ifndef Q_OS_ANDROID
    splash.close();
#endif

    return app.exec();
}

