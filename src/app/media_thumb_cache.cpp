#include "media_thumb_cache.hpp"

#include "video_frame.hpp"

#include <seventhslide/canvas/box.hpp>
#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/util/strings.hpp>

#include <nlohmann/json.hpp>

#include <QBuffer>
#include <QByteArray>
#include <QImageReader>
#include <QImageWriter>
#include <QString>

#include <algorithm>
#include <array>
#include <span>
#include <system_error>

namespace seventhslide::app {
namespace {

constexpr int k_thumb_jpeg_quality = 82;

[[nodiscard]] std::string thumb_stem(std::string_view image_filename)
{
    const auto leaf = std::filesystem::path(image_filename).filename();
    return leaf.stem().string();
}

[[nodiscard]] bool thumb_fresh(const std::filesystem::path& thumb,
                               const std::filesystem::path& source)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(thumb, ec) || ec) {
        return false;
    }
    if (!std::filesystem::is_regular_file(source, ec) || ec) {
        return false;
    }
    const auto thumb_t = std::filesystem::last_write_time(thumb, ec);
    if (ec) {
        return false;
    }
    const auto src_t = std::filesystem::last_write_time(source, ec);
    if (ec) {
        return false;
    }
    return thumb_t >= src_t;
}

[[nodiscard]] QSize fit_longest_edge(const QSize& orig, int max_edge)
{
    if (orig.width() <= 0 || orig.height() <= 0 || max_edge <= 0) {
        return QSize(max_edge, max_edge);
    }
    const int longest = std::max(orig.width(), orig.height());
    if (longest <= max_edge) {
        return orig;
    }
    const qreal s = qreal(max_edge) / qreal(longest);
    return QSize(std::max(1, int(orig.width() * s)), std::max(1, int(orig.height() * s)));
}

/// Decode with the longest edge capped at ``max_edge``, letting the reader scale
/// during decode when the format reports its size up front.
[[nodiscard]] QImage decode_fitted(QImageReader& reader, int max_edge)
{
    const QSize orig = reader.size();
    if (orig.isValid()) {
        reader.setScaledSize(fit_longest_edge(orig, max_edge));
        return reader.read();
    }
    QImage full = reader.read();
    if (full.isNull()) {
        return full;
    }
    const QSize target = fit_longest_edge(full.size(), max_edge);
    if (full.size() == target) {
        return full;
    }
    return full.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

} // namespace

int media_thumb_tier_for_request(int requested_w, int requested_h)
{
    const int edge = std::max(1, std::max(requested_w, requested_h));
    if (edge <= k_media_thumb_tier_sm) {
        return k_media_thumb_tier_sm;
    }
    if (edge <= k_media_thumb_tier_md) {
        return k_media_thumb_tier_md;
    }
    return k_media_thumb_tier_lg;
}

int image_thumb_tier_for_request(int requested_w, int requested_h)
{
    const int edge = std::max(requested_w, requested_h);
    if (edge <= k_media_thumb_tier_lg) {
        return media_thumb_tier_for_request(requested_w, requested_h);
    }
    for (const int tier : k_image_large_tiers) {
        if (edge <= tier) {
            return tier;
        }
    }
    return k_image_large_tiers.back();
}

namespace {

/// ``requested`` with its missing sides filled in, no longer than ``max_edge``.
QSize clamp_request_to(const QSize& requested, int max_edge)
{
    int w = requested.width();
    int h = requested.height();
    if (w <= 0 && h <= 0) {
        return QSize(160, 90);
    }
    if (w <= 0) {
        w = h * 16 / 9;
    }
    if (h <= 0) {
        h = w * 9 / 16;
    }
    if (w > max_edge || h > max_edge) {
        const qreal s = qMin(qreal(max_edge) / w, qreal(max_edge) / h);
        w = qMax(1, int(w * s));
        h = qMax(1, int(h * s));
    }
    return QSize(w, h);
}

}  // namespace

QSize clamp_thumb_request(const QSize& requested)
{
    return clamp_request_to(requested, k_media_thumb_tier_lg);
}

QSize clamp_image_thumb_request(const QSize& requested)
{
    return clamp_request_to(requested, k_image_large_tiers.back());
}

bool write_thumb_jpeg(const QImage& image,
                      int max_edge,
                      const std::filesystem::path& dest)
{
    std::error_code ec;
    std::filesystem::create_directories(dest.parent_path(), ec);
    if (ec) {
        return false;
    }
    const bool shrink = std::max(image.width(), image.height()) > max_edge;
    const QImage out = shrink ? image.scaled(fit_longest_edge(image.size(), max_edge),
                                             Qt::IgnoreAspectRatio,
                                             Qt::SmoothTransformation)
                              : image;
    // Encoded in memory and renamed into place: the warming pool, the image
    // providers and the remote can all write the same thumb, and a reader
    // must never load a half-written one (its mtime would make it look fresh).
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "jpeg");
    writer.setQuality(k_thumb_jpeg_quality);
    return writer.write(out)
           && util::write_cache_file(dest, std::string_view(bytes.constData(),
                                                            static_cast<std::size_t>(bytes.size())));
}

