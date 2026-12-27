#pragma once

// ThumbCache - an LRU of encoded thumbnails, so a phone scrolling a media grid
// does not have each made again. The revision asked for is part of the key: a
// new one misses, and old ones age out.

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
