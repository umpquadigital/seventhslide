// The one set of tolerant JSON readers, shared by model, theme, scene and the
// painters: wrong types, non-objects, and whether a float rounds or truncates.
// And JSON another program or computer wrote, parsed only when it nests no
// deeper than a bound (parse.hpp).

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/json/parse.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/util/numbers.hpp>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using seventhslide::json::array_or_empty;
using seventhslide::json::as_object;
using seventhslide::json::bool_or;
using seventhslide::json::int_or;
using seventhslide::json::int_value;
using seventhslide::json::num_or;
using seventhslide::json::object_or_empty;
using seventhslide::json::repeats_a_member;
using seventhslide::json::str_or;
using seventhslide::json::strings_in;
using seventhslide::json::strings_or_empty;
using seventhslide::json::style_int;

TEST_CASE("readers fall back for missing keys, wrong types and non-objects", "[json][read]")
{
    const auto obj = nlohmann::json::parse(R"({"s":"x","n":2.5,"b":true,"z":null})");

    REQUIRE(str_or(obj, "s") == "x");
    REQUIRE(str_or(obj, "missing", "fb") == "fb");
    REQUIRE(str_or(obj, "n", "fb") == "fb");   // wrong type
    REQUIRE(str_or(obj, "z", "fb") == "fb");   // null
    REQUIRE(num_or(obj, "n", 0.0) == 2.5);
    REQUIRE(num_or(obj, "s", 1.0) == 1.0);
    REQUIRE(bool_or(obj, "b", false));
    REQUIRE(bool_or(obj, "s", true));

    // A value that is not an object at all reads as all fallbacks, rather than
    // indexing something that has no keys.
    for (const auto& not_object : {nlohmann::json(nullptr), nlohmann::json(7),
                                   nlohmann::json("str"), nlohmann::json::array({1, 2})}) {
        REQUIRE(str_or(not_object, "s", "fb") == "fb");
        REQUIRE(num_or(not_object, "n", 1.5) == 1.5);
        REQUIRE(int_or(not_object, "n", 3) == 3);
        REQUIRE(bool_or(not_object, "b", true));
        REQUIRE(object_or_empty(not_object, "o").empty());
        REQUIRE(array_or_empty(not_object, "a").empty());
    }
}

TEST_CASE("int_or rounds and style_int truncates", "[json][read]")
{
    // Geometry from a theme means the nearest pixel; the flat style keys the
    // painters read have always truncated, and their output is pixel-compared.
    const auto obj = nlohmann::json::parse(R"({"a":47.6,"b":-47.6,"c":48})");

    REQUIRE(int_or(obj, "a", 0) == 48);
    REQUIRE(int_or(obj, "b", 0) == -48);
    REQUIRE(int_or(obj, "c", 0) == 48);

    REQUIRE(style_int(obj, "a", 0) == 47);
    REQUIRE(style_int(obj, "b", 0) == -47);
    REQUIRE(style_int(obj, "c", 0) == 48);
    REQUIRE(style_int(obj, "missing", 9) == 9);
}

TEST_CASE("int_or gives the fallback for a number no int holds", "[json][read]")
{
    // A stored port or height edited by hand: not whatever its cast wraps to.
    const auto obj = nlohmann::json::parse(R"({"big":1e12,"small":-1e12,"edge":2147483647})");
    CHECK(int_or(obj, "big", 7) == 7);
    CHECK(int_or(obj, "small", 7) == 7);
    CHECK(int_or(obj, "edge", 7) == 2147483647);
}

TEST_CASE("style_int gives the fallback for a number no int holds", "[json][read]")
{
    // A synced theme's behaviour key, edited by hand or written by a stranger:
    // the fallback, not a cast that is undefined for a double and wraps for
    // a wide integer.
    const auto obj = nlohmann::json::parse(
        R"({"big":1e300,"small":-1e300,"wide":5000000000,"low":-5000000000,"edge":2147483647.9})");
    CHECK(style_int(obj, "big", 7) == 7);
    CHECK(style_int(obj, "small", 7) == 7);
    CHECK(style_int(obj, "wide", 7) == 7);
    CHECK(style_int(obj, "low", 7) == 7);
    CHECK(style_int(obj, "edge", 7) == 2147483647);
    CHECK(int_or(obj, "wide", 7) == 7);
}

TEST_CASE("A number that is not finite reads as the fallback", "[json][read]")
{
    // JSON text cannot hold one, but a value built in memory (from QML) can.
    nlohmann::json obj = nlohmann::json::object();
    obj["nan"] = std::numeric_limits<double>::quiet_NaN();
    obj["inf"] = std::numeric_limits<double>::infinity();
    obj["ninf"] = -std::numeric_limits<double>::infinity();
    for (const char* key : {"nan", "inf", "ninf"}) {
        INFO(key);
        CHECK(num_or(obj, key, 1.5) == 1.5);
        CHECK(int_or(obj, key, 3) == 3);
        CHECK(style_int(obj, key, 4) == 4);
    }
}

