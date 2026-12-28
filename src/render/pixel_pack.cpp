#include <seventhslide/render/pixel_pack.hpp>

#include <seventhslide/render/offscreen_sink.hpp>  // even_dim

#include <QRgb>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>

namespace seventhslide::render {
namespace {

/// RGB to limited-range YUV in 8.8 fixed point: a row each for Y, U and V.
struct Coefficients {
    int y[3];
    int u[3];
    int v[3];
};

constexpr Coefficients k_bt601{{66, 129, 25}, {-38, -74, 112}, {112, -94, -18}};
constexpr Coefficients k_bt709{{47, 157, 16}, {-26, -86, 112}, {112, -102, -10}};

/// Whether every pixel of a row of ``n`` is opaque. Such a row reads the
/// same in ARGB32 and ARGB32_Premultiplied.
[[nodiscard]] bool opaque_row(const QRgb* line, int n) noexcept
{
    QRgb all = 0xff000000U;
    for (int x = 0; x < n; ++x) {
        all &= line[x];
    }
    return (all & 0xff000000U) == 0xff000000U;
}

/// Row ``y`` of ``src`` as Qt converts it to ARGB32.
[[nodiscard]] QImage straight_row(const QImage& src, int y)
{
    const QImage row(src.constScanLine(y), src.width(), 1, src.bytesPerLine(), src.format());
    return row.convertToFormat(QImage::Format_ARGB32);
}

/// Whether no color leaves the limited range, 16 to 235 and 16 to 240 for
/// chroma: nothing is clamped, and each sum fits in 16 bits.
[[nodiscard]] constexpr bool within_range(const Coefficients& k)
{
    const auto chroma = [](const int (&row)[3]) {
        int up = 0;
        int down = 0;
        for (const int part : row) {
            (part > 0 ? up : down) += part;
        }
        return up == 112 && down == -112;
    };
    return k.y[0] > 0 && k.y[1] > 0 && k.y[2] > 0 && k.y[0] + k.y[1] + k.y[2] == 220
           && chroma(k.u) && chroma(k.v);
}
static_assert(within_range(k_bt601) && within_range(k_bt709));

/// A row of the matrix for one color, added to ``zero``. The sum is cut to 16
/// bits so that the compiler multiplies in 16, twice as many at once as in 32.
[[nodiscard]] constexpr std::uint32_t yuv_part(const int (&row)[3], QRgb color, int zero) noexcept
{
    const auto sum = static_cast<std::uint16_t>(row[0] * qRed(color) + row[1] * qGreen(color)
                                                + row[2] * qBlue(color) + 128 + 256 * zero);
    return std::uint32_t{sum} >> 8;
}

/// ``pairs`` pairs of pixels as 4:2:2. Chroma is taken from the even pixel of
/// each, which is what both transports expect. The matrix is known when this
/// is compiled, a pair is written as one word, and ``i`` is as wide as a
/// pointer, so that the compiler works on several at once.
template <const Coefficients& k>
void pack_row(const QRgb* line, qsizetype pairs, Yuv422Order order, std::uint8_t* dst)
{
    static_assert(std::endian::native == std::endian::little);
    const int luma = order == Yuv422Order::Yuyv ? 0 : 8;
    const int chroma = 8 - luma;
    for (qsizetype i = 0; i < pairs; ++i) {
        const QRgb even = line[2 * i];
        const QRgb odd = line[2 * i + 1];
        const std::uint32_t pair =
            (yuv_part(k.y, even, 16) | yuv_part(k.y, odd, 16) << 16) << luma
            | (yuv_part(k.u, even, 128) | yuv_part(k.v, even, 128) << 16) << chroma;
        std::memcpy(dst + 4 * i, &pair, sizeof(pair));
    }
}

}  // namespace

bool pack_yuv422(const QImage& image, Yuv422Order order, YuvMatrix matrix, std::uint8_t* dst,
                 qsizetype dst_stride)
{
    QImage src = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = even_dim(src.width());
    if (src.isNull() || dst == nullptr || dst_stride < qsizetype(w) * 2) {
        return false;
    }
    if (src.width() == 1) {
        src = src.scaled(w, src.height());  // its one pixel, twice
    }
    const auto pack = matrix == YuvMatrix::Bt709 ? pack_row<k_bt709> : pack_row<k_bt601>;
    // Over black: the premultiplied color, whatever the alpha.
    for (int y = 0; y < src.height(); ++y) {
        pack(reinterpret_cast<const QRgb*>(src.constScanLine(y)), w / 2, order,
             dst + dst_stride * qsizetype(y));
    }
    return true;
}

void encode_yuyv_into(const QImage& image, QByteArray& out)
{
    const qsizetype stride = qsizetype(even_dim(image.width())) * 2;
    out.resize(stride * qsizetype(image.height()));
    if (!pack_yuv422(image, Yuv422Order::Yuyv, YuvMatrix::Bt601,
                     reinterpret_cast<std::uint8_t*>(out.data()), stride)) {
        out.clear();
    }
}

QByteArray encode_yuyv(const QImage& image)
{
    QByteArray out;
    encode_yuyv_into(image, out);
    return out;
}

bool write_bgra(const QImage& image, BgraAlpha alpha, std::uint8_t* dst, qsizetype dst_stride,
                int rows, RowOrder order)
{
    const QImage src = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (src.isNull() || dst == nullptr || dst_stride < 0 || rows < 0) {
        return false;
    }
    const int width = src.width();
    const int copy_rows = std::min(rows, src.height());
    const qsizetype copy_bytes = std::min(dst_stride, qsizetype(width) * 4);
    const auto row_at = [&](int y) {
        return dst + dst_stride * qsizetype(order == RowOrder::BottomUp ? rows - 1 - y : y);
    };
    // Held until the next row's is made, with straight_row's wrapper let go
    // before the copy: otherwise the rows take up to a tenth longer at 4K on
    // a Mac.
    QImage straight;
    for (int y = 0; y < copy_rows; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        std::uint8_t* row = row_at(y);
        if (alpha == BgraAlpha::Premultiplied || opaque_row(line, width)) {
            std::memcpy(row, line, std::size_t(copy_bytes));
        } else if (alpha == BgraAlpha::Straight) {
            straight = straight_row(src, y);
            if (straight.isNull()) {
                return false;
            }
            std::memcpy(row, straight.constScanLine(0), std::size_t(copy_bytes));
        } else {
            auto* out = reinterpret_cast<QRgb*>(row);
            for (qsizetype x = 0; x < copy_bytes / 4; ++x) {
                out[x] = line[x] | 0xff000000U;
            }
        }
        // What the picture does not cover of the row is cleared.
        std::memset(row + copy_bytes, 0, std::size_t(dst_stride - copy_bytes));
    }
    for (int y = copy_rows; y < rows; ++y) {
        std::memset(row_at(y), 0, std::size_t(dst_stride));
    }
    return true;
}

}  // namespace seventhslide::render
