#pragma once

// A sans family a test can paint text in on any machine.

#include <QFontDatabase>
#include <QLatin1StringView>
#include <QStringList>

#include <string>

namespace seventhslide::test {

/// A sans family this machine has. Naming one it lacks (DejaVu Sans on a Mac)
/// makes Qt search every installed font for an alias the first time it is
/// asked: about 850 ms on macOS, spent on the compositor thread inside the
/// first composite, by which time a wall-clock fade is already over.
[[nodiscard]] inline const std::string& sans_family()
{
    static const std::string family = [] {
        const QStringList installed = QFontDatabase::families();
        for (const char* name : {"DejaVu Sans", "Helvetica", "Arial"}) {
            if (installed.contains(QLatin1StringView(name))) {
                return std::string(name);
            }
        }
        return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family().toStdString();
    }();
    return family;
}

}  // namespace seventhslide::test
