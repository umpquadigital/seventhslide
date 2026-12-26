#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "file_test_helpers.hpp"
#include "fixture_files.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/parse/bible.hpp>
#include <seventhslide/parse/xml_safe.hpp>
#include <seventhslide/util/error_text.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using seventhslide::parse::BibleXmlError;
using seventhslide::parse::parse_bible_bytes;
using seventhslide::parse::parse_bible_file;
using seventhslide::parse::parse_bible_reference;
using seventhslide::parse::resolve_bible_book;
using seventhslide::parse::suggest_bible_books;

namespace {

using seventhslide::test::fixtures_dir;
using seventhslide::test::load_json;
using seventhslide::test::write_file;

void require_bible_matches_golden(const std::string& stem)
{
    const auto dir = fixtures_dir("bibles");
    const auto parsed = parse_bible_file(dir / (stem + ".xml"));
    const auto expected = load_json(dir / (stem + ".expected.json"));
    REQUIRE(parsed.name == expected.at("name").get<std::string>());
    REQUIRE(parsed.copyright == expected.at("copyright").get<std::string>());
    REQUIRE(parsed.verses.size() == expected.at("verses").size());
    for (std::size_t i = 0; i < parsed.verses.size(); ++i) {
        const auto& got = parsed.verses[i];
        const auto& exp = expected.at("verses").at(i);
        REQUIRE(got.book == exp.at("book").get<std::string>());
        REQUIRE(got.chapter == exp.at("chapter").get<int>());
        REQUIRE(got.verse_num == exp.at("verse").get<int>());
        REQUIRE(got.text == exp.at("text").get<std::string>());
    }
}

} // namespace

TEST_CASE("parse_bible_file Zefania sample matches golden", "[parse][bible]")
{
    require_bible_matches_golden("zefania_sample");
}

TEST_CASE("A Zefania verse keeps the text of its markup, without notes, and a book is named by its number",
          "[parse][bible]")
{
    // Strong's numbers (gr) with spaces between them, a red-letter STYLE, a
    // note at the start and one before a comma, a line break, a cross
    // reference; books with only a number, one named, one past the canon.
    require_bible_matches_golden("zefania_markup");
}

TEST_CASE("A Bible in Windows-1252 is read as UTF-8, and one in UTF-16 as it says", "[parse][bible]")
{
    const std::string cp1252 = "<?xml version=\"1.0\" encoding=\"windows-1252\"?>"
                               "<XMLBIBLE biblename=\"Caf\xE9\"><BIBLEBOOK bname=\"John\"><CHAPTER cnumber=\"3\">"
                               "<VERS vnumber=\"16\">\x93" "For God\x94 so loved</VERS></CHAPTER></BIBLEBOOK></XMLBIBLE>";
    const auto from_cp1252 = parse_bible_bytes(cp1252);
    CHECK(from_cp1252.name == "Caf\xC3\xA9");
    REQUIRE(from_cp1252.verses.size() == 1);
    CHECK(from_cp1252.verses[0].text == "\xE2\x80\x9C" "For God\xE2\x80\x9D so loved");

    // UTF-16 with no byte order mark: pugixml knows it by its first '<'.
    const std::u16string utf16 = u"<?xml version=\"1.0\" encoding=\"UTF-16\"?>"
                                 u"<XMLBIBLE biblename=\"Caf\u00E9\"><BIBLEBOOK bname=\"John\"><CHAPTER cnumber=\"3\">"
                                 u"<VERS vnumber=\"16\">For God so loved</VERS></CHAPTER></BIBLEBOOK></XMLBIBLE>";
    std::string utf16le;
    for (const char16_t unit : utf16) {
        utf16le.push_back(static_cast<char>(unit & 0xFF));
        utf16le.push_back(static_cast<char>(unit >> 8));
    }
    const auto from_utf16 = parse_bible_bytes(utf16le);
    CHECK(from_utf16.name == "Caf\xC3\xA9");
    REQUIRE(from_utf16.verses.size() == 1);
    CHECK(from_utf16.verses[0].text == "For God so loved");
}

