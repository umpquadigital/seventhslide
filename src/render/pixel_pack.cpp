#include <seventhslide/render/pixel_pack.hpp>

#include <seventhslide/render/offscreen_sink.hpp>  // even_dim

#include <QRgb>

#include <algorithm>
#include <cstring>
#include <vector>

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
/// same in RGB32, ARGB32 and ARGB32_Premultiplied.
[[nodiscard]] bool opaque_row(const QRgb* line, int n) noexcept
{
    QRgb all = 0xff000000U;
    for (int x = 0; x < n; ++x) {
        all &= line[x];
    }
    return (all & 0xff000000U) == 0xff000000U;
}

/// The format ``alpha`` reads as, and what other formats are converted to.
[[nodiscard]] QImage::Format format_for(BgraAlpha alpha) noexcept
{
    return alpha == BgraAlpha::Straight ? QImage::Format_ARGB32
                                        : QImage::Format_ARGB32_Premultiplied;
}

/// Row ``y`` of ``image`` (RGB32, ARGB32 or ARGB32_Premultiplied) with alpha
/// as ``alpha`` says: an opaque row as it is, any other through Qt, so the
/// bytes are always Qt's own. Over black is the premultiplied row with alpha
/// 255; an RGB32 picture is opaque already, whatever its fourth byte holds.
/// ``colour_only``: the row's alpha is not read, so over black need not set it.
class RowReader {
public:
    RowReader(const QImage& image, BgraAlpha alpha, bool colour_only = false)
        : image_(image)
        , alpha_(alpha)
        , to_(format_for(alpha))
        , colour_only_(colour_only)
    {
    }

    [[nodiscard]] const QRgb* row(int y)
    {
        const int width = image_.width();
        const auto* line = reinterpret_cast<const QRgb*>(image_.constScanLine(y));
        const bool as_it_is = alpha_ == BgraAlpha::Opaque
                                  ? image_.format() == QImage::Format_RGB32
                                  : image_.format() == to_;
        if (as_it_is || opaque_row(line, width)) {
            return line;
        }
        if (image_.format() != to_) {
            const QImage one(image_.constScanLine(y), width, 1, image_.bytesPerLine(),
                             image_.format());
            converted_ = one.convertToFormat(to_);
            if (converted_.isNull()) {
                return nullptr;
            }
            line = reinterpret_cast<const QRgb*>(converted_.constScanLine(0));
        }
        if (alpha_ != BgraAlpha::Opaque || colour_only_) {
            return line;
        }
        black_.resize(std::size_t(width));
        for (int x = 0; x < width; ++x) {
            black_[std::size_t(x)] = line[x] | 0xff000000U;
        }
        return black_.data();
    }

private:
    const QImage& image_;
    BgraAlpha alpha_;
    QImage::Format to_;
    bool colour_only_;
    QImage converted_;
    std::vector<QRgb> black_;
};

[[nodiscard]] bool reads_directly(QImage::Format format) noexcept
{
    return format == QImage::Format_RGB32 || format == QImage::Format_ARGB32
           || format == QImage::Format_ARGB32_Premultiplied;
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
    if (image.isNull() || image.width() <= 0 || image.height() <= 0 || dst == nullptr) {
        return false;
    }
    const int w = even_dim(image.width());
    if (dst_stride < qsizetype(w) * 2) {
        return false;
    }
    const Coefficients& k = matrix == YuvMatrix::Bt709 ? k_bt709 : k_bt601;
    QImage converted;
    const QImage* src = &image;
    if (!reads_directly(image.format())) {
        converted = image.convertToFormat(format_for(BgraAlpha::Opaque));
        if (converted.isNull()) {
            return false;
        }
        src = &converted;
    }
    // Over black: pack_row reads only the colour.
    RowReader rows(*src, BgraAlpha::Opaque, true);
    for (int y = 0; y < src->height(); ++y) {
        const QRgb* line = rows.row(y);
        if (line == nullptr) {
            return false;
        }
        pack_row(line, src->width(), w, order, k, dst + dst_stride * qsizetype(y));
    }
    return true;
}

bool encode_yuyv_into(const QImage& image, QByteArray& out)
{
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        out.clear();
        return false;
    }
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
    if (image.isNull() || dst == nullptr || dst_stride < 0 || rows < 0) {
        return false;
    }
    QImage converted;
    const QImage* src = &image;
    if (!reads_directly(image.format())) {
        converted = image.convertToFormat(format_for(alpha));
        if (converted.isNull()) {
            return false;
        }
        src = &converted;
    }
    RowReader reader(*src, alpha);
    const int copy_rows = std::min(rows, src->height());
    const qsizetype copy_bytes = std::min(dst_stride, qsizetype(src->width()) * 4);
    for (int y = 0; y < copy_rows; ++y) {
        const QRgb* line = reader.row(y);
        if (line == nullptr) {
            return false;
        }
        std::uint8_t* row = dst + dst_stride * qsizetype(y);
        std::memcpy(row, line, std::size_t(copy_bytes));
        // What the picture does not cover of the row is cleared.
        std::memset(row + copy_bytes, 0, std::size_t(dst_stride - copy_bytes));
    }
    for (int y = copy_rows; y < rows; ++y) {
        std::memset(dst + dst_stride * qsizetype(y), 0, std::size_t(dst_stride));
    }
    return true;
}

}  // namespace seventhslide::render
