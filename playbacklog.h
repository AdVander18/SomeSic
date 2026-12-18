#ifndef PLAYBACKLOG_H
#define PLAYBACKLOG_H

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>

// Простой файловый лог воспроизведения. Нужен для отладки проблем,
// которые не воспроизводятся под отладчиком или когда stderr недоступен.
// Путь: <AppDataLocation>/playback.log (см. Player::logPlaybackIssue).
inline void logPlaybackIssue(const QString &text)
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        return;

    QDir().mkpath(dir);
    QFile file(dir + QStringLiteral("/playback.log"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;

    // Не даём файлу расти бесконечно.
    if (file.size() > 512 * 1024) {
        file.resize(0);
        file.seek(0);
    }

    const QString line = QDateTime::currentDateTime().toString(Qt::ISODate)
            + QLatin1Char(' ') + text + QLatin1Char('\n');
    file.write(line.toUtf8());
}

#endif // PLAYBACKLOG_H