TEST_CASE("A Bible file larger than any Bible is refused unread", "[parse][bible]")
{
    const seventhslide::test::TempDir tmp;
    const auto path = tmp.path / "large.xml";
    write_file(path, "<XMLBIBLE/>");
    std::filesystem::resize_file(path, seventhslide::parse::k_max_bible_file_bytes + 1);
    REQUIRE_THROWS_WITH(parse_bible_file(path), ContainsSubstring("larger than any Bible"));
}

TEST_CASE("parse_bible_file OpenSong sample matches golden", "[parse][bible]")
{
    require_bible_matches_golden("opensong_sample");
}

TEST_CASE("parse_bible_file OSIS sample matches golden", "[parse][bible]")
{
    // Container verses: word markup kept as text, notes and headings left
    // out, the work the text names, a joined verse under its first number.
    require_bible_matches_golden("osis_sample");
}

TEST_CASE("parse_bible_file OSIS milestone verses match golden", "[parse][bible]")
{
    // Milestone verses across poetry lines and paragraphs, under a namespace
    // prefix; text between verses belongs to none.
    require_bible_matches_golden("osis_milestones");
}

TEST_CASE("parse_bible_file OSIS edge cases match golden", "[parse][bible]")
{
    // Under an osisCorpus: a work prefix and a sub-verse mark, an id that is
    // not a verse's, a note's space before punctuation (ASCII and CJK), verse
    // markers in a Psalm's canonical title and in a heading, an end with no
    // verse open, a verse left open at a book's end, quotation marks given as
    // markers, a speaker, and a book with no English name.
    require_bible_matches_golden("osis_edge_cases");
}

TEST_CASE("parse_bible_file OSIS with no osisText has no verses", "[parse][bible]")
{
    const seventhslide::test::TempDir tmp;
    const auto path = tmp.path / "empty_osis.xml";
    write_file(path, "<osis><header><work><title>Lost</title></work></header></osis>");
    const auto parsed = parse_bible_file(path);
    REQUIRE(parsed.name == "Unknown Bible");
    REQUIRE(parsed.copyright.empty());
    REQUIRE(parsed.verses.empty());
}

TEST_CASE("A verse numbered twice keeps both texts under one number", "[parse][bible]")
{
    require_bible_matches_golden("duplicate_verse");
}

TEST_CASE("parse_bible_file unsupported root yields empty verses", "[parse][bible]")
{
    require_bible_matches_golden("unsupported_root");
}

TEST_CASE("parse_bible_file refuses a file nested too deep", "[parse][bible]")
{
    // The Bible reader does not recurse, but holds to the shared limit: the
    // verse is four deep, and what is in it takes it past.
    const seventhslide::test::TempDir tmp;
    const auto path = tmp.path / "deep.xml";
    const int extra = seventhslide::parse::k_max_xml_depth - 3;
    std::string xml = R"(<bible><b n="Genesis"><c n="1"><v n="1">In the beginning)";
    for (int i = 0; i < extra; ++i) {
        xml += "<x>";
    }
    for (int i = 0; i < extra; ++i) {
        xml += "</x>";
    }
    write_file(path, xml + "</v></c></b></bible>");
    REQUIRE_THROWS_AS(parse_bible_file(path), BibleXmlError);
}

TEST_CASE("A Bible file that cannot be read is reported in words for people", "[parse][bible]")
{
    // The parser's words are the log's; the operator is told what happened.
    const auto words_for = [](const std::filesystem::path& path) {
        try {
            (void)parse_bible_file(path);
        } catch (const BibleXmlError& e) {
            INFO(e.what());
            return seventhslide::util::message_for_people(e);
        }
        FAIL("no error");
        return std::string();
    };
    CHECK(words_for(fixtures_dir("bibles") / "doctype_rejected.xml")
          == "This file is not a Bible SeventhSlide can read.");

    const seventhslide::test::TempDir tmp;
    write_file(tmp.path / "damaged.xml", "<bible><b n=");
    CHECK(words_for(tmp.path / "damaged.xml") == "This file is not a Bible SeventhSlide can read.");
    CHECK(words_for(fixtures_dir("bibles") / "no_such_bible.xml") == "SeventhSlide could not open that file.");
}

