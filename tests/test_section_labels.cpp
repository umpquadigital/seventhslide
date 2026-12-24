#include <seventhslide/parse/section_labels.hpp>
#include <seventhslide/parse/verse_ref.hpp>
#include <seventhslide/theme/show_values.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

using seventhslide::parse::k_section_tokens;
using seventhslide::parse::next_labelled_section;
using seventhslide::parse::section_label;
using seventhslide::parse::section_token_values;
using seventhslide::parse::SectionLabel;

TEST_CASE("section_label writes a code each way", "[parse][section]")
{
    CHECK(section_label("v1", SectionLabel::Code) == "V1");
    CHECK(section_label("v1", SectionLabel::Name) == "Verse 1");
    CHECK(section_label("v1", SectionLabel::Type) == "Verse");
    CHECK(section_label("v1", SectionLabel::Letter) == "V");
    CHECK(section_label("v1", SectionLabel::Number) == "1");
    CHECK(section_label("p2", SectionLabel::Name) == "Pre-Chorus 2");
    // A lettered part is its verse.
    CHECK(section_label("v3b", SectionLabel::Name) == "Verse 3");
    // Numbers outside the editors' 1-99 are kept.
    CHECK(section_label("v150", SectionLabel::Name) == "Verse 150");
    CHECK(section_label("v0", SectionLabel::Number) == "0");
}

TEST_CASE("section_label: a Bible verse, a title and a code with no type", "[parse][section]")
{
    CHECK(section_label("3:16", SectionLabel::Code) == "3:16");
    CHECK(section_label("3:16", SectionLabel::Name) == "Verse 16");
    CHECK(section_label("3:16", SectionLabel::Number) == "16");
    CHECK(section_label("t1", SectionLabel::Name) == "Title 1");
    CHECK(section_label("t2", SectionLabel::Name) == "Title 2");
    CHECK(section_label("t2", SectionLabel::Number) == "2");
    CHECK(section_label("t2", SectionLabel::Code) == "T2");
    CHECK(section_label("misc", SectionLabel::Code) == "MISC");
    CHECK(section_label("misc", SectionLabel::Name).empty());
    CHECK(section_label("", SectionLabel::Name).empty());
}

TEST_CASE("A verse reference is a chapter and a verse in range, up to three digits each",
          "[parse][section]")
{
    using seventhslide::parse::parse_verse_ref;
    using seventhslide::parse::VerseRef;
    CHECK(parse_verse_ref("3:16") == VerseRef{.chapter = 3, .verse = 16});
    CHECK(parse_verse_ref("119:176") == VerseRef{.chapter = 119, .verse = 176});
    CHECK(parse_verse_ref("003:016") == VerseRef{.chapter = 3, .verse = 16});
    for (const char* text : {"", ":", "3", "3:", ":16", "0:1", "3:0", "151:1", "3:177", "0003:16",
                             "+3:16", "-3:16", "3: 16", "3:16a", "3:16:1", "3:99999999999"}) {
        INFO(text);
        CHECK_FALSE(parse_verse_ref(text));
    }
}

TEST_CASE("next_labelled_section skips runs with no label", "[parse][section]")
{
    const std::vector<std::string> codes{"v1", "", "c1"};
    CHECK(next_labelled_section(codes, -1) == 0);
    CHECK(next_labelled_section(codes, 0) == 2);
    CHECK(next_labelled_section(codes, 2) == -1);
    CHECK(next_labelled_section({}, -1) == -1);
}

TEST_CASE("Section tokens name the current section and the next", "[parse][section]")
{
    const std::vector<std::string> codes{"v1", "c2"};
    const auto values = section_token_values(codes, 0, 1);
    REQUIRE(values.size() == k_section_tokens.size());
    CHECK(values.at("current-verse") == "Verse 1");
    CHECK(values.at("current-verse-num") == "1");
    CHECK(values.at("current-verse-type") == "Verse");
    CHECK(values.at("current-verse-type-s") == "V");
    CHECK(values.at("next-verse") == "Chorus 2");
    CHECK(values.at("next-verse-num") == "2");
    CHECK(values.at("next-verse-type") == "Chorus");
    CHECK(values.at("next-verse-type-s") == "C");
    // With no next section its tokens are empty, not missing.
    const auto last = section_token_values(codes, 1, -1);
    CHECK(last.at("current-verse") == "Chorus 2");
    CHECK(last.at("next-verse").empty());
    CHECK(last.size() == k_section_tokens.size());
}

TEST_CASE("Every section token is one a theme lists", "[parse][section][overlay]")
{
    using seventhslide::theme::ElementContext;
    for (const auto ctx : {ElementContext::Song, ElementContext::Titles, ElementContext::Bible}) {
        const auto listed = seventhslide::theme::token_names(ctx, {});
        for (const auto& token : k_section_tokens) {
            INFO(token.name);
            CHECK(std::ranges::count(listed, token.name) == 1);
        }
    }
}
