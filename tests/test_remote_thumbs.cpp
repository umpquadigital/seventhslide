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

std::string slide_key(int slide)
{
    return ThumbCache::key_for({.kind = "output", .name = "Main", .slide_index = slide}, "1");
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

TEST_CASE("Thumbnails: the revision and all that is asked for are the cache key", "[remote]")
{
    const ThumbRequest r{.kind = "output", .name = "Main", .slide_index = 2};

    ThumbCache cache;
    cache.put(ThumbCache::key_for(r, "7"), make(64));

    REQUIRE(cache.get(ThumbCache::key_for(r, "7")).has_value());
    // A bumped revision misses naturally; no explicit invalidation needed.
    REQUIRE_FALSE(cache.get(ThumbCache::key_for(r, "8")).has_value());

    // Any other field, another picture.
    for (const ThumbRequest& other :
         {ThumbRequest{.kind = "freeform", .name = "Main", .slide_index = 2},
          ThumbRequest{.kind = "output", .name = "Stage", .slide_index = 2},
          ThumbRequest{.kind = "output", .name = "Main", .sub = "images", .slide_index = 2},
          ThumbRequest{.kind = "output", .name = "Main", .stack = "lobby", .slide_index = 2},
          ThumbRequest{.kind = "output", .name = "Main", .side = "preview", .slide_index = 2},
          ThumbRequest{.kind = "output", .name = "Main", .slide_index = 3},
          ThumbRequest{.kind = "output", .name = "Main", .slide_index = 2, .width = 640}}) {
        const std::string key = ThumbCache::key_for(other, "7");
        INFO(key);
        CHECK_FALSE(cache.get(key).has_value());
    }
}

TEST_CASE("Thumbnails: the cache evicts by bytes and keeps recent entries", "[remote]")
{
    ThumbCache cache;
    const std::size_t chunk = ThumbCache::k_max_bytes / 4;

    for (int i = 0; i < 4; ++i) {
        cache.put(slide_key(i), make(chunk));
    }

    // Touch the oldest so it is no longer the eviction victim.
    REQUIRE(cache.get(slide_key(0)).has_value());

    cache.put(slide_key(99), make(chunk));

    // One too many by its bytes: the least recently used went, and no other.
    for (const int slide : {0, 1, 2, 3, 99}) {
        INFO("slide " << slide);
        CHECK(cache.get(slide_key(slide)).has_value() == (slide != 1));
    }

    // One larger than all the room is not kept, and nothing goes for it.
    cache.put(slide_key(100), make(4 * chunk + 1));
    CHECK_FALSE(cache.get(slide_key(100)).has_value());
    CHECK(cache.get(slide_key(0)).has_value());
}

TEST_CASE("Thumbnails: the cache holds only so many, however small", "[remote]")
{
    ThumbCache cache;
    for (int i = 0; i <= ThumbCache::k_max_entries; ++i) {
        cache.put(slide_key(i), make(64));
    }
    // The first went for the last, and no other.
    for (const int slide : {0, 1, static_cast<int>(ThumbCache::k_max_entries)}) {
        INFO("slide " << slide);
        CHECK(cache.get(slide_key(slide)).has_value() == (slide != 0));
    }
}

TEST_CASE("Thumbnails: failed renders are never cached", "[remote]")
{
    ThumbCache cache;
    const ThumbRequest r{.kind = "output", .name = "Missing"};

    cache.put(ThumbCache::key_for(r, "1"), ThumbResult{});
    REQUIRE_FALSE(cache.get(ThumbCache::key_for(r, "1")).has_value());
}