TEST_CASE("int_value reads one value as int_or reads a key", "[json][read]")
{
    CHECK(int_value(nlohmann::json(47.6), 0) == 48);
    CHECK(int_value(nlohmann::json(-47.5), 0) == -48);
    CHECK(int_value(nlohmann::json(1e12), 9) == 9);
    CHECK(int_value(nlohmann::json("3"), 9) == 9);
    CHECK(int_value(nlohmann::json(nullptr), 9) == 9);
}

TEST_CASE("int_from says when a number does not fit the type", "[json][read]")
{
    using seventhslide::util::int_from;
    CHECK(int_from(47.9) == 47);
    CHECK(int_from(-47.9) == -47);
    CHECK(int_from(2147483647.5) == 2147483647);
    CHECK(int_from(-2147483648.5) == std::numeric_limits<int>::min());
    CHECK_FALSE(int_from(2147483648.0));
    CHECK_FALSE(int_from(-2147483649.0));
    CHECK_FALSE(int_from(1e300));
    CHECK_FALSE(int_from(std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(int_from(std::numeric_limits<double>::infinity()));
    CHECK(int_from<std::int64_t>(5e9) == 5'000'000'000);
    CHECK_FALSE(int_from<std::int64_t>(1e19));
    CHECK_FALSE(int_from<std::int64_t>(-1e19));
}

TEST_CASE("number_of reads a text that is a number and nothing else", "[util][numbers]")
{
    using seventhslide::util::number_of;
    CHECK(number_of<int>("007") == 7);
    CHECK(number_of<int>("-7") == -7);
    CHECK(number_of<double>("2.5") == 2.5);
    CHECK(number_of<std::uint16_t>("65535") == 65535);
    for (const auto* text : {"", "-", "+7", " 7", "7 ", "7px", "NA", "2147483648"}) {
        CAPTURE(text);
        CHECK_FALSE(number_of<int>(text));
    }
    CHECK_FALSE(number_of<std::uint16_t>("65536"));
    CHECK_FALSE(number_of<std::uint16_t>("-1"));
}

TEST_CASE("bool_or reads booleans only", "[json][read]")
{
    const auto obj = nlohmann::json::parse(R"({"yes":true,"no":false,"one":1,"zero":0,"s":"true"})");

    REQUIRE(bool_or(obj, "yes", false));
    REQUIRE_FALSE(bool_or(obj, "no", true));
    REQUIRE_FALSE(bool_or(obj, "one", false));
    REQUIRE(bool_or(obj, "zero", true));
    REQUIRE(bool_or(obj, "s", true));
    REQUIRE(bool_or(obj, "missing", true));
}

TEST_CASE("object_or_empty and array_or_empty keep the shape", "[json][read]")
{
    const auto obj = nlohmann::json::parse(R"({"o":{"k":1},"a":[1,2],"s":"x"})");

    REQUIRE(object_or_empty(obj, "o").at("k") == 1);
    REQUIRE(object_or_empty(obj, "a").is_object());
    REQUIRE(object_or_empty(obj, "a").empty());
    REQUIRE(array_or_empty(obj, "a").size() == 2);
    REQUIRE(array_or_empty(obj, "s").is_array());
    REQUIRE(array_or_empty(obj, "s").empty());
}

TEST_CASE("as_object keeps an object and reads anything else as an empty one", "[json][read]")
{
    const nlohmann::json obj = {{"k", 1}};
    CHECK(as_object(obj) == obj);
    for (const char* other : {"null", "3", "true", R"("x")", "[1]"}) {
        CAPTURE(other);
        CHECK(as_object(nlohmann::json::parse(other)) == nlohmann::json::object());
    }
}

TEST_CASE("strings_in keeps only the strings of an array", "[json][read]")
{
    using Strings = std::vector<std::string>;
    const auto obj = nlohmann::json::parse(R"({"a":["x",1,null,"y",["z"]],"s":"x"})");

    REQUIRE(strings_in(obj.at("a")) == Strings{"x", "y"});
    REQUIRE(strings_in(obj.at("s")).empty());
    REQUIRE(strings_in(nullptr).empty());
    REQUIRE(strings_or_empty(obj, "a") == Strings{"x", "y"});
    REQUIRE(strings_or_empty(obj, "s").empty());
    REQUIRE(strings_or_empty(obj, "missing").empty());
    REQUIRE(strings_or_empty(nlohmann::json::array({"x"}), "a").empty());
}

TEST_CASE("JSON nested past a bound is refused before it is parsed", "[json][parse]")
{
    using seventhslide::json::k_max_depth;
    using seventhslide::json::parse_limited;
    const auto nested = [](int depth, char open, char close) {
        return std::string(static_cast<std::size_t>(depth), open) + std::string(static_cast<std::size_t>(depth), close);
    };
    CHECK(parse_limited(nested(k_max_depth, '[', ']'), k_max_depth));
    CHECK_FALSE(parse_limited(nested(k_max_depth + 1, '[', ']'), k_max_depth));
    CHECK(parse_limited(R"({"a": {"b": [1]}})", 3));
    CHECK_FALSE(parse_limited(R"({"a": {"b": [1]}})", 2));
    // A text a few megabytes long nests no deeper for being long.
    CHECK_FALSE(parse_limited(nested(200000, '[', ']'), 16));
    CHECK_FALSE(parse_limited(R"({"a": )" + nested(200000, '[', ']') + "}", k_max_depth));
    CHECK_FALSE(parse_limited("{not json", k_max_depth));
    CHECK_FALSE(parse_limited("", k_max_depth));
    CHECK(parse_limited("7", 0) == nlohmann::json(7));
}

TEST_CASE("The JSON depth check reads strings as strings", "[json][parse]")
{
    using seventhslide::json::parse_limited;
    // Brackets inside strings, escaped quotes and backslashes do not count.
    const std::string deep_in_string = R"({"a": ")" + std::string(500, '[') + R"(\"\\", "b": [1]})";
    const auto parsed = parse_limited(deep_in_string, 2);
    REQUIRE(parsed);
    CHECK(parsed->at("a") == std::string(500, '[') + "\"\\");
    CHECK(parse_limited(R"(["\\", "]]]]", [["{"]]])", 3));
    CHECK_FALSE(parse_limited(R"(["\\", "]]]]", [["{"]]])", 2));
    // An escaped quote does not end a string: the brackets after it are in it.
    CHECK(parse_limited(R"(["\"[[[["])", 1));
    // Closing brackets with none open: no JSON, however few are opened after.
    CHECK_FALSE(parse_limited(std::string(50, ']') + std::string(10, '['), 200));
}

