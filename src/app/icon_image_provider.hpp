#pragma once

#include "function_image_provider.hpp"

#include <QString>

namespace seventhslide::app {

/// ``svg`` (a whole SVG document) as an ``image://ssicon`` URL the provider
/// below draws: base64url without padding.
[[nodiscard]] QString svg_icon_url(const QString& svg);

/// Draws ``image://ssicon/<base64url of an SVG document>``. Not a ``data:``
/// URL, which Qt loads on another thread: a glyph changing its ink would be
/// blank for a frame.
class IconImageProvider final : public FunctionImageProvider {
public:
    IconImageProvider();
};

} // namespace seventhslide::app
