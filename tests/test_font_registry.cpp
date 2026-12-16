// Which file a family names: the library's, then the stand-in, and nothing the
// system has.

#include "test_temp_dir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/fonts/font_registry.hpp>

#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using seventhslide::fonts::classify_subfamily;
using seventhslide::fonts::FontIndex;
using seventhslide::fonts::FontRegistry;
using seventhslide::fonts::FontSource;
using seventhslide::fonts::index_match;

namespace {

FontIndex index_of(const std::string& family, const std::string& where)
{
    FontIndex index;
    index[family] = {{.subfamily = "Regular", .path = where + "-regular.ttf"},
                     {.subfamily = "Bold", .path = where + "-bold.ttf"},
                     {.subfamily = "Italic", .path = where + "-italic.ttf"},
                     {.subfamily = "Bold Italic", .path = where + "-bolditalic.ttf"}};
    return index;
}

struct Told {
    std::vector<std::string> asked;

    void listen(FontRegistry& fonts)
    {
        fonts.set_listener([this](const std::string& family, std::uint64_t) { asked.push_back(family); });
    }
};

}  // namespace

TEST_CASE("A face's subfamily says bold and italic, and a slot takes the nearest", "[fonts]")
{
    CHECK(classify_subfamily("Regular") == std::pair{false, false});
    CHECK(classify_subfamily("Bold Italic") == std::pair{true, true});
    CHECK(classify_subfamily("BoldItalic") == std::pair{true, true});
    CHECK(classify_subfamily("Oblique") == std::pair{false, true});

    const auto index = index_of("lato", "lato");
    CHECK(index_match(index, "LATO", true, false)->path == "lato-bold.ttf");
    CHECK(index_match(index, "Lato", true, true)->path == "lato-bolditalic.ttf");
    CHECK(index_match(index, "Other", false, false) == nullptr);
    FontIndex plain;
    plain["plain"] = {{.subfamily = "Regular", .path = "plain.ttf"}};
    CHECK(index_match(plain, "plain", true, true)->path == "plain.ttf");
}

TEST_CASE("A family shipped but not in the library is missing from it", "[fonts]")
{
    FontRegistry fonts;
    Told told;
    told.listen(fonts);
    fonts.set_shipped_fonts([] {
        auto shipped = index_of("lato", "lato");
        shipped.merge(index_of("liberation sans", "stand-in"));
        return shipped;
    }());
    fonts.set_stand_in_family("Liberation Sans");

    const auto shown = fonts.find("Lato", false, false);
    REQUIRE(shown.has_value());
    CHECK(shown->path == "stand-in-regular.ttf");
    CHECK(shown->source == FontSource::StandIn);
    CHECK(told.asked == std::vector<std::string>{"Lato"});

    told.asked.clear();
    fonts.set_library_fonts(index_of("lato", "library"));
    const auto own = fonts.find("Lato", true, false);
    REQUIRE(own.has_value());
    CHECK(own->path == "library-bold.ttf");
    CHECK(own->source == FontSource::Library);
    CHECK(told.asked.empty());
}

TEST_CASE("A family nobody has is shown in the stand-in, and said so", "[fonts]")
{
    FontRegistry fonts;
    Told told;
    told.listen(fonts);
    CHECK_FALSE(fonts.find("Gotham", false, false).has_value());  // no fonts at all

    told.asked.clear();
    fonts.set_shipped_fonts(index_of("liberation sans", "stand-in"));
    fonts.set_stand_in_family("Liberation Sans");
    const auto stand_in = fonts.find("Gotham", true, true);
    REQUIRE(stand_in.has_value());
    CHECK(stand_in->path == "stand-in-bolditalic.ttf");
    CHECK(stand_in->source == FontSource::StandIn);
    CHECK(told.asked == std::vector<std::string>{"Gotham"});

    // No family at all is the stand-in's, and nothing to tell.
    told.asked.clear();
    const auto none = fonts.find("", false, false);
    REQUIRE(none.has_value());
    CHECK(none->path == "stand-in-regular.ttf");
    CHECK(told.asked.empty());

    // One whose file would not load goes the same way.
    fonts.set_library_fonts(index_of("gotham", "broken"));
    const auto own = fonts.find("Gotham", false, false);
    REQUIRE(own.has_value());
    CHECK(own->source == FontSource::Library);
    told.asked.clear();
    const auto instead = fonts.stand_in_for("Gotham", false, false);
    REQUIRE(instead.has_value());
    CHECK(instead->path == "stand-in-regular.ttf");
    CHECK(told.asked == std::vector<std::string>{"Gotham"});

    // The library's copy of the stand-in's own family may not be here yet.
    fonts.set_library_fonts(index_of("liberation sans", "library"));
    CHECK(fonts.find("Gotham", false, false)->path == "stand-in-regular.ttf");
}