TEST_CASE("A value said in a message is cut short, never within a character", "[json][parse]")
{
    using seventhslide::json::brief;
    CHECK(brief(nlohmann::json{{"a", 1}}) == R"({"a":1})");
    const auto long_one = brief(nlohmann::json(std::string(1000, 'x')), 200);
    CHECK(long_one.size() == 203);
    CHECK(long_one.ends_with("..."));
    // Each "é" is two bytes: the quote and 99 of them, the hundredth left
    // out rather than split.
    std::string accents;
    for (int i = 0; i < 150; ++i) {
        accents += "\xc3\xa9";
    }
    CHECK(brief(nlohmann::json(accents), 200) == "\"" + accents.substr(0, 198) + "...");
}

TEST_CASE("A number is the nearest there is, on every platform", "[json][parse]")
{
    // Computers must read the same of one file: halfway goes to even, and no
    // digit is too far back to count.
    const auto number = [](const char* text) {
        return seventhslide::json::parse_limited(text, 1).value().get<double>();
    };
    CHECK(number("9007199254740993.0") == 9007199254740992.0);
    CHECK(number("9007199254740993.00000000000000000000000000000000001") == 9007199254740994.0);
    CHECK(number("2.2250738585072011e-308") == 0x0.fffffffffffffp-1022);
    CHECK(number("5e-324") == 0x1p-1074);
    CHECK(number("1.7976931348623157e308") == 0x1.fffffffffffffp+1023);
}

TEST_CASE("An object naming a member twice is found, however it is written", "[json][parse]")
{
    for (const auto* once : {"{}", "[]", "7", R"("a")", R"({"a":1,"b":{"a":1}})", R"([{"a":1},{"a":1}])",
                             R"({"a":{"b":1},"c":{"b":1}})", R"({"a":"a","b":"b"})", R"({"a":1,"A":1})"}) {
        INFO(once);
        CHECK_FALSE(repeats_a_member(once));
    }
    for (const auto* twice : {R"({"a":1,"a":1})", R"({"a":1,"b":2,"a":3})", R"({"a":1,"\u0061":2})",
                              R"([1,{"b":{"c":[{"a":1,"a":2}]}}])", R"({"a":{"x":1},"b":1,"a":2})", R"({"":1,"":1})"}) {
        INFO(twice);
        CHECK(repeats_a_member(twice));
    }
    // What does not parse has no two readings.
    CHECK_FALSE(repeats_a_member(R"({"a":1,"a":)"));
}
