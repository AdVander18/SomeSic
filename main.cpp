#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>

#ifdef Q_OS_ANDROID
#include <QGuiApplication>
#else
#include <QApplication>
#endif

#include "listeningstats.h"
#include "musiclibrary.h"
#include "player.h"
#include "soundcloudclient.h"

int main(int argc, char *argv[])
{
#ifdef Q_OS_ANDROID
    QGuiApplication app(argc, argv);
#else
    QApplication app(argc, argv);
#endif

    QCoreApplication::setApplicationName(QStringLiteral("SomeSic"));
    QCoreApplication::setOrganizationName(QStringLiteral("SomeSic"));

    ListeningStats listeningStats;
    MusicLibrary library;
    Player player;
    player.setListeningStats(&listeningStats);

    SoundCloudClient soundCloudClient;

    QObject::connect(&soundCloudClient, &SoundCloudClient::playlistReady,
                     &player, [&player](const QVector<Song> &songs) {
                         player.stop();
                         player.setPlaylist(songs);
                         if (!songs.isEmpty())
                             player.play(songs.first().source, songs.first().title,
                                         songs.first().artist);
                     });

    QObject::connect(&soundCloudClient, &SoundCloudClient::activeChanged, &player,
                     [&library, &player](bool active) {
                         if (active)
                             return;
                         // Возврат к локальной библиотеке должен вернуть и
                         // локальную очередь: иначе next/random продолжают
                         // ходить по SoundCloud-плейлисту.
                         player.stop();
                         player.setPlaylist(library.songList());
                     });

    QObject::connect(&library, &MusicLibrary::songsChanged, &player,
                     [&library, &player, &soundCloudClient]() {
                         // Пока активен SoundCloud-плейлист, локальная библиотека не подменяет очередь.
                         if (soundCloudClient.active())
                             return;
                         player.setPlaylist(library.songList());
                     });
    player.setPlaylist(library.songList());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("library"), &library);
    engine.rootContext()->setContextProperty(QStringLiteral("player"), &player);
    engine.rootContext()->setContextProperty(QStringLiteral("listeningStats"),
                                             &listeningStats);
    engine.rootContext()->setContextProperty(QStringLiteral("soundCloudClient"),
                                             &soundCloudClient);
    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection);
    engine.loadFromModule("SomeSic", "Main");

    if (engine.rootObjects().isEmpty())
        return -1;

    return app.exec();
}