TEST_CASE("resolve_bible_book aliases and prefixes", "[parse][bible]")
{
    const auto golden = load_json(fixtures_dir("bibles") / "references.expected.json");
    const auto books = golden.at("books").get<std::vector<std::string>>();

    REQUIRE(resolve_bible_book(books, "rom") == "Romans");
    REQUIRE(resolve_bible_book(books, "jn") == "John");
    REQUIRE(resolve_bible_book(books, "1cor") == "1 Corinthians");
    REQUIRE(resolve_bible_book(books, "song") == "Song of Solomon");
    REQUIRE(resolve_bible_book(books, "gen") == "Genesis");
    REQUIRE_FALSE(resolve_bible_book(books, "xyz").has_value());
    REQUIRE_FALSE(resolve_bible_book(books, "j").has_value()); // ambiguous
    // A no-break space, as a phone's keyboard may type, separates.
    REQUIRE(resolve_bible_book(books, "1\u00A0Cor") == "1 Corinthians");
}

TEST_CASE("A book's number is read as a digit, a numeral or a word", "[parse][bible]")
{
    const std::vector<std::string> books{"Isaiah", "1 John", "2 John", "3 John"};
    for (const auto* first : {"1John", "1. John", "I John", "i.john", "First John", "FIRST-John"}) {
        INFO(first);
        CHECK(resolve_bible_book(books, first) == "1 John");
    }
    CHECK(resolve_bible_book(books, "II Jn") == "2 John");
    CHECK(resolve_bible_book(books, "Iii\tJohn") == "3 John");
    CHECK(resolve_bible_book({"Second John", "Third John"}, "2 Jo") == "Second John");
    CHECK(resolve_bible_book(books, "I") == "1 John");
    // It is a word of its own: these only start as one does.
    CHECK(resolve_bible_book(books, "Is") == "Isaiah");
    for (const auto* none : {"IJohn", "I_John", "Firstjohn", "IIII John"}) {
        INFO(none);
        CHECK_FALSE(resolve_bible_book(books, none).has_value());
    }
}

TEST_CASE("suggest_bible_books prefixes and aliases", "[parse][bible]")
{
    const auto golden = load_json(fixtures_dir("bibles") / "references.expected.json");
    const auto books = golden.at("books").get<std::vector<std::string>>();

    REQUIRE(suggest_bible_books(books, "").empty());
    REQUIRE(suggest_bible_books(books, "xyz").empty());

    const auto reve = suggest_bible_books(books, "Reve");
    REQUIRE(reve.size() == 1);
    REQUIRE(reve.front() == "Revelation");

    const auto jn = suggest_bible_books(books, "jn");
    REQUIRE(std::find(jn.begin(), jn.end(), "John") != jn.end());

    const auto jo = suggest_bible_books(books, "Jo");
    REQUIRE(std::find(jo.begin(), jo.end(), "John") != jo.end());
    REQUIRE(std::find(jo.begin(), jo.end(), "Job") != jo.end());
    REQUIRE(std::find(jo.begin(), jo.end(), "Joel") != jo.end());
    REQUIRE(std::find(jo.begin(), jo.end(), "Jonah") != jo.end());
    REQUIRE(std::find(jo.begin(), jo.end(), "Joshua") != jo.end());
    REQUIRE(std::find(jo.begin(), jo.end(), "Judges") == jo.end());
}

