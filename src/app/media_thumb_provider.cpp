#include "media_thumb_provider.hpp"

#include "media_thumb_cache.hpp"
#include "requested_size.hpp"

#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/util/leaf_filename.hpp>

#include <QImageReader>
#include <QUrl>

#include <algorithm>
#include <filesystem>

namespace seventhslide::app {
namespace {

QSize fit_inside(const QSize& orig, const QSize& box)
{
    if (orig.width() <= 0 || orig.height() <= 0) {
        return box;
    }
    if (orig.width() <= box.width() && orig.height() <= box.height()) {
        return orig;
    }
    const qreal sx = qreal(box.width()) / orig.width();
    const qreal sy = qreal(box.height()) / orig.height();
    const qreal s = qMin(sx, sy);
    return QSize(qMax(1, int(orig.width() * s)), qMax(1, int(orig.height() * s)));
}

} // namespace

MediaThumbProvider::MediaThumbProvider(ResolveFn resolve,
                                       MediaDirFn media_dir,
                                       int max_cached)
    : FunctionImageProvider([this](const ImageRequest& r) { return draw(r); })
    , resolve_(std::move(resolve))
    , media_dir_(std::move(media_dir))
    , cache_(max_cached)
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
    QSize orig = reader.size();
    if (!orig.isValid()) {
        // Some formats omit size until read - fall back to a bounded decode.
        reader.setScaledSize(box);
        return reader.read();
    }
    reader.setScaledSize(fit_inside(orig, box));
    return reader.read();
}

QImage MediaThumbProvider::draw(const ImageRequest& request)
{
    // id: "images/<filename>" or "images/<url-encoded>"; the folder is as
    // written, the name decoded.
    const auto q = request.id.indexOf(QLatin1Char('?'));
    const QString path = q >= 0 ? request.id.left(q) : request.id;
    const auto slash = path.indexOf(QLatin1Char('/'));
    if (slash <= 0 || slash >= path.size() - 1) {
        return {};
    }
    const QString subdir = path.left(slash);
    // A library file by its leaf; a Freeform's own file by its whole URL,
    // which says whose it is.
    const auto ref = QUrl::fromPercentEncoding(path.mid(slash + 1).toUtf8()).toStdString();
    const auto own = freeform::own_media_of(ref);
    const QString filename = QString::fromStdString(own ? ref : util::leaf_filename(ref));
    if (filename.isEmpty()) {
        return {};
    }
    // The thumbnails on the disk go by the file's own name.
    const std::string fn = own ? own->name : filename.toStdString();

    const QLatin1String images_subdir(model::k_images_subdir.data(),
                                      static_cast<qsizetype>(model::k_images_subdir.size()));
    const bool is_image = subdir.compare(images_subdir, Qt::CaseInsensitive) == 0;
    const QSize box = is_image ? clamp_image_thumb_request(request.requested)
                               : clamp_thumb_request(request.requested);
    // A large one is read from its disk thumb each time: the cache counts
    // pictures, and as many of these would fill the memory.
    const bool keep = std::max(box.width(), box.height()) <= k_media_thumb_tier_lg;
    // The query is a cache-busting token (library revision), so it belongs in the
    // key - stripping it here would serve another library's thumb.
    const QString token = q >= 0 ? request.id.mid(q) : QString();
    const QString cache_key = sized_key(subdir + QLatin1Char('/') + filename + token, box);
    if (QImage hit = cache_.get(cache_key); !hit.isNull()) {
        return hit;
    }

    if (!resolve_) {
        return {};
    }
    const auto source = resolve_(subdir, filename);
    if (source.empty()) {
        return {};
    }

    const QLatin1String videos_subdir(model::k_videos_subdir.data(),
                                      static_cast<qsizetype>(model::k_videos_subdir.size()));
    if (subdir.compare(videos_subdir, Qt::CaseInsensitive) == 0) {
        // A video is only ever shown from its disk thumb, which the warming
        // pool made before the row was given this URL (MediaController). This
        // remakes it only if the video has changed since.
        const auto media_dir = media_dir_ ? media_dir_() : std::filesystem::path();
        if (media_dir.empty() || !ensure_video_thumbs(media_dir, source, fn)) {
            return {};
        }
        const int tier = media_thumb_tier_for_request(box.width(), box.height());
        QImage img = load_scaled(video_thumb_path(media_dir, fn, tier), box);
        if (img.isNull()) {
            return {};
        }
        cache_.put(cache_key, img);
        return img;
    }

    // Prefer persistent disk thumbs (import-time / prior lazy write).
    if (is_image && media_dir_) {
        const auto media_dir = media_dir_();
        if (!media_dir.empty()) {
            const int tier = image_thumb_tier_for_request(box.width(), box.height());
            if (ensure_media_thumb(media_dir, source, fn, tier)) {
                const auto thumb = media_thumb_path(media_dir, fn, tier);
                QImage img = load_scaled(thumb, box);
                if (!img.isNull()) {
                    if (keep) {
                        cache_.put(cache_key, img);
                    }
                    return img;
                }
            }
        }
    }

    // Fallback: bounded decode of the original (still capped, as ``box`` is).
    QImage img = load_scaled(source, box);
    if (img.isNull()) {
        return {};
    }
    if (keep) {
        cache_.put(cache_key, img);
    }
    return img;
}

} // namespace seventhslide::app
