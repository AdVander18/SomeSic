#ifndef PLAYBACKLOG_H
#define PLAYBACKLOG_H

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>

// Диагностический журнал воспроизведения. Сбои сетевого потока зависят от
// состояния сети и воспроизводятся не каждый раз, а в приложении, запущенном
// из IDE или ярлыка, поток stderr обычно никуда не сохраняется. Поэтому
// пишем их в файл рядом с настройками (см. Player::logPlaybackIssue).
inline void logPlaybackIssue(const QString &text)
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);

    const QString path = dir + QStringLiteral("/playback.log");
    const QFileInfo info(path);
    if (info.exists() && info.size() > 512 * 1024) {
        QFile::remove(path + QStringLiteral(".old"));
        QFile::rename(path, path + QStringLiteral(".old"));
    }

    QFile file(path);
    if (!file.open(QIODevice::Append | QIODevice::Text))
        return;
    const QString line = QDateTime::currentDateTime().toString(Qt::ISODate)
            + QLatin1Char(' ') + text + QLatin1Char('\n');
    file.write(line.toUtf8());
}

#endif // PLAYBACKLOG_H
