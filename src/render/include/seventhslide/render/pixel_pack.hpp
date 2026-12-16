#pragma once

// The pixel formats the offscreen sinks send, written from a composite.
//
// v4l2loopback wants YUYV - Y,U,Y,V in memory. DeckLink's bmdFormat8BitYUV
// ('2vuy') wants UYVY - U,Y,V,Y. Limited-range maths in BT.601 or BT.709,
// either byte order, so they are one loop with flags rather than encoders that
// can drift apart. NDI and DeckLink's BGRA take Qt's ARGB32 bytes, its
// ARGB32_Premultiplied bytes, or the picture over black.
//
// A picture with no alpha of its own is sent over black: what the compositor
// paints is premultiplied, so a see-through pixel's colour is already its
// share over black. (Qt's RGB32 copy would un-premultiply it, making a 50%
// white pixel full white.)
//
// Each reads RGB32, ARGB32 and ARGB32_Premultiplied pictures as they are, and
// writes into memory the caller keeps, so a frame costs no picture of its own:
// the bytes are those of the picture converted to the format first.
// Seam: Qt Gui only.

#include <QByteArray>
#include <QImage>

#include <cstdint>

namespace seventhslide::render {

/// Byte order of a packed 4:2:2 chroma pair.
enum class Yuv422Order {
    Yuyv,  ///< Y0,U,Y1,V - v4l2 V4L2_PIX_FMT_YUYV
    Uyvy,  ///< U,Y0,V,Y1 - DeckLink bmdFormat8BitYUV ('2vuy')
};

/// How a BGRA picture carries alpha.
enum class BgraAlpha {
    Opaque,         ///< over black, alpha 255 (NDI's BGRX, an unkeyed card)
    Straight,       ///< Qt's ARGB32: NDI's BGRA, DeckLink's internal keyer, unshaped fill
    Premultiplied,  ///< Qt's ARGB32_Premultiplied: shaped fill and key
};

/// The colour matrix of a YUV picture.
enum class YuvMatrix {
    Bt601,  ///< SD
    Bt709,  ///< HD
};

/// The matrix video of ``height`` lines is in: BT.709 from 720 lines up,
/// BT.601 below. DeckLink's input and output both follow it.
[[nodiscard]] constexpr YuvMatrix video_yuv_matrix(int height) noexcept
{
    return height >= 720 ? YuvMatrix::Bt709 : YuvMatrix::Bt601;
}

/**
 * Pack ``image``, over black, as 4:2:2 straight into caller memory.
 *
 * ``dst_stride`` is bytes per destination row, which is why this exists: a
 * DeckLink frame buffer pads its rows (IDeckLinkVideoFrame::GetRowBytes) and
 * must be written in place rather than packed tight and copied again.
 *
 * Width is forced even - 4:2:2 cannot carry an odd width. Returns false when
 * the image is unusable or ``dst_stride`` is too narrow for the row.
 */
[[nodiscard]] bool pack_yuv422(const QImage& image,
                               Yuv422Order order,
                               YuvMatrix matrix,
                               std::uint8_t* dst,
                               qsizetype dst_stride);

/// Tightly packed YUYV 4:2:2 (BT.601 limited). Width is forced even.
[[nodiscard]] QByteArray encode_yuyv(const QImage& image);
/// The same into ``out``, whose memory is kept when it is the right size and
/// no other holds it. False (``out`` empty) for an unusable image.
bool encode_yuyv_into(const QImage& image, QByteArray& out);

/**
 * ``image``'s BGRA bytes with ``alpha`` carried as it says, straight into
 * ``rows`` rows of ``dst_stride`` bytes at ``dst``. An RGB32 picture is
 * opaque already, so for BgraAlpha::Opaque its bytes are copied as they are.
 *
 * Each row takes as much of the picture's row as fits; what is left of a
 * row, and every row below the picture, is cleared. False when the image is
 * unusable.
 */
bool write_bgra(const QImage& image, BgraAlpha alpha, std::uint8_t* dst, qsizetype dst_stride,
                int rows);

}  // namespace seventhslide::render
