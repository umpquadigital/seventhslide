#pragma once

#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QImage>
#include <QRect>
#include <QSize>
#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <vector>

namespace seventhslide::test {

/// A picture whose pixels all but never match their neighbors: the ``n``th of a
/// run, no two of them alike.
[[nodiscard]] inline QImage test_pattern(int w, int h, int n = 0)
{
    QImage img(w, h, QImage::Format_RGB32);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            img.setPixel(x, y, qRgb((x * 7 + n * 40) & 255, (y * 3) & 255, (x ^ (y + n)) & 255));
        }
    }
    return img;
}

[[nodiscard]] inline QImage solid_image(
    QSize size, const QColor& color, QImage::Format format = QImage::Format_ARGB32_Premultiplied)
{
    QImage picture(size, format);
    picture.fill(color);
    return picture;
}

/// Saves ``picture`` at ``path``, whose folder is made too.
inline void save_picture(const std::filesystem::path& path, const QImage& picture)
{
    std::filesystem::create_directories(path.parent_path());
    REQUIRE(picture.save(QString::fromStdString(path.string())));
}

/// The same for a picture all of ``color``.
inline void save_picture(const std::filesystem::path& path, QSize size, const QColor& color)
{
    save_picture(path, solid_image(size, color, QImage::Format_RGB32));
}

/// Eight pictures of ``size``, each filled with a color of its own.
[[nodiscard]] inline std::vector<QImage> colored_pictures(
    QSize size, QImage::Format format = QImage::Format_ARGB32_Premultiplied)
{
    std::vector<QImage> pictures;
    for (int i = 0; i < 8; ++i) {
        pictures.push_back(solid_image(size, QColor::fromHsv(i * 40, 160, 200), format));
    }
    return pictures;
}

[[nodiscard]] inline QColor centre(const QImage& image)
{
    return image.pixelColor(image.width() / 2, image.height() / 2);
}

/// Whether each of ``px``'s channels is within ``tol`` of r, g and b.
[[nodiscard]] inline bool nearly_rgb(QRgb px, int r, int g, int b, int tol = 12) noexcept
{
    return std::abs(qRed(px) - r) <= tol && std::abs(qGreen(px) - g) <= tol
        && std::abs(qBlue(px) - b) <= tol;
}

[[nodiscard]] inline bool near_black(QRgb px, int tol) noexcept
{
    return qRed(px) <= tol && qGreen(px) <= tol && qBlue(px) <= tol;
}

/// Mean absolute difference per channel across all pixels (0 = identical).
[[nodiscard]] inline double mean_abs_diff(const QImage& a, const QImage& b)
{
    if (a.size() != b.size() || a.isNull() || b.isNull()) {
        return 1e9;
    }
    const QImage aa = a.convertToFormat(QImage::Format_ARGB32);
    const QImage bb = b.convertToFormat(QImage::Format_ARGB32);
    double sum = 0;
    const qint64 n = static_cast<qint64>(aa.width()) * aa.height() * 3;
    for (int y = 0; y < aa.height(); ++y) {
        for (int x = 0; x < aa.width(); ++x) {
            const QRgb pa = aa.pixel(x, y);
            const QRgb pb = bb.pixel(x, y);
            sum += std::abs(qRed(pa) - qRed(pb));
            sum += std::abs(qGreen(pa) - qGreen(pb));
            sum += std::abs(qBlue(pa) - qBlue(pb));
        }
    }
    return sum / static_cast<double>(n);
}

/// The largest difference in any channel of any pixel, alpha too; 256 for
/// pictures of different sizes.
[[nodiscard]] inline int largest_diff(const QImage& a, const QImage& b)
{
    if (a.size() != b.size()) {
        return 256;
    }
    int most = 0;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            const QRgb p = a.pixel(x, y);
            const QRgb q = b.pixel(x, y);
            most = std::max({most, std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)),
                             std::abs(qBlue(p) - qBlue(q)), std::abs(qAlpha(p) - qAlpha(q))});
        }
    }
    return most;
}

/// How many pixels differ by more than ``tol`` in a channel; all of them for
/// pictures of different sizes.
[[nodiscard]] inline int count_differing(const QImage& a, const QImage& b, int tol)
{
    if (a.size() != b.size()) {
        return std::numeric_limits<int>::max();
    }
    int n = 0;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            const QRgb p = a.pixel(x, y);
            const QRgb q = b.pixel(x, y);
            if (std::abs(qRed(p) - qRed(q)) > tol || std::abs(qGreen(p) - qGreen(q)) > tol
                || std::abs(qBlue(p) - qBlue(q)) > tol || std::abs(qAlpha(p) - qAlpha(q)) > tol) {
                ++n;
            }
        }
    }
    return n;
}

/// How many pixels inside ``rect`` (clipped to image bounds) are wanted:
/// ``wanted`` is asked with each one's ``QRgb``.
template <class Wanted>
[[nodiscard]] int count_pixels_in(const QImage& img, QRect rect, Wanted wanted)
{
    rect = rect.intersected(img.rect());
    int n = 0;
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
        for (int x = rect.left(); x <= rect.right(); ++x) {
            if (wanted(img.pixel(x, y))) {
                ++n;
            }
        }
    }
    return n;
}

template <class Wanted>
[[nodiscard]] int count_pixels(const QImage& img, Wanted wanted)
{
    return count_pixels_in(img, img.rect(), wanted);
}

/// Ink count inside ``rect`` (clipped to image bounds): pixels with a channel
/// above ``tol``.
[[nodiscard]] inline int count_ink_in(const QImage& img, QRect rect, int tol = 8)
{
    return count_pixels_in(img, rect, [tol](QRgb px) { return !near_black(px, tol); });
}

[[nodiscard]] inline int count_ink(const QImage& img, int tol = 8)
{
    return count_ink_in(img, img.rect(), tol);
}

/// The smallest rectangle with all the ink in it; null when there is none.
[[nodiscard]] inline QRect ink_box(const QImage& img, int tol = 8)
{
    QRect box;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            if (!near_black(img.pixel(x, y), tol)) {
                box |= QRect(x, y, 1, 1);
            }
        }
    }
    return box;
}

}  // namespace seventhslide::test
