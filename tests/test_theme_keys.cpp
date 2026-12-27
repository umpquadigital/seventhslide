// The hand-maintained theme key tables. The text and background tables do not
// share a key: one claimed by both would let one theme kind overwrite the other
// when both are applied.

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/theme_keys.hpp>

#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace seventhslide::model;

TEST_CASE("text, background and output keys stay disjoint", "[model][theme_keys]")
{
    for (const auto key : k_bg_theme_keys) {
        INFO(key);
        CHECK_FALSE(key_in(key, k_song_theme_keys));
        CHECK_FALSE(key_in(key, k_bible_theme_keys));
        CHECK_FALSE(key_in(key, k_media_theme_keys));
    }

    const nlohmann::json output = OutputConfig{}.to_persist_dict();
    REQUIRE_FALSE(output.empty());
    const std::span<const std::string_view> tables[] = {k_song_theme_keys, k_bible_theme_keys,
                                                        k_media_theme_keys, k_bg_theme_keys};
    for (const auto table : tables) {
        for (const auto key : table) {
            INFO(key);
            CHECK_FALSE(output.contains(key));
        }
    }
}

TEST_CASE("theme priority normalization keeps permutations only", "[model][theme_keys]")
{
    const std::vector<std::string> defaults(std::begin(k_default_theme_priority),
                                            std::end(k_default_theme_priority));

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