TEST_CASE("Book names in any script resolve to their own book", "[parse][bible]")
{
    const auto book_of = [](std::string_view reference, const std::vector<std::string>& books) {
        const auto ref = parse_bible_reference(reference, books);
        return ref ? ref->book : std::string("(none)");
    };

    // Numbered books whose names differ only past ASCII are two books.
    const std::vector<std::string> russian{"Бытие",           "1 Царств",        "2 Царств",
                                           "1 Паралипоменон", "2 Паралипоменон", "Иоанна"};
    const auto chronicles = parse_bible_reference("1 Пар 1:1", russian);
    REQUIRE(chronicles.has_value());
    CHECK(chronicles->book == "1 Паралипоменон");
    CHECK(chronicles->chapter == 1);
    CHECK(chronicles->verse_start == 1);
    CHECK(book_of("2 Цар 3", russian) == "2 Царств");
    CHECK(book_of("2 Пар 1", russian) == "2 Паралипоменон");
    CHECK(book_of("Бытие 1:1", russian) == "Бытие");
    CHECK(book_of("быт 1", russian) == "Бытие");
    CHECK(book_of("ИОАННА 3:16", russian) == "Иоанна");
    CHECK(suggest_bible_books(russian, "Быт") == std::vector<std::string>{"Бытие"});
    CHECK(suggest_bible_books(russian, "1 Пар") == std::vector<std::string>{"1 Паралипоменон"});

    // Greek, in either case, a final sigma read as a sigma; a numeral sign
    // is no letter.
    const std::vector<std::string> greek{"Γένεσις", "Έξοδος", "1 Σαμουήλ", "2 Σαμουήλ", "1 Βασιλέων",
                                         "2 Βασιλέων", "Α΄ Παραλειπομένων"};
    CHECK(book_of("Γέν 1:1", greek) == "Γένεσις");
    CHECK(book_of("ΈΞΟΔΟΣ 2", greek) == "Έξοδος");
    CHECK(book_of("2 Βασ 1", greek) == "2 Βασιλέων");
    CHECK(book_of("Α Παρ 1", greek) == "Α΄ Παραλειπομένων");

    // An apostrophe however it is written.
    const std::vector<std::string> ukrainian{"Буття", "Обʼявлення"};
    CHECK(book_of("Об'явлення 1:1", ukrainian) == "Обʼявлення");

    // Chinese and Korean, which have no case.
    const std::vector<std::string> cjk{"创世记", "出埃及记", "창세기", "출애굽기"};
    CHECK(book_of("创世记 1:1", cjk) == "创世记");
    CHECK(book_of("出 3", cjk) == "出埃及记");
    CHECK(book_of("창세기 1:1", cjk) == "창세기");
    CHECK(book_of("출 3", cjk) == "출애굽기");
    CHECK(suggest_bible_books(cjk, "창") == std::vector<std::string>{"창세기"});

    // Accented Latin letters are letters, in either case.
    const std::vector<std::string> french{"Lévitique", "Ésaïe", "Éphésiens", "Sophonie"};
    CHECK(book_of("ÉSAÏE 40", french) == "Ésaïe");
    CHECK(book_of("És 40", french) == "Ésaïe");
    CHECK(book_of("éph 2", french) == "Éphésiens");
    const std::vector<std::string> polish{"Łukasza", "Łk", "Żalmy"};
    CHECK(book_of("łukasza 1", polish) == "Łukasza");
    CHECK(book_of("żal 23", polish) == "Żalmy");
    const std::vector<std::string> vietnamese{"Ê-sai", "Ê-xê-chi-ên", "Ma-thi-ơ", "Ấy"};
    CHECK(book_of("ấy 1", vietnamese) == "Ấy");
    CHECK(book_of("MA-THI-Ơ 5", vietnamese) == "Ma-thi-ơ");

    // A no-break space separates as a space does.
    CHECK(book_of("1\u00A0Пар 1:1", russian) == "1 Паралипоменон");
}

