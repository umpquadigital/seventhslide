#include "css_color_qml.hpp"

#include <seventhslide/render/css_color.hpp>

namespace seventhslide::app {

QString CssColor::canonical(const QString& css) const
{
    return QString::fromStdString(render::css_color_hex(css.toStdString()));
}

}  // namespace seventhslide::app
