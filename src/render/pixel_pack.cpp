#include <seventhslide/render/pixel_pack.hpp>

#include <seventhslide/render/offscreen_sink.hpp>  // even_dim

#include <QRgb>

#include <algorithm>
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

/// One row of 4:2:2. Chroma is taken from the even pixel of each pair, which
/// is what both transports expect.
void pack_row(const QRgb* line, int src_width, int even_width, Yuv422Order order,
              const Coefficients& k, std::uint8_t* dst)
{
    const auto luma = [&k](int r, int g, int b) {
        return std::clamp(((k.y[0] * r + k.y[1] * g + k.y[2] * b + 128) >> 8) + 16, 0, 255);
    };
    for (int x = 0; x < even_width; x += 2) {
        const QRgb p0 = line[x];
        const QRgb p1 = line[std::min(x + 1, src_width - 1)];
        const int r0 = qRed(p0);
        const int g0 = qGreen(p0);
        const int b0 = qBlue(p0);
        const int r1 = qRed(p1);
        const int g1 = qGreen(p1);
        const int b1 = qBlue(p1);

        const int y0 = luma(r0, g0, b0);
        const int y1 = luma(r1, g1, b1);
        const int u =
            std::clamp(((k.u[0] * r0 + k.u[1] * g0 + k.u[2] * b0 + 128) >> 8) + 128, 0, 255);
        const int v =
            std::clamp(((k.v[0] * r0 + k.v[1] * g0 + k.v[2] * b0 + 128) >> 8) + 128, 0, 255);

        if (order == Yuv422Order::Yuyv) {
            *dst++ = static_cast<std::uint8_t>(y0);
            *dst++ = static_cast<std::uint8_t>(u);
            *dst++ = static_cast<std::uint8_t>(y1);
            *dst++ = static_cast<std::uint8_t>(v);
        } else {
            *dst++ = static_cast<std::uint8_t>(u);
            *dst++ = static_cast<std::uint8_t>(y0);
            *dst++ = static_cast<std::uint8_t>(v);
            *dst++ = static_cast<std::uint8_t>(y1);
        }
    }
}

}  // namespace

bool pack_yuv422(const QImage& image, Yuv422Order order, YuvMatrix matrix, std::uint8_t* dst,
                 qsizetype dst_stride)
{
    const QImage src = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = even_dim(src.width());
    if (src.isNull() || dst == nullptr || dst_stride < qsizetype(w) * 2) {
        return false;
    }
    const Coefficients& k = matrix == YuvMatrix::Bt709 ? k_bt709 : k_bt601;
    // Over black: the premultiplied color, whatever the alpha.
    for (int y = 0; y < src.height(); ++y) {
        pack_row(reinterpret_cast<const QRgb*>(src.constScanLine(y)), src.width(), w, order, k,
                 dst + dst_stride * qsizetype(y));
    }
    return true;
}

bool encode_yuyv_into(const QImage& image, QByteArray& out)
{
    const qsizetype stride = qsizetype(even_dim(image.width())) * 2;
    out.resize(stride * qsizetype(image.height()));
    if (!pack_yuv422(image, Yuv422Order::Yuyv, YuvMatrix::Bt601,
                     reinterpret_cast<std::uint8_t*>(out.data()), stride)) {
        out.clear();
        return false;
    }
    return true;
}

QByteArray encode_yuyv(const QImage& image)
{
    QByteArray out;
    (void)encode_yuyv_into(image, out);
    return out;
}

bool write_bgra(const QImage& image, BgraAlpha alpha, std::uint8_t* dst, qsizetype dst_stride,
                int rows)
{
    const QImage src = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (src.isNull() || dst == nullptr || dst_stride < 0 || rows < 0) {
        return false;
    }
    const int width = src.width();
    const int copy_rows = std::min(rows, src.height());
    const qsizetype copy_bytes = std::min(dst_stride, qsizetype(width) * 4);
    // Held until the next row's is made, with straight_row's wrapper let go
    // before the copy: otherwise the rows take up to a tenth longer at 4K on
    // a Mac.
    QImage straight;
    for (int y = 0; y < copy_rows; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        std::uint8_t* row = dst + dst_stride * qsizetype(y);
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
        std::memset(dst + dst_stride * qsizetype(y), 0, std::size_t(dst_stride));
    }
    return true;
}

}  // namespace seventhslide::render
