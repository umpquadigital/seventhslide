#include "ffmpeg_picture.hpp"

extern "C" {
#include <libavutil/mem.h>
}

#include <QPixelFormat>

#include <cstddef>

namespace seventhslide::app {

QImage picture_for_ffmpeg(int width, int height, QImage::Format format)
{
    // Four times what was seen written past the end, 60 bytes.
    constexpr qsizetype k_room_bytes = 256;
    if (width <= 0 || height <= 0) {
        return {};
    }
    // The lines are as a QImage of its own has them, which a texture takes
    // without a copy.
    const qsizetype stride = (qsizetype(width) * QImage::toPixelFormat(format).bitsPerPixel() + 31) / 32 * 4;
    auto* pixels =
        static_cast<uchar*>(av_malloc(static_cast<std::size_t>(stride * height + k_room_bytes)));
    if (pixels == nullptr) {
        return {};
    }
    QImage picture(pixels, width, height, stride, format, av_free, pixels);
    if (picture.isNull()) {
        av_free(pixels);
    }
    return picture;
}

} // namespace seventhslide::app
