#include <catch2/catch_test_macros.hpp>

#include <seventhslide/util/random_id.hpp>
#include <seventhslide/util/strings.hpp>
#include <seventhslide/util/text_encoding.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace util = seventhslide::util;

TEST_CASE("util::trim strips ASCII whitespace only", "[util][strings]")
{
    REQUIRE(util::trim_view(" \t\r\n\f\vabc \n") == "abc");
    REQUIRE(util::trim_view("   ").empty());
    REQUIRE(util::trim_view("").empty());
    REQUIRE(util::trim("a b") == "a b");
    // A non-breaking space (U+00A0) is text, not padding.
    REQUIRE(util::trim("\xC2\xA0x") == "\xC2\xA0x");
}

TEST_CASE("util::first_line ends at the first line break of either kind", "[util][strings]")
{
    REQUIRE(util::first_line(" one\ntwo") == " one");
    REQUIRE(util::first_line("one\r\ntwo") == "one");
    REQUIRE(util::first_line("one") == "one");
    REQUIRE(util::first_line("\ntwo").empty());
}

TEST_CASE("util::digits_in keeps a text's digits, in order", "[util][strings]")
{
    REQUIRE(util::digits_in("CCLI Song # 220-25") == "22025");
    REQUIRE(util::digits_in("no number").empty());
}

TEST_CASE("util::all_digits and is_ascii ask it of every character", "[util][strings]")
{
    CHECK(util::all_digits("0123456789"));
    CHECK_FALSE(util::all_digits(""));
    for (const auto* text : {"12a", "-1", " 1", "1.5", "\xD9\xA1"}) {
        CAPTURE(text);
        CHECK_FALSE(util::all_digits(text));
    }

    CHECK(util::is_ascii(""));
    CHECK(util::is_ascii("Amazing Grace\n\x7f"));
    CHECK_FALSE(util::is_ascii("Caf\xC3\xA9"));
}

TEST_CASE("util case folding leaves non-ASCII bytes untouched", "[util][strings]")
{
    REQUIRE(util::to_lower("Pre-Chorus 1A") == "pre-chorus 1a");
    REQUIRE(util::to_upper("v1a") == "V1A");
    const std::string accented = "\xC3\x89glise";  // "Église"
    REQUIRE(util::to_lower(accented) == "\xC3\x89glise");
    REQUIRE(util::to_upper(accented) == "\xC3\x89GLISE");
}

TEST_CASE("util's hex digits are ASCII, in either case or in lower case only", "[util][strings]")
{
    for (const char c : std::string_view("0123456789abcdefABCDEF")) {
        CHECK(util::is_hex_digit(c));
    }
    for (const char c : std::string_view("0123456789abcdef")) {
        CHECK(util::is_lower_hex_digit(c));
    }
    for (const char c : std::string_view("gG-x \xC3\xA0")) {
        CHECK_FALSE(util::is_hex_digit(c));
    }
    CHECK_FALSE(util::is_lower_hex_digit('A'));

    CHECK(util::is_lower_hex("09af", 4));
    CHECK_FALSE(util::is_lower_hex("09af", 3));
    CHECK_FALSE(util::is_lower_hex("09af", 5));
    CHECK_FALSE(util::is_lower_hex("09aF", 4));
}

TEST_CASE("A byte past ASCII is no letter, digit or space whatever the locale", "[util][strings]")
{
    for (int b = 0x80; b <= 0xFF; ++b) {
        const auto c = static_cast<char>(b);
        INFO(b);
        CHECK_FALSE(util::is_alnum(c));
        CHECK_FALSE(util::is_space(c));
        CHECK_FALSE(util::is_hex_digit(c));
    }
    // "à" ends in 0xA0, a space in Latin-1: trimmed, it stays whole.
    CHECK(util::trim_view("x\xC3\xA0") == "x\xC3\xA0");
}

TEST_CASE("util::fold_alnum keeps ASCII letters and digits, lower-cased", "[util][strings]")
{
    CHECK(util::fold_alnum("Words & Music") == "wordsmusic");
    CHECK(util::fold_alnum("words_music") == "wordsmusic");
    CHECK(util::fold_alnum("1 Kings") == "1kings");
    CHECK(util::fold_alnum("\xC3\x89glise") == "glise");
    CHECK(util::fold_alnum("").empty());
}

