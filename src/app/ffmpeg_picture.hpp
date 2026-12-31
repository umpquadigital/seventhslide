#pragma once

#include <QImage>

namespace seventhslide::app {

/// A picture of ``width`` by ``height`` for ``sws_scale`` to write, its pixels
/// not set. FFmpeg writes several pixels at a time, so past the end of the last
/// line: there is room for that after it, which a plain ``QImage`` lacks.
/// Null when it is too large, or empty.
[[nodiscard]] QImage picture_for_ffmpeg(int width, int height, QImage::Format format);

} // namespace seventhslide::app
