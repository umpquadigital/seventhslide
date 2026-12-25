#include <seventhslide/remote/remote_thumbs.hpp>

#include <algorithm>
#include <array>
#include <iterator>

namespace seventhslide::remote {

namespace {
constexpr std::array<int, 3> k_widths{160, 320, 640};
}

int clamp_width(int width) noexcept
{
    for (const int w : k_widths) {
        if (width <= w) {
            return w;
        }
    }
    return k_widths.back();
}

std::string ThumbCache::key_for(const ThumbRequest& r, const std::string& revision)
{
    std::string key;
    key.reserve(r.kind.size() + r.name.size() + r.sub.size() + r.stack.size() + r.side.size()
                + revision.size() + 32);
    key += r.kind;
    key += '\x1f';
    key += r.name;
    key += '\x1f';
    key += r.sub;
    key += '\x1f';
    key += r.stack;
    key += '\x1f';
    key += r.side;
    key += '\x1f';
    key += std::to_string(r.slide_index);
    key += '\x1f';
    key += std::to_string(r.width);
    key += '\x1f';
    key += revision;
    return key;
}

std::optional<ThumbResult> ThumbCache::get(const std::string& key)
{
    const ThumbResult* hit = cache_.object(key);
    return hit != nullptr ? std::optional(*hit) : std::nullopt;
}

void ThumbCache::put(const std::string& key, const ThumbResult& value)
{
    if (!value.ok) {
        return;
    }
    // A small one takes an entry's share of the room, so there are never more
    // than k_max_entries.
    const qsizetype share = k_max_bytes / k_max_entries;
    cache_.insert(key, new ThumbResult(value), std::max<qsizetype>(std::ssize(value.bytes), share));
}

} // namespace seventhslide::remote