TEST_CASE("util::slug puts one separator between words, and none at the ends", "[util][strings]")
{
    CHECK(util::slug("SeventhSlide Main", '_') == "seventhslide_main");
    CHECK(util::slug("  Hall -- 2!  ", '-') == "hall-2");
    CHECK(util::slug("\xC3\x89glise de Lyon", '_') == "glise_de_lyon");
    CHECK(util::slug("caf\xC3\xA9s", '-') == "caf-s");
    CHECK(util::slug("---", '-').empty());
    CHECK(util::slug("", '_').empty());
}

TEST_CASE("util::iequals and contains_ci", "[util][strings]")
{
    REQUIRE(util::iequals("CHORD", "chord"));
    REQUIRE_FALSE(util::iequals("chord", "chords"));
    REQUIRE(util::iequals("", ""));
    REQUIRE(util::contains_ci("SemiBold Italic", "bold"));
    REQUIRE(util::contains_ci("anything", ""));
    REQUIRE_FALSE(util::contains_ci("Bol", "bold"));
}

TEST_CASE("util::split_ws drops empty pieces", "[util][strings]")
{
    REQUIRE(util::split_ws("  v1 c1\t\nb1  ") == std::vector<std::string_view>{"v1", "c1", "b1"});
    REQUIRE(util::split_ws(" \t ").empty());
    REQUIRE(util::split_words("a  b") == std::vector<std::string>{"a", "b"});
}

TEST_CASE("util::split keeps empty parts, and util::join puts them back", "[util][strings]")
{
    using Parts = std::vector<std::string_view>;
    CHECK(util::split("a,b,c", ",") == Parts{"a", "b", "c"});
    CHECK(util::split("", ",") == Parts{""});
    CHECK(util::split(",a,,", ",") == Parts{"", "a", "", ""});
    CHECK(util::split("a||b|||c", "||") == Parts{"a", "b", "|c"});

    CHECK(util::join(Parts{}, ", ").empty());
    CHECK(util::join(std::vector<std::string>{"a"}, ", ") == "a");
    CHECK(util::join(util::split(",a,,", ","), "\n") == "\na\n\n");
}

TEST_CASE("util::replace_all replaces every match, from the left", "[util][strings]")
{
    CHECK(util::replace_all("--a----b-", "--", "+") == "+a++b-");
    CHECK(util::replace_all("aaa", "aa", "aaa") == "aaaa");
    CHECK(util::replace_all("no match", "--", "+") == "no match");
    CHECK(util::replace_all("", "--", "+").empty());
}

TEST_CASE("util::utf8_length counts code points", "[util][strings]")
{
    REQUIRE(util::utf8_length("") == 0);
    REQUIRE(util::utf8_length("abc") == 3);
    REQUIRE(util::utf8_length("\xC3\xA9t\xC3\xA9") == 3);   // "été"
    REQUIRE(util::utf8_length("\xF0\x9F\x8E\xB5") == 1);    // one emoji
}

TEST_CASE("util::append_utf8 writes a code point, and U+FFFD for none", "[util][strings]")
{
    const auto utf8 = [](char32_t cp) {
        std::string out = "x";
        util::append_utf8(out, cp);
        return out;
    };
    REQUIRE(utf8(U'a') == "xa");
    REQUIRE(utf8(0xE9) == "x\xC3\xA9");
    REQUIRE(utf8(0x2019) == "x\xE2\x80\x99");
    REQUIRE(utf8(0x1F3B5) == "x\xF0\x9F\x8E\xB5");
    REQUIRE(utf8(0xD800) == "x\xEF\xBF\xBD");
    REQUIRE(utf8(0x110000) == "x\xEF\xBF\xBD");
}

TEST_CASE("util::utf8_sequence_length reads a lead byte", "[util][strings]")
{
    REQUIRE(util::utf8_sequence_length('a') == 1);
    REQUIRE(util::utf8_sequence_length(0xC3) == 2);
    REQUIRE(util::utf8_sequence_length(0xE2) == 3);
    REQUIRE(util::utf8_sequence_length(0xF0) == 4);
    REQUIRE(util::utf8_sequence_length(0x80) == 1);  // a continuation byte
}