TEST_CASE("An abbreviation typed in ASCII finds an accented name by its ASCII letters", "[parse][bible]")
{
    const std::vector<std::string> spanish{"Génesis", "Éxodo", "Levítico", "Números", "Gálatas"};
    const auto gn = parse_bible_reference("Gn 1:1", spanish);
    REQUIRE(gn.has_value());
    CHECK(gn->book == "Génesis");
    CHECK(resolve_bible_book(spanish, "Nm") == "Números");
    CHECK(resolve_bible_book({"Lévitique", "Ésaïe"}, "Lv") == "Lévitique");
    CHECK(suggest_bible_books(spanish, "Gn") == std::vector<std::string>{"Génesis"});
    // A name's own letters, where they match; a prefix of two is neither.
    CHECK(resolve_bible_book(spanish, "Gál") == "Gálatas");
    CHECK_FALSE(resolve_bible_book(spanish, "G").has_value());
    // Two names whose ASCII letters alone are the same are neither.
    CHECK_FALSE(resolve_bible_book({"1 Царств", "1 Паралипоменон"}, "1").has_value());
}

TEST_CASE("Two books whose names are matched alike resolve to neither but by name", "[parse][bible]")
{
    const std::vector<std::string> books{"1 John", "1John", "Jude"};
    CHECK_FALSE(resolve_bible_book(books, "1 john").has_value());
    CHECK_FALSE(resolve_bible_book(books, "1 Jo").has_value());
    CHECK(resolve_bible_book(books, "1John") == "1John");
    CHECK(resolve_bible_book(books, " 1 John ") == "1 John");
    CHECK(resolve_bible_book(books, "Jude") == "Jude");
}

TEST_CASE("parse_bible_reference refuses numbers too large for an int", "[parse][bible]")
{
    // Typed into the search field one keystroke at a time, so these arrive
    // constantly while an operator leans on a key. They used to throw
    // std::out_of_range out of a QML call.
    const std::vector<std::string> books{"John"};
    for (const auto* input : {"John 99999999999", "John 3:99999999999",
                              "John 3:16-99999999999", "John 99999999999:1"}) {
        INFO("input=" << input);
        REQUIRE_FALSE(parse_bible_reference(input, books).has_value());
    }
    // The largest int still parses; whether it exists is the lookup's call.
    const auto max = parse_bible_reference("John 2147483647", books);
    REQUIRE(max.has_value());
    REQUIRE(max->chapter == 2147483647);
}

TEST_CASE("parse_bible_reference refuses a text longer than any reference", "[parse][bible]")
{
    const std::vector<std::string> books{"John"};
    const auto of_bytes = [](std::size_t bytes) {
        const std::string book = "John";
        const std::string verse = "3:16";
        return book + std::string(bytes - book.size() - verse.size(), ' ') + verse;
    };
    const auto longest = parse_bible_reference(of_bytes(1024), books);
    REQUIRE(longest.has_value());
    CHECK(longest->book == "John");
    CHECK(longest->verse_start == 16);
    CHECK_FALSE(parse_bible_reference(of_bytes(1025), books).has_value());
    // The spaces around it are not part of it.
    CHECK(parse_bible_reference(" " + of_bytes(1024) + " ", books).has_value());
}

TEST_CASE("parse_bible_reference matches the golden fixture", "[parse][bible]")
{
    const auto golden = load_json(fixtures_dir("bibles") / "references.expected.json");
    const auto books = golden.at("books").get<std::vector<std::string>>();

    for (const auto& c : golden.at("cases")) {
        const auto input = c.at("input").get<std::string>();
        const auto result = parse_bible_reference(input, books);
        INFO("input=" << input);
        if (c.at("result").is_null()) {
            REQUIRE_FALSE(result.has_value());
            continue;
        }
        REQUIRE(result.has_value());
        const auto& exp = c.at("result");
        REQUIRE(result->book == exp.at("book").get<std::string>());
        REQUIRE(result->chapter == exp.at("chapter").get<int>());
        if (exp.at("verse_start").is_null()) {
            REQUIRE_FALSE(result->verse_start.has_value());
            REQUIRE_FALSE(result->verse_end.has_value());
        } else {
            REQUIRE(result->verse_start == exp.at("verse_start").get<int>());
            REQUIRE(result->verse_end == exp.at("verse_end").get<int>());
        }
    }
}
