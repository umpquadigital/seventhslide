#include <catch2/catch_test_macros.hpp>

#include <seventhslide/model/author.hpp>

#include <string>
#include <vector>

using seventhslide::model::Author;
using seventhslide::model::AuthorRole;
using seventhslide::model::author_roles_from_type_string;
using seventhslide::model::authors_from_json;
using seventhslide::model::authors_to_json;
using seventhslide::model::join_author_names;
using seventhslide::model::k_author_role_arrangement;
using seventhslide::model::k_author_role_music;
using seventhslide::model::k_author_role_other;
using seventhslide::model::k_author_role_translation;
using seventhslide::model::k_author_role_words;

namespace {

AuthorRole role(std::string_view type, std::string lang = {})
{
    return AuthorRole{std::string(type), std::move(lang)};
}

}  // namespace

TEST_CASE("A song file's role string names its roles, whatever its program calls them", "[model][author]")
{
    const auto one = [](std::string_view type) { return std::vector<AuthorRole>{role(type)}; };
    CHECK(author_roles_from_type_string("Words") == one(k_author_role_words));
    CHECK(author_roles_from_type_string("lyrics") == one(k_author_role_words));
    CHECK(author_roles_from_type_string("Composer") == one(k_author_role_music));
    CHECK(author_roles_from_type_string("music") == one(k_author_role_music));
    CHECK(author_roles_from_type_string("translator") == one(k_author_role_translation));
    CHECK(author_roles_from_type_string("Arranged") == one(k_author_role_arrangement));
    CHECK(author_roles_from_type_string("arr.") == one(k_author_role_arrangement));

    const std::vector<AuthorRole> both{role(k_author_role_words), role(k_author_role_music)};
    CHECK(author_roles_from_type_string("wordsMusic") == both);
    CHECK(author_roles_from_type_string("words and music") == both);

    CHECK(author_roles_from_type_string("Paraphrase") == one(k_author_role_other));
    CHECK(author_roles_from_type_string("").empty());
}

TEST_CASE("add_role normalises, de-duplicates and drops empty credits", "[model][author]")
{
    Author a{"Ada"};
    a.add_role(role("Words"));
    a.add_role(role("lyrics"));  // same credit, spelled differently
    a.add_role(role(""));
    a.add_role(role("descant"));  // no such type: other's to say
    REQUIRE(a.roles == std::vector<AuthorRole>{role(k_author_role_words)});

    // Other is one credit, like any other.
    a.add_role(role(k_author_role_other));
    a.add_role(role("Custom"));
    REQUIRE(a.roles == std::vector<AuthorRole>{role(k_author_role_words), role(k_author_role_other)});

    // ``lang`` belongs to a translation and is cleared off anything else.
    Author b{"Bo"};
    b.add_role(role(k_author_role_music, "es"));
    b.add_role(role(k_author_role_translation, "es"));
    REQUIRE(b.roles[0].lang.empty());
    REQUIRE(b.roles[1].lang == "es");
}

TEST_CASE("Authors round-trip through their one stored shape", "[model][author]")
{
    const std::vector<Author> authors{
        Author{"Ada", {role(k_author_role_words), role(k_author_role_music)}},
        Author{"Bo", {role(k_author_role_translation, "es")}},
        Author{"Cy"}};
    const auto j = authors_to_json(authors);
    REQUIRE(j[0] == nlohmann::json({{"name", "Ada"},
                                    {"roles", {{{"type", "words"}}, {{"type", "music"}}}}}));
    REQUIRE(j[1]["roles"][0] == nlohmann::json({{"type", "translation"}, {"lang", "es"}}));
    REQUIRE(j[2] == nlohmann::json({{"name", "Cy"}, {"roles", nlohmann::json::array()}}));
    REQUIRE(authors_from_json(j) == authors);
}

TEST_CASE("Reading authors tolerates malformed entries", "[model][author]")
{
    const auto read = authors_from_json(nlohmann::json::array({
        {{"name", "  Ada  "}, {"roles", {{{"type", "Lyrics"}}, "music", {{"type", 3}}}}},
        {{"name", "Bo"}, {"roles", "words"}},
    }));
    REQUIRE(read.size() == 2);
    REQUIRE(read[0].name == "Ada");
    // Types are normalised like any added role; entries that are not role
    // objects, or name no type, are skipped.
    REQUIRE(read[0].roles == std::vector<AuthorRole>{role(k_author_role_words)});
    REQUIRE(read[1].roles.empty());
    // Nameless and non-object entries are skipped, not turned into blank authors.
    REQUIRE(authors_from_json(nlohmann::json::array({"Ada", {{"roles", {}}}, 7})).empty());
    REQUIRE(authors_from_json(nlohmann::json{{"a", {{"name", "Ada"}}}}).empty());
}

TEST_CASE("join_author_names skips blanks", "[model][author]")
{
    const std::vector<Author> authors{"Ada", "", "Bo"};
    REQUIRE(join_author_names(authors) == "Ada, Bo");
    REQUIRE(join_author_names({}).empty());
}
