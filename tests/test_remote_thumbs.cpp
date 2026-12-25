#include <catch2/catch_test_macros.hpp>

#include <seventhslide/remote/remote_thumbs.hpp>

#include <string>

using seventhslide::remote::clamp_width;
using seventhslide::remote::ThumbCache;
using seventhslide::remote::ThumbRequest;
using seventhslide::remote::ThumbResult;

namespace {

ThumbResult make(std::size_t bytes)
{
    return {.ok = true, .mime = "image/png", .bytes = std::string(bytes, 'x')};
}

} // namespace

TEST_CASE("Thumbnails: only allowlisted widths are served", "[remote]")
{
    // A caller asking for something else is rounded, never honoured verbatim -
    // this is what stops one request costing a 4K render.
    REQUIRE(clamp_width(1) == 160);
    REQUIRE(clamp_width(200) == 320);
    REQUIRE(clamp_width(640) == 640);
    REQUIRE(clamp_width(3840) == 640);
}

TEST_CASE("Thumbnails: the revision is the cache key", "[remote]")
{
    const ThumbRequest r{.kind = "output", .name = "Main", .slide_index = 2};

    ThumbCache cache;
    cache.put(ThumbCache::key_for(r, "7"), make(64));

    REQUIRE(cache.get(ThumbCache::key_for(r, "7")).has_value());
    // A bumped revision misses naturally; no explicit invalidation needed.
    REQUIRE_FALSE(cache.get(ThumbCache::key_for(r, "8")).has_value());

    ThumbRequest other = r;
    other.slide_index = 3;
    REQUIRE_FALSE(cache.get(ThumbCache::key_for(other, "7")).has_value());

    // The same slide of another stack's deck is another picture.
    ThumbRequest lobby = r;
    lobby.stack = "lobby";
    REQUIRE_FALSE(cache.get(ThumbCache::key_for(lobby, "7")).has_value());
}

TEST_CASE("Thumbnails: the cache evicts by bytes and keeps recent entries", "[remote]")
{
    ThumbCache cache;
    const std::size_t chunk = ThumbCache::k_max_bytes / 4;

    ThumbRequest r{.kind = "output", .name = "Main"};

    for (int i = 0; i < 4; ++i) {
        r.slide_index = i;
        cache.put(ThumbCache::key_for(r, "1"), make(chunk));
    }

    // Touch the oldest so it is no longer the eviction victim.
    r.slide_index = 0;
    REQUIRE(cache.get(ThumbCache::key_for(r, "1")).has_value());

    r.slide_index = 99;
    cache.put(ThumbCache::key_for(r, "1"), make(chunk));

    // One too many by its bytes: the least recently used went, and no other.
    for (const int slide : {0, 1, 2, 3, 99}) {
        INFO("slide " << slide);
        r.slide_index = slide;
        CHECK(cache.get(ThumbCache::key_for(r, "1")).has_value() == (slide != 1));
    }

    // One larger than all the room is not kept, and nothing goes for it.
    r.slide_index = 100;
    cache.put(ThumbCache::key_for(r, "1"), make(4 * chunk + 1));
    CHECK_FALSE(cache.get(ThumbCache::key_for(r, "1")).has_value());
    r.slide_index = 0;
    CHECK(cache.get(ThumbCache::key_for(r, "1")).has_value());
}

TEST_CASE("Thumbnails: the cache holds only so many, however small", "[remote]")
{
    ThumbCache cache;
    ThumbRequest r{.kind = "output", .name = "Main"};
    for (int i = 0; i <= ThumbCache::k_max_entries; ++i) {
        r.slide_index = i;
        cache.put(ThumbCache::key_for(r, "1"), make(64));
    }
    // The first went for the last, and no other.
    for (const int slide : {0, 1, static_cast<int>(ThumbCache::k_max_entries)}) {
        INFO("slide " << slide);
        r.slide_index = slide;
        CHECK(cache.get(ThumbCache::key_for(r, "1")).has_value() == (slide != 0));
    }
}

TEST_CASE("Thumbnails: failed renders are never cached", "[remote]")
{
    ThumbCache cache;
    const ThumbRequest r{.kind = "output", .name = "Missing"};

    cache.put(ThumbCache::key_for(r, "1"), ThumbResult{});
    REQUIRE_FALSE(cache.get(ThumbCache::key_for(r, "1")).has_value());
}
