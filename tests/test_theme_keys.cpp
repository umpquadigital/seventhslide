// Structural invariants of the hand-maintained theme key tables. Two properties
// are load-bearing and silent when broken:
//
//   * ``key_in`` binary-searches, so an out-of-order array makes an existing key
//     stop resolving - themes lose a field with no error anywhere.
//   * The text and background tables do not share a key. A key claimed by both
//     would let one theme kind overwrite the other when both are applied.

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/theme_keys.hpp>

#include <algorithm>
#include <functional>
#include <iterator>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace seventhslide::model;

namespace {

std::set<std::string_view> as_set(std::span<const std::string_view> keys)
{
    return {keys.begin(), keys.end()};
}

/// The names two key sets share.
std::vector<std::string_view> overlap(const std::set<std::string_view>& a,
                                      const std::set<std::string_view>& b)
{
    std::vector<std::string_view> out;
    std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
    return out;
}

struct Table {
    const char* name;
    std::span<const std::string_view> keys;
};

/// Every table reached through ``key_in``. Sortedness is a correctness
/// requirement for these and these only - the priority / category tables below
/// are ordered by meaning instead.
constexpr Table k_binary_searched[] = {
    {"k_song_theme_keys", k_song_theme_keys},
    {"k_bible_theme_keys", k_bible_theme_keys},
    {"k_media_theme_keys", k_media_theme_keys},
    {"k_bg_theme_keys", k_bg_theme_keys},
};

/// Every key some kind of text theme stores. The kinds share ``elements``
/// and ``transitions``, each holding only its own contexts' in them.
std::set<std::string_view> text_theme_keys()
{
    auto keys = as_set(k_song_theme_keys);
    keys.merge(as_set(k_bible_theme_keys));
    keys.merge(as_set(k_media_theme_keys));
    return keys;
}

/// Every key an output stores of its own (its settings and theme libraries).
std::set<std::string_view> output_keys()
{
    static const std::vector<std::string> keys = [] {
        const nlohmann::json stored = OutputConfig{}.to_persist_dict();
        std::vector<std::string> out;
        for (const auto& item : stored.items()) {
            out.push_back(item.key());
        }
        return out;
    }();
    return {keys.begin(), keys.end()};
}

} // namespace

TEST_CASE("theme key tables reached by key_in are sorted", "[model][theme_keys]")
{
    for (const Table& t : k_binary_searched) {
        INFO("table " << t.name);
        REQUIRE_FALSE(t.keys.empty());

        // Strictly: a key held twice fails too.
        const auto wrong = std::ranges::adjacent_find(t.keys, std::greater_equal<>{});
        INFO("out of order or twice: " << (wrong == t.keys.end() ? std::string_view{} : *wrong));
        REQUIRE(wrong == t.keys.end());
    }
}

TEST_CASE("text, background and output keys stay disjoint", "[model][theme_keys]")
{
    const std::set<std::string_view> text = text_theme_keys();
    const std::set<std::string_view> bg = as_set(k_bg_theme_keys);
    const std::set<std::string_view> output = output_keys();
    REQUIRE_FALSE(output.empty());
    const std::vector<std::string_view> none;
    CHECK(overlap(text, bg) == none);
    CHECK(overlap(text, output) == none);
    CHECK(overlap(bg, output) == none);
}

TEST_CASE("key_in answers for real members and non-members", "[model][theme_keys]")
{
    // Guards the binary search itself: first, last, and middle elements of a
    // table must all resolve, and a near-miss must not.
    for (const Table& t : k_binary_searched) {
        INFO("table " << t.name);
        REQUIRE(key_in(t.keys.front(), t.keys));
        REQUIRE(key_in(t.keys.back(), t.keys));
        REQUIRE(key_in(t.keys[t.keys.size() / 2], t.keys));
        REQUIRE_FALSE(key_in("", t.keys));
        REQUIRE_FALSE(key_in("zzz_not_a_key", t.keys));
    }

    REQUIRE_FALSE(key_in("font_family", k_bg_theme_keys));
    REQUIRE_FALSE(key_in("name", k_song_theme_keys));
    REQUIRE_FALSE(key_in("is_blank", k_song_theme_keys));
}

TEST_CASE("theme priority normalization keeps permutations only", "[model][theme_keys]")
{
    const std::vector<std::string> defaults(std::begin(k_default_theme_priority),
                                            std::end(k_default_theme_priority));
    REQUIRE(as_set(k_default_theme_priority).size() == std::size(k_default_theme_priority));

    // The default is itself a valid permutation, so it survives normalization.
    REQUIRE(normalize_theme_priority(defaults) == defaults);

    // A permutation is kept in the operator's order, not re-sorted.
    std::vector<std::string> reversed(defaults.rbegin(), defaults.rend());
    REQUIRE(normalize_theme_priority(reversed) == reversed);

    // Surrounding whitespace is not part of a tier name.
    std::vector<std::string> padded;
    for (const auto& tier : reversed) {
        padded.push_back(" " + tier + "\t");
    }
    REQUIRE(normalize_theme_priority(padded) == reversed);

    // Anything that is not a permutation resets to the default.
    REQUIRE(normalize_theme_priority({}) == defaults);
    REQUIRE(normalize_theme_priority({"global"}) == defaults);
    REQUIRE(normalize_theme_priority({"global", "global", "global"}) == defaults);
    REQUIRE(normalize_theme_priority({"global", "content", "nonsense"}) == defaults);
}
