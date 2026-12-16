#pragma once

// Scaled Freeform library thumbs for ``image://freeformthumb/<freeformId>?k=&t=``
// (the item's stamp key and the theme identity, see
// FreeformLibraryController; what else the URL carries only makes it asked for
// again). Disk JPEGs under ``media/thumbs/freeform/`` keep cold browse cheap.

#include "function_image_provider.hpp"
#include "image_lru_cache.hpp"

#include <QImage>
#include <QString>

#include <functional>

namespace seventhslide::app {

class FreeformThumbProvider final : public FunctionImageProvider {
public:
    /// ``key`` and ``themes`` are the URL's ``k`` and ``t``, decoded.
    using RequestFn = std::function<QImage(qint64 freeform_id, const QSize& requested,
                                           const QString& key, const QString& themes)>;

    explicit FreeformThumbProvider(RequestFn request, int max_cached = 160);

private:
    /// The item's tile at the size asked for (clamped), from the cache or
    /// ``request``; null for an id that names none.
    [[nodiscard]] QImage draw(const ImageRequest& request);

    RequestFn request_;
    ImageLruCache cache_;
};

} // namespace seventhslide::app