TEST_CASE("What text is drawn with changes with the faces of the families it names alone",
          "[fonts]")
{
    const seventhslide::test::TempDir tmp;
    for (const char* face : {"wide-regular.ttf", "wide-bold.ttf", "wide-italic.ttf",
                             "wide-bolditalic.ttf", "plain-regular.ttf", "plain-bold.ttf",
                             "plain-italic.ttf", "plain-bolditalic.ttf"}) {
        std::ofstream(tmp.path / face) << face;
    }
    const auto here = [&](const std::string& family, const std::string& name) {
        return index_of(family, (tmp.path / name).string());
    };
    FontRegistry fonts;
    const std::set<std::string> named{"SSFixture Wide"};

    // None: the stand-in.
    const auto none = fonts.drawn_with(named);
    CHECK(none.files_here);
    CHECK_FALSE(none.key.empty());
    CHECK(fonts.drawn_with({"ssfixture wide"}).key == none.key);

    // Another family: the same.
    fonts.set_library_fonts(here("ssfixture plain", "plain"));
    CHECK(fonts.drawn_with(named).key == none.key);

    // Its own: another key, and again when it is replaced.
    auto both = here("ssfixture plain", "plain");
    both.merge(here("ssfixture wide", "wide"));
    fonts.set_library_fonts(both);
    const auto own = fonts.drawn_with(named);
    CHECK(own.files_here);
    CHECK(own.key != none.key);
    CHECK(fonts.drawn_with({"SSFIXTURE WIDE", "ssfixture wide"}).key == own.key);
    fonts.set_library_fonts(here("ssfixture wide", "plain"));
    CHECK(fonts.drawn_with(named).key != own.key);

    // A face whose file is not here yet, until it comes.
    fonts.set_library_fonts(here("ssfixture wide", "coming"));
    const auto coming = fonts.drawn_with(named);
    CHECK_FALSE(coming.files_here);
    for (const char* face : {"coming-regular.ttf", "coming-bold.ttf", "coming-italic.ttf",
                             "coming-bolditalic.ttf"}) {
        std::ofstream(tmp.path / face) << face;
    }
    CHECK_FALSE(fonts.drawn_with(named).files_here);
    fonts.files_arrived();
    const auto came = fonts.drawn_with(named);
    CHECK(came.files_here);
    CHECK(came.key != coming.key);

    // A face whose file would not load is drawn in the stand-in until the
    // fonts are set again.
    CHECK(fonts.stand_in_for("SSFixture Wide", true, false) == std::nullopt);
    const auto failed = fonts.drawn_with(named);
    CHECK_FALSE(failed.files_here);
    CHECK(failed.key != came.key);
    CHECK(fonts.drawn_with({"ssfixture plain"}).files_here);
    fonts.set_library_fonts(here("ssfixture wide", "coming"));
    CHECK(fonts.drawn_with(named).key == came.key);
}

TEST_CASE("What text in a family nobody has is drawn with is the stand-in's", "[fonts]")
{
    FontRegistry fonts;
    const std::set<std::string> named{"Gotham"};
    const auto bare = fonts.drawn_with(named);
    fonts.set_shipped_fonts(index_of("liberation sans", "stand-in"));
    fonts.set_stand_in_family("Liberation Sans");
    const auto stand_in = fonts.drawn_with(named);
    CHECK(stand_in.files_here);
    CHECK(stand_in.key != bare.key);
    fonts.set_shipped_fonts(index_of("liberation sans", "another"));
    CHECK(fonts.drawn_with(named).key != stand_in.key);
}
