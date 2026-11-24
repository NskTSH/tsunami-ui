#pragma once

#include <QDir>
#include <QFileInfo>
#include <QString>

// Validate the ordinary path before calling this adapter. QLockFile's Windows
// unlock and HDF5's CRT file access need an explicit extended native spelling
// to support paths beyond MAX_PATH. Qt file operations keep the ordinary path.
inline QString NativeFilePath(const QString& path)
{
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(path);
    if (native.startsWith(QStringLiteral("\\\\?\\")) || native.startsWith(QStringLiteral("\\\\.\\")))
        return native;
    const QString absolute = QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    return absolute.startsWith(QStringLiteral("\\\\"))
        ? QStringLiteral("\\\\?\\UNC\\") + absolute.mid(2)
        : QStringLiteral("\\\\?\\") + absolute;
#else
    return path;
#endif
}
