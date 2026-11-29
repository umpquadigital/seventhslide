#include <catch2/catch_test_macros.hpp>

#include <seventhslide/model/songbook.hpp>

#include <vector>

using seventhslide::model::songbook_label;
using seventhslide::model::SongbookEntry;
using seventhslide::model::songbooks_from_json;
using seventhslide::model::songbooks_to_json;

TEST_CASE("Songbooks round-trip through their one stored shape", "[model][songbook]")
{
    const std::vector<SongbookEntry> books{{"Seventh-day Adventist Hymnal", "108", "New Britain"},
                                           {"Psalter", "12a", {}},
                                           {{}, "7", {}}};
    const auto j = songbooks_to_json(books);
    REQUIRE(j[0] == nlohmann::json({{"name", "Seventh-day Adventist Hymnal"},
                                    {"entry", "108"},
                                    {"tune", "New Britain"}}));
    // Every field, every time: one shape to read.
    REQUIRE(j[1] == nlohmann::json({{"name", "Psalter"}, {"entry", "12a"}, {"tune", ""}}));
    REQUIRE(songbooks_from_json(j) == books);
}

TEST_CASE("Reading songbooks trims, and skips what holds nothing", "[model][songbook]")
{
    const auto read = songbooks_from_json(nlohmann::json::array({
        {{"name", "  Hymnal "}, {"entry", " 45 "}, {"tune", 3}},
        {{"name", "  "}, {"entry", ""}},
        "Hymnal 12",
        {{"tune", "Slane"}},
    }));
    REQUIRE(read == std::vector<SongbookEntry>{{"Hymnal", "45", {}}, {{}, {}, "Slane"}});
    REQUIRE(songbooks_from_json(nlohmann::json::object()).empty());
    REQUIRE(songbooks_from_json(nullptr).empty());
    // An empty entry is not written either.
    REQUIRE(songbooks_to_json({SongbookEntry{}}) == nlohmann::json::array());
}

TEST_CASE("A songbook reads as its name and number", "[model][songbook]")
{
    REQUIRE(songbook_label({"Hymnal", "45", "Slane"}) == "Hymnal #45");
    REQUIRE(songbook_label({"Hymnal", {}, {}}) == "Hymnal");
    REQUIRE(songbook_label({{}, "45", {}}) == "#45");
    REQUIRE(songbook_label({{}, {}, "Slane"}).empty());
}