std::filesystem::path media_thumb_path(const std::filesystem::path& media_dir,
                                       std::string_view image_filename,
                                       int max_edge)
{
    if (media_dir.empty()) {
        return {};
    }
    const auto stem = thumb_stem(image_filename);
    if (stem.empty() || stem == "." || stem == "..") {
        return {};
    }
    return media_thumbs_dir(media_dir) / std::to_string(max_edge) / (stem + ".jpg");
}

namespace {

/// Write each tier of ``tiers`` (smallest first) whose file, at
/// ``path_of(tier)``, is missing or older than ``source``. All come from one
/// picture, ``picture_of(edge)`` at the largest tier. True when every tier is
/// current afterward.
template <typename PathOf, typename PictureOf>
bool ensure_tiers(const std::filesystem::path& source, std::span<const int> tiers,
                  PathOf path_of, PictureOf picture_of)
{
    const auto fresh = [&](int tier) { return thumb_fresh(path_of(tier), source); };
    if (std::ranges::all_of(tiers, fresh)) {
        return true;
    }
    std::error_code ec;
    if (path_of(tiers.back()).empty() || !std::filesystem::is_regular_file(source, ec)) {
        return false;
    }
    const QImage master = picture_of(tiers.back());
    if (master.isNull()) {
        return false;
    }
    bool ok = true;
    for (const int tier : tiers) {
        if (!fresh(tier) && !write_thumb_jpeg(master, tier, path_of(tier))) {
            ok = false;
        }
    }
    return ok;
}

bool ensure_image_tiers(const std::filesystem::path& media_dir,
                        const std::filesystem::path& source,
                        std::string_view filename,
                        std::span<const int> tiers)
{
    return ensure_tiers(
        source, tiers, [&](int tier) { return media_thumb_path(media_dir, filename, tier); },
        [&](int edge) {
            QImageReader reader(QString::fromStdString(source.string()));
            reader.setAutoTransform(true);
            return reader.canRead() ? decode_fitted(reader, edge) : QImage();
        });
}

}  // namespace

bool ensure_media_thumb(const std::filesystem::path& media_dir,
                        const std::filesystem::path& source_path,
                        std::string_view image_filename,
                        int max_edge)
{
    return max_edge > 0
           && ensure_image_tiers(media_dir, source_path, image_filename, std::array{max_edge});
}

bool ensure_media_thumbs_all_tiers(const std::filesystem::path& media_dir,
                                   const std::filesystem::path& source_path,
                                   std::string_view image_filename)
{
    return ensure_image_tiers(media_dir, source_path, image_filename, k_media_thumb_tiers);
}

void remove_media_thumbs(const std::filesystem::path& media_dir,
                         std::string_view image_filename)
{
    if (media_dir.empty()) {
        return;
    }
    const auto remove_tier = [&](int tier) {
        const auto path = media_thumb_path(media_dir, image_filename, tier);
        if (path.empty()) {
            return;
        }
        std::error_code ec;
        std::filesystem::remove(path, ec);
    };
    for (const int tier : k_media_thumb_tiers) {
        remove_tier(tier);
    }
    for (const int tier : k_image_large_tiers) {
        remove_tier(tier);
    }
}

std::filesystem::path video_thumb_path(const std::filesystem::path& media_dir,
                                       std::string_view video_filename,
                                       int max_edge)
{
    if (media_dir.empty()) {
        return {};
    }
    const auto leaf = std::filesystem::path(video_filename).filename().string();
    if (leaf.empty() || leaf == "." || leaf == "..") {
        return {};
    }
    return media_thumbs_dir(media_dir) / std::string(model::k_videos_subdir)
           / std::to_string(max_edge) / (leaf + ".jpg");
}

bool video_thumbs_made(const std::filesystem::path& media_dir, std::string_view video_filename)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(
        video_thumb_path(media_dir, video_filename, k_media_thumb_tier_sm), ec);
}

bool ensure_video_thumbs(const std::filesystem::path& media_dir,
                         const std::filesystem::path& source_path,
                         std::string_view video_filename)
{
    return ensure_tiers(
        source_path, k_media_thumb_tiers,
        [&](int tier) { return video_thumb_path(media_dir, video_filename, tier); },
        [&](int edge) { return grab_video_frame(source_path, edge); });
}

void remove_video_thumbs(const std::filesystem::path& media_dir,
                         std::string_view video_filename)
{
    for (const int tier : k_media_thumb_tiers) {
        const auto path = video_thumb_path(media_dir, video_filename, tier);
        if (path.empty()) {
            continue;
        }
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
}

void remove_thumbs(const std::filesystem::path& media_dir, db::MediaKind kind,
                   std::string_view filename)
{
    if (kind == db::MediaKind::Image) {
        remove_media_thumbs(media_dir, filename);
    } else if (kind == db::MediaKind::Video) {
        remove_video_thumbs(media_dir, filename);
    }
}

std::set<std::string> thumb_font_families(std::initializer_list<const nlohmann::json*> documents)
{
    std::set<std::string> out{util::to_lower(canvas::k_default_font_family)};
    for (const auto* document : documents) {
        for (const auto& family : db::font_families_named_in(*document)) {
            out.insert(util::to_lower(family));
        }
    }
    return out;
}

} // namespace seventhslide::app
