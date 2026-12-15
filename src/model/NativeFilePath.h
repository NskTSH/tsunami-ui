#pragma once

#include <QDir>
#include <QFileInfo>
#include <QString>

// A path the user picks may pass through a junction or symbolic link of their
// own (a data folder linked to another drive). The admission checks refuse
// linked paths, so such a path is replaced once by the real path it names.
// A path without links is returned unchanged, so mapped network drives keep
// their spelling.
inline QString WithoutUserLinks(const QString& path)
{
    if (path.isEmpty()) return path;
    QString current = QFileInfo(path).absoluteFilePath();
    bool linked = false;
    for (int depth = 0; depth < 1024 && !linked; ++depth) {
        const QFileInfo info(current);
        linked = info.isSymLink() || info.isJunction();
        const QString parent = info.absolutePath();
        if (parent == current) break;
        current = parent;
    }
    if (!linked) return path;
    const QString real = QFileInfo(path).canonicalFilePath();
    return real.isEmpty() ? path : real;
}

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
