#pragma once

// Paths between QML and the file system. QML hands them over as either a plain
// path or a file:// URL, depending on whether they came from a text field or a
// file dialog.

#include <QDir>
#include <QString>
#include <QUrl>

#include <filesystem>

namespace seventhslide::app {

[[nodiscard]] inline std::filesystem::path local_path_from_qml(const QString& raw)
{
    QString path = raw;
    if (path.startsWith(QStringLiteral("file://"))) {
        path = QUrl(path).toLocalFile();
    }
    return std::filesystem::path(path.toStdString());
}

/// A path as the system writes it (backslashes on Windows, whichever way a
/// folder chosen as a URL came in), through UTF-16 so no code page is
/// involved.
[[nodiscard]] inline QString path_text(const std::filesystem::path& path)
{
    return QDir::toNativeSeparators(QString::fromStdU16String(path.u16string()));
}

}  // namespace seventhslide::app
