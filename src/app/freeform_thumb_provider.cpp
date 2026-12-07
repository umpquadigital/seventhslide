#include "freeform_thumb_provider.hpp"

#include "media_thumb_cache.hpp"
#include "requested_size.hpp"

#include <QUrl>

#include <utility>

namespace seventhslide::app {

FreeformThumbProvider::FreeformThumbProvider(RequestFn request, int max_cached)
    : FunctionImageProvider([this](const ImageRequest& r) { return draw(r); },
                            Placeholder{.size = clamp_thumb_request, .colour = k_thumb_well})
    , request_(std::move(request))
    , cache_(max_cached)
{
}

QImage FreeformThumbProvider::draw(const ImageRequest& request)
{
    bool ok = false;
    const qint64 freeform_id = request.path.toLongLong(&ok);
    if (!ok || freeform_id < 0) {
        return {};
    }
    const QSize want = clamp_thumb_request(request.requested);
    const QString key = sized_key(request.id, want);
    if (QImage cached = cache_.get(key); !cached.isNull()) {
        return cached;
    }
    if (!request_) {
        return {};
    }
    QImage img = request_(freeform_id, want,
                          request.query.queryItemValue(QStringLiteral("k"), QUrl::FullyDecoded),
                          request.query.queryItemValue(QStringLiteral("t"), QUrl::FullyDecoded));
    if (!img.isNull()) {
        cache_.put(key, img);
    }
    return img;
}

} // namespace seventhslide::app
