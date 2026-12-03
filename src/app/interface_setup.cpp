#include "interface_setup.hpp"

#include "ui_font.hpp"

#include <seventhslide/render/mpv_media_player.hpp>

#include <QGuiApplication>

#include <clocale>

namespace seventhslide::app {

QFont set_up_interface()
{
    // Qt may reset locales during construction - force C numeric again for mpv.
    std::setlocale(LC_NUMERIC, "C");
    // mpv readies its libraries on the thread that makes its cores, so the
    // first video starts as soon as later ones do.
    render::MpvMediaPlayer::warm_up();
    // gtk3/GNOME platform theme stamps Cantarell/Adwaita onto the app font
    // during QGuiApplication construction. Pin chrome to a compact stack so
    // XFCE, GNOME, Windows, and macOS share the same metrics.
    const QFont font = operator_ui_font();
    QGuiApplication::setFont(font);
    use_operator_ui_style();
    return font;
}

}  // namespace seventhslide::app