TEST_CASE("util::starts_with_ci", "[util][strings]")
{
    REQUIRE(util::starts_with_ci("RGBA(1,2,3)", "rgba("));
    REQUIRE(util::starts_with_ci("<Size=12>", "<size="));
    REQUIRE_FALSE(util::starts_with_ci("rgb", "rgba"));
    REQUIRE(util::starts_with_ci("anything", ""));
}

TEST_CASE("util::next_brace_span finds clean spans only", "[util][strings]")
{
    const std::string_view s = "a {x} {y {z} {\n} {w";
    auto span = util::next_brace_span(s, 0);
    REQUIRE(span);
    REQUIRE(span->inner(s) == "x");
    // "{y {z}": the first brace does not close cleanly; the scan resumes at "{z}".
    span = util::next_brace_span(s, span->end);
    REQUIRE(span);
    REQUIRE(span->inner(s) == "z");
    // "{\n}" spans a newline and "{w" never closes.
    REQUIRE_FALSE(util::next_brace_span(s, span->end));
    REQUIRE(util::next_brace_span("{}", 0)->inner("{}").empty());
}

TEST_CASE("util::parse_leading_int reads like stoi but never throws", "[util][strings]")
{
    REQUIRE(util::parse_leading_int("42") == 42);
    REQUIRE(util::parse_leading_int("  -7px") == -7);
    REQUIRE(util::parse_leading_int("+3") == 3);
    REQUIRE(util::parse_leading_int("007") == 7);
    REQUIRE(util::parse_leading_int("2147483647") == 2147483647);
    REQUIRE(util::parse_leading_int("-2147483648") == -2147483647 - 1);

    REQUIRE_FALSE(util::parse_leading_int(""));
    REQUIRE_FALSE(util::parse_leading_int("-"));
    REQUIRE_FALSE(util::parse_leading_int("+"));
    REQUIRE_FALSE(util::parse_leading_int("+-5"));
    REQUIRE_FALSE(util::parse_leading_int("-+5"));
    REQUIRE_FALSE(util::parse_leading_int("- 5"));
    REQUIRE_FALSE(util::parse_leading_int("bold"));
    REQUIRE_FALSE(util::parse_leading_int("2147483648"));
    REQUIRE_FALSE(util::parse_leading_int("-2147483649"));
    REQUIRE_FALSE(util::parse_leading_int("99999999999999999999999"));
}

TEST_CASE("xml_escape escapes markup, and quotes only for attributes", "[util][strings]")
{
    REQUIRE(util::xml_escape("a < b && c > \"d\" 'e'") == "a &lt; b &amp;&amp; c &gt; \"d\" 'e'");
    REQUIRE(util::xml_escape("say \"hi\" & 'bye'", true)
            == "say &quot;hi&quot; &amp; &apos;bye&apos;");
    REQUIRE(util::xml_escape("Café", true) == "Café");
}

TEST_CASE("util::utf8_char reads one well-formed character of any length", "[util][strings]")
{
    const auto read = [](std::string_view bytes) {
        char32_t cp = 0;
        const auto length = util::utf8_char(bytes, cp);
        return std::pair{length, length > 0 ? cp : U'\0'};
    };
    const auto none = std::pair{std::size_t{0}, U'\0'};
    CHECK(read("a!") == std::pair{std::size_t{1}, U'a'});
    CHECK(read("\xC3\xA9!") == std::pair{std::size_t{2}, char32_t{0xE9}});
    CHECK(read("\xE2\x99\xAD!") == std::pair{std::size_t{3}, char32_t{0x266D}});
    CHECK(read("\xF4\x8F\xBF\xBF!") == std::pair{std::size_t{4}, char32_t{0x10FFFF}});

    CHECK(read("") == none);
    for (const auto* bytes : {"\x80", "\xF8\x88\x80\x80\x80", "\xFF",  // no first byte
                              "\xC3", "\xE2\x82", "\xF0\x9F\x98",     // cut short
                              "\xC3(", "\xE2\x82(", "\xF0\x9F\x98(",
                              "\xC1\xBF", "\xE0\x9F\xBF", "\xF0\x8F\xBF\xBF",  // overlong
                              "\xED\xA0\x80", "\xF4\x90\x80\x80"}) {  // a surrogate, past the last
        CAPTURE(bytes);
        CHECK(read(bytes) == none);
    }
}

