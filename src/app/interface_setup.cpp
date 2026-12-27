#include "interface_setup.hpp"

#include "plurals.hpp"
#include "ui_font.hpp"

#include <seventhslide/version.hpp>

#include <QGuiApplication>
#include <QString>

#include <clocale>

namespace seventhslide::app {

QFont set_up_interface()
{
    install_english_plurals();
    QGuiApplication::setApplicationName(QStringLiteral("SeventhSlide"));
    QGuiApplication::setOrganizationName(QStringLiteral("SeventhSlide"));
    QGuiApplication::setApplicationVersion(QString::fromUtf8(version_string()));
    // Qt may reset locales during construction - force C numeric again for mpv.
    std::setlocale(LC_NUMERIC, "C");
    // gtk3/GNOME platform theme stamps Cantarell/Adwaita onto the app font
    // during QGuiApplication construction. Pin chrome to a compact stack so
    // XFCE, GNOME, Windows, and macOS share the same metrics.
    const QFont font = operator_ui_font();
    QGuiApplication::setFont(font);
    use_operator_ui_style();
    return font;
}

}  // namespace seventhslide::app
