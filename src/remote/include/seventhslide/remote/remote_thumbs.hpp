#pragma once

// ThumbCache - revision-keyed LRU over rendered thumbnails.
//
// The operator UI gets its imagery from QQuickImageProviders, which are QML-only
// URLs. The remote mirrors them over HTTP, and this bounds the cost: rendering a
// SceneFrame is not free, and a phone scrolling a media grid would otherwise ask
// for dozens of renders a second.
//
// Entries are keyed on the revision the client asked for, so a bumped revision
// misses naturally and stale entries age out of the LRU rather than needing
// explicit invalidation.

#include <seventhslide/remote/remote_bridge.hpp>

#include <QCache>
#include <QtTypes>

#include <optional>
#include <string>

namespace seventhslide::remote {

/// The thumbnail width served for a requested ``width``: the nearest of a few
/// fixed widths at or above it. Bounding widths keeps cache keys finite and
/// stops a caller asking for a 4K render of every slide.
[[nodiscard]] int clamp_width(int width) noexcept;

class ThumbCache {
public:
    /// Roughly 24 MB of encoded thumbnails, and at most 512 of them: each
    /// takes a 512th of the room or its size, whichever is more.
    static constexpr qsizetype k_max_bytes = 24 * 1024 * 1024;
    static constexpr qsizetype k_max_entries = 512;

    [[nodiscard]] static std::string key_for(const ThumbRequest& r, const std::string& revision);

    [[nodiscard]] std::optional<ThumbResult> get(const std::string& key);
    void put(const std::string& key, const ThumbResult& value);
    void clear() { cache_.clear(); }

private:
    QCache<std::string, ThumbResult> cache_{k_max_bytes};
};

} // namespace seventhslide::remote