TEST_CASE("util::printable keeps what is seen, as many characters as asked", "[util][strings]")
{
    using seventhslide::util::printable;
    CHECK(printable("Church PC", 64) == "Church PC");
    CHECK(printable("Pew\n\x1b[2J\x7f\xc2\x85!", 64) == "Pew[2J!");
    // Turned around, joined or spaced unseen: each such character goes.
    CHECK(printable("Lap\xe2\x80\xaetop\xe2\x81\xa6x\xe2\x81\xa9\xe2\x80\x8b\xe2\x80\x8f\xef\xbb\xbf", 64) == "Laptopx");
    CHECK(printable("\xe2\x80\xa8\xd8\x9c", 64).empty());
    // Soft hyphen, grapheme joiner, Hangul fillers, Mongolian vowel
    // separator, variation selectors, interlinear annotation marks, tags.
    CHECK(printable("P\xc2\xad" "e\xcd\x8f" "w\xe1\x85\x9f\xe1\x85\xa0\xe3\x85\xa4\xe1\xa0\x8e"
                    "\xef\xb8\x80\xef\xb8\x8d\xef\xbf\xb9\xef\xbf\xbb\xf3\xa0\x80\x81\xf3\xa0\x81\xbf!",
                    64)
          == "Pew!");
    // What emoji are made of stays: a heart in colour, a family of three
    // joined, each kept as it is.
    const std::string heart = "\xe2\x9d\xa4\xef\xb8\x8f";
    const std::string family = "\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7";
    CHECK(printable(heart + " Church " + family, 64) == heart + " Church " + family);
    // Characters, not bytes; what is not UTF-8 goes.
    CHECK(printable("\xc3\xa9\xc3\xa9\xc3\xa9", 2) == "\xc3\xa9\xc3\xa9");
    CHECK(printable("a\xff\xc3" "b", 64) == "ab");
}

TEST_CASE("util::is_printable takes a text printable would not change", "[util][strings]")
{
    using seventhslide::util::is_printable;
    CHECK(is_printable("", 0));
    CHECK(is_printable("\xe2\x9d\xa4\xef\xb8\x8f Church", 64));
    // As many characters as asked, not bytes.
    CHECK(is_printable("\xc3\xa9\xc3\xa9", 2));
    CHECK_FALSE(is_printable("\xc3\xa9\xc3\xa9\xc3\xa9", 2));
    // Hidden, a control character, not UTF-8.
    CHECK_FALSE(is_printable("Church\xe2\x80\x8bPC", 64));
    CHECK_FALSE(is_printable("Pew\n", 64));
    CHECK_FALSE(is_printable("a\xff", 64));
}

TEST_CASE("util::random_hex_id gives 16 lower-case hex digits a word, none alike across threads",
          "[util][strings]")
{
    CHECK(util::random_hex_id(0).empty());
    const auto one = util::random_hex_id(1);
    CHECK(one.size() == 16);
    CHECK(std::all_of(one.begin(), one.end(), util::is_lower_hex_digit));

    constexpr int k_threads = 4;
    constexpr int k_each = 2500;
    std::vector<std::vector<std::string>> made(k_threads);
    {
        std::vector<std::jthread> threads;
        for (auto& ids : made) {
            threads.emplace_back([&ids] {
                for (int i = 0; i < k_each; ++i) {
                    ids.push_back(util::random_hex_id(2));
                }
            });
        }
    }
    std::set<std::string> seen;
    for (const auto& ids : made) {
        seen.insert(ids.begin(), ids.end());
    }
    CHECK(seen.size() == std::size_t{k_threads} * k_each);
    CHECK(std::all_of(seen.begin(), seen.end(), [](const std::string& id) { return id.size() == 32; }));
}
