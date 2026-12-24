#include "media_thumb_provider.hpp"

#include "media_thumb_cache.hpp"
#include "requested_size.hpp"

#include <seventhslide/model/static_media.hpp>

#include <QImageReader>

#include <algorithm>

namespace seventhslide::app {

MediaThumbProvider::MediaThumbProvider(const OpenLibrary& library)
    : FunctionImageProvider([this](const ImageRequest& r) { return draw(r); })
    , library_(library)
{
}

QImage MediaThumbProvider::load_scaled(const std::filesystem::path& path, const QSize& box) const
{
    if (path.empty()) {
        return {};
    }
    QImageReader reader(QString::fromStdString(path.string()));
    reader.setAutoTransform(true);
    if (!reader.canRead()) {
        return {};
    }
    const QSize orig = reader.size();
    if (!orig.isValid()) {
        // Some formats omit size until read - fall back to a bounded decode.
        reader.setScaledSize(box);
        return reader.read();
    }
    reader.setScaledSize(
        orig.scaled(box.boundedTo(orig), Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    return reader.read();
}

QImage MediaThumbProvider::draw(const ImageRequest& request)
{
    const auto slash = request.path.indexOf(QLatin1Char('/'));
    if (slash < 0) {
        return {};
    }
    // The web remote's address may write the folder any way.
    const auto subdir = request.path.left(slash).trimmed().toLower().toStdString();
    const auto name = request.path.mid(slash + 1).toStdString();
    const bool is_image = subdir == model::k_images_subdir;
    const QSize box = is_image ? clamp_image_thumb_request(request.requested)
                               : clamp_thumb_request(request.requested);
    // By the whole id: the query the console puts in it changes with the
    // library, and another library's file of that name is another picture.
    const QString cache_key = sized_key(request.id, box);
    if (QImage hit = cache_.get(cache_key); !hit.isNull()) {
        return hit;
    }

    const auto source = library_.resolve_media_path(subdir, name);
    if (source.empty()) {
        return {};
    }
    const auto media_dir = library_.media_root_any_thread();
    // The thumbnails on the disk go by the file's own name.
    const auto filename = source.filename().string();
    QImage img;
    if (subdir == model::k_videos_subdir) {
        // A video is only ever shown from its disk thumb, which the warming
        // pool made before the row was given this URL (MediaController). This
        // remakes it only if the video has changed since.
        if (ensure_video_thumbs(media_dir, source, filename)) {
            const int tier = media_thumb_tier_for_request(box.width(), box.height());
            img = load_scaled(video_thumb_path(media_dir, filename, tier), box);
        }
    } else {
        if (is_image) {
            const int tier = image_thumb_tier_for_request(box.width(), box.height());
            if (ensure_media_thumb(media_dir, source, filename, tier)) {
                img = load_scaled(media_thumb_path(media_dir, filename, tier), box);
            }
        }
        if (img.isNull()) {
            // No disk thumb: the original, still no larger than ``box``.
            img = load_scaled(source, box);
        }
    }
    // A large one is read from its disk thumb each time: the cache counts
    // pictures, and as many of these would fill the memory.
    if (std::max(box.width(), box.height()) <= k_media_thumb_tier_lg) {
        cache_.put(cache_key, img);
    }
    return img;
}

} // namespace seventhslide::app
