#include <seventhslide/parse/bible.hpp>

#include "bible_readers.hpp"
#include "xml_text_internal.hpp"

#include <seventhslide/parse/xml_safe.hpp>
#include <seventhslide/util/read_file.hpp>
#include <seventhslide/util/strings.hpp>
#include <seventhslide/util/text_encoding.hpp>

#include <pugixml.hpp>

#include <algorithm>
#include <map>
#include <regex>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace seventhslide::parse {
namespace {

[[nodiscard]] int attr_int(pugi::xml_node node, const char* attr)
{
    return util::parse_leading_int(node.attribute(attr).value()).value_or(0);
}

/// A book's name: its own, else the name of the book its number names
/// (Zefania's ``bnumber``), else "Book" and its number or its place in the
/// file, so no two books are read as one.
[[nodiscard]] std::string book_name(pugi::xml_node book, const char* name_attr, const char* number_attr, int place)
{
    if (const std::string_view name = book.attribute(name_attr).value(); !name.empty()) {
        return std::string(name);
    }
    const int number = number_attr != nullptr ? attr_int(book, number_attr) : 0;
    if (const auto canonical = canonical_book_name(number)) {
        return std::string(*canonical);
    }
    return "Book " + std::to_string(number > 0 ? number : place);
}

/// A verse's text, markup and all (``<STYLE>``, Strong's numbers in
/// ``<gr>``), without its notes and cross references; a line break is a
/// space.
[[nodiscard]] std::string verse_text(pugi::xml_node verse)
{
    return tidy_verse_text(xml_text(verse, {"NOTE", "XREF"}, {"BR"}, std::string_view(&k_gap, 1)));
}

[[nodiscard]] std::vector<model::BibleVerse> parse_bible_books(
    pugi::xml_node root,
    std::string_view book_tag,
    std::string_view chap_tag,
    std::string_view verse_tag,
    const char* book_attr,
    const char* book_number_attr,
    const char* chap_attr,
    const char* verse_attr)
{
    std::vector<model::BibleVerse> verses;
    // The library holds one row per verse. A source that numbers a verse twice
    // (one real Tyndale file has two 1 Corinthians 10:29) keeps both texts, in
    // reading order, under that number rather than dropping one.
    std::map<std::tuple<std::string, int, int>, std::size_t> seen;
    int place = 0;
    for (pugi::xml_node b_node = root.first_child(); b_node;
         b_node = b_node.next_sibling()) {
        if (b_node.type() != pugi::node_element
            || xml_local_name(b_node.name()) != book_tag) {
            continue;
        }
        const std::string b_name = book_name(b_node, book_attr, book_number_attr, ++place);
        for (pugi::xml_node c_node = b_node.first_child(); c_node;
             c_node = c_node.next_sibling()) {
            if (c_node.type() != pugi::node_element
                || xml_local_name(c_node.name()) != chap_tag) {
                continue;
            }
            const int c_num = attr_int(c_node, chap_attr);
            for (pugi::xml_node v_node = c_node.first_child(); v_node;
                 v_node = v_node.next_sibling()) {
                if (v_node.type() != pugi::node_element
                    || xml_local_name(v_node.name()) != verse_tag) {
                    continue;
                }
                const int v_num = attr_int(v_node, verse_attr);
                auto text = verse_text(v_node);
                if (text.empty()) {
                    continue;
                }
                const auto [it, added] =
                    seen.try_emplace({b_name, c_num, v_num}, verses.size());
                if (!added) {
                    verses[it->second].text += ' ';
                    verses[it->second].text += text;
                    continue;
                }
                model::BibleVerse row;
                row.book = b_name;
                row.chapter = c_num;
                row.verse_num = v_num;
                row.text = std::move(text);
                verses.push_back(std::move(row));
            }
        }
    }
    return verses;
}

[[nodiscard]] bool is_osis_root(pugi::xml_node root)
{
    return xml_local_name(root.name()) == "osis";
}

[[nodiscard]] ParsedBible parse_document(pugi::xml_document& doc)
{
    const auto root = doc.document_element();
    if (!root) {
        throw BibleXmlError("Failed to parse XML: empty document");
    }

    if (is_osis_root(root)) {
        return read_osis(root);
    }

    ParsedBible out;
    const char* biblename = root.attribute("biblename").value();
    const char* name_attr = root.attribute("name").value();
    if (biblename && *biblename) {
        out.name = biblename;
    } else if (name_attr && *name_attr) {
        out.name = name_attr;
    } else {
        out.name = "Unknown Bible";
    }
    const char* copy = root.attribute("copyright").value();
    out.copyright = copy ? copy : "";

    const auto tag = util::to_upper(xml_local_name(root.name()));
    const auto tag_lower = util::to_lower(xml_local_name(root.name()));
    if (tag == "XMLBIBLE") {
        out.verses = parse_bible_books(root, "BIBLEBOOK", "CHAPTER", "VERS",
                                       "bname", "bnumber", "cnumber", "vnumber");
    } else if (tag_lower == "bible") {
        out.verses =
            parse_bible_books(root, "b", "c", "v", "n", nullptr, "n", "n");
    } else {
        out.verses.clear();
    }
    return out;
}

/// Whether ``data`` is UTF-16 or UTF-32: it starts with their byte order
/// mark, or with a NUL in its first character.
[[nodiscard]] bool is_wide_text(std::string_view data) noexcept
{
    return data.starts_with("\xFE\xFF") || data.starts_with("\xFF\xFE")
           || (data.size() >= 2 && (data[0] == '\0' || data[1] == '\0'));
}

[[nodiscard]] ParsedBible parse_bytes(std::string_view data)
{
    reject_doctype<BibleXmlError>(data);
    // UTF-16 and UTF-32 pugixml reads by their byte order mark, or by the NUL
    // beside the first '<'; it reads UTF-8 as it is, or as its XML
    // declaration says. Other bytes that are not UTF-8 are read as song files
    // are (``util::decode_text``: Windows-1252).
    std::string decoded;
    auto encoding = pugi::encoding_auto;
    if (!is_wide_text(data) && !util::is_valid_utf8(data)) {
        decoded = util::decode_text(data);
        data = decoded;
        encoding = pugi::encoding_utf8;
    }
    pugi::xml_document doc;
    // Words are marked up (OSIS's ``<w>In</w> <w>the</w>``, Zefania's
    // ``<gr>``), so the spaces between elements are text too.
    const auto result =
        doc.load_buffer(data.data(), data.size(), pugi::parse_default | pugi::parse_ws_pcdata, encoding);
    if (!result) {
        throw BibleXmlError(std::string("Failed to parse XML: ") + result.description());
    }
    reject_deep_nesting<BibleXmlError>(doc);
    return parse_document(doc);
}

const std::unordered_map<std::string_view, std::string_view> k_book_aliases{
    {"gn", "genesis"},       {"gen", "genesis"},
    {"ex", "exodus"},        {"exod", "exodus"},   {"exo", "exodus"},
    {"lv", "leviticus"},     {"nm", "numbers"},    {"nb", "numbers"},
    {"dt", "deuteronomy"},
    {"jdg", "judges"},       {"jgs", "judges"},    {"jsh", "joshua"},
    {"ps", "psalms"},        {"psa", "psalms"},    {"pss", "psalms"},
    {"pslm", "psalms"},      {"psalm", "psalms"},
    {"pr", "proverbs"},      {"prv", "proverbs"},
    {"sg", "songofsolomon"}, {"song", "songofsolomon"},
    {"sos", "songofsolomon"}, {"songofsongs", "songofsolomon"},
    {"canticles", "songofsolomon"},
    {"is", "isaiah"},        {"isa", "isaiah"},
    {"jr", "jeremiah"},      {"jer", "jeremiah"},
    {"ezk", "ezekiel"},      {"ezek", "ezekiel"},  {"dn", "daniel"},
    {"mt", "matthew"},       {"matt", "matthew"},
    {"mk", "mark"},          {"mrk", "mark"},      {"mr", "mark"},
    {"lk", "luke"},          {"luk", "luke"},
    {"jn", "john"},          {"jhn", "john"},
    {"rm", "romans"},
    {"phil", "philippians"}, {"php", "philippians"}, {"pp", "philippians"},
    {"phm", "philemon"},     {"phlm", "philemon"}, {"philem", "philemon"},
    {"jas", "james"},        {"jm", "james"},
    {"rev", "revelation"},   {"rv", "revelation"}, {"apoc", "revelation"},
    {"1jn", "1john"},        {"2jn", "2john"},     {"3jn", "3john"},
    {"1kgs", "1kings"},      {"2kgs", "2kings"},
    {"1chr", "1chronicles"}, {"2chr", "2chronicles"},
    {"1sm", "1samuel"},      {"2sm", "2samuel"},
};

const std::unordered_map<std::string_view, std::string_view> k_ordinal_words{
    {"i", "1"}, {"ii", "2"}, {"iii", "3"},
    {"first", "1"}, {"second", "2"}, {"third", "3"},
};

// Leading book ordinal.
const std::regex k_book_num_prefix_re(
    R"(^\s*([1-3]|i{1,3}|first|second|third)\b[\s.]*)",
    std::regex::icase | std::regex::ECMAScript);

/// ``cp`` in lower case, for the cased scripts Bibles name their books in:
/// Latin (Latin-1, Extended-A, Extended-B's regular pairs such as Vietnamese
/// Ơ and Ư, pinyin's carons and Romanian Ș and Ț, Extended Additional),
/// Greek (not polytonic), Cyrillic and Armenian. A final sigma is a sigma.
/// Any other code point, such as Extended-B's letters whose lower case is
/// elsewhere (Ɓ, Ɛ), is itself.
[[nodiscard]] constexpr char32_t lower_letter(char32_t cp) noexcept
{
    const auto in = [cp](char32_t first, char32_t last) { return cp >= first && cp <= last; };
    if ((in(0x00C0, 0x00DE) && cp != 0x00D7) || (in(0x0391, 0x03AB) && cp != 0x03A2) || in(0x0410, 0x042F)) {
        return cp + 0x20;
    }
    if (in(0x0400, 0x040F)) {
        return cp + 0x50;
    }
    if (in(0x0531, 0x0556)) {
        return cp + 0x30;
    }
    // Pairs with the capital first, on an even code point...
    if (in(0x0100, 0x012F) || in(0x0132, 0x0137) || in(0x014A, 0x0177) || in(0x01A0, 0x01A5)
        || in(0x0198, 0x0199) || in(0x01DE, 0x01EF) || in(0x01F4, 0x01F5) || in(0x01F8, 0x021F) || in(0x0222, 0x0233) || in(0x0460, 0x0481)
        || in(0x048A, 0x04BF) || in(0x04D0, 0x052F) || in(0x1E00, 0x1E95) || in(0x1EA0, 0x1EFF)) {
        return cp | 1U;
    }
    // ... or on an odd one.
    if (in(0x0139, 0x0148) || in(0x0179, 0x017E) || in(0x0191, 0x0192) || in(0x01AF, 0x01B0) || in(0x01B3, 0x01B6)
        || in(0x01CD, 0x01DC) || in(0x04C1, 0x04CE)) {
        return cp + (cp & 1U);
    }
    switch (cp) {
    case 0x0130:  // İ
        return U'i';
    case 0x0178:  // Ÿ
        return 0x00FF;
    case 0x0386:  // Ά
        return 0x03AC;
    case 0x0388:  // Έ Ή Ί
    case 0x0389:
    case 0x038A:
        return cp + 0x25;
    case 0x038C:  // Ό
        return 0x03CC;
    case 0x038E:  // Ύ Ώ
    case 0x038F:
        return cp + 0x3F;
    case 0x03C2:  // ς
        return 0x03C3;
    case 0x04C0:  // Ӏ
        return 0x04CF;
    case 0x1E9E:  // ẞ
        return 0x00DF;
    default:
        return cp;
    }
}

/// A space, a punctuation mark or a sign written as one past ASCII: Latin-1's
/// (a no-break space, guillemets, and its signs: ª, º and µ too), the
/// modifier primes and apostrophe (Ukrainian's ʼ), Greek's numeral signs,
/// spacing accents and punctuation, Armenian's apostrophe and punctuation,
/// Hebrew's maqaf and geresh, the General Punctuation block's (thin and
/// zero-width spaces, dashes, curly quotes), the ideographic space, comma,
/// full stop and middle dot, the full-width and half-width forms of ASCII's
/// punctuation, and the byte order mark.
[[nodiscard]] constexpr bool is_wide_mark(char32_t cp) noexcept
{
    constexpr std::pair<char32_t, char32_t> k_marks[] = {
        {0x0080, 0x00BF}, {0x02B9, 0x02BC}, {0x0374, 0x0375}, {0x037E, 0x037E}, {0x0384, 0x0385},
        {0x0387, 0x0387}, {0x055A, 0x055F}, {0x0589, 0x0589}, {0x05BE, 0x05BE}, {0x05F3, 0x05F4},
        {0x2000, 0x206F}, {0x3000, 0x3002}, {0x30FB, 0x30FB}, {0xFEFF, 0xFEFF}, {0xFF01, 0xFF0F},
        {0xFF1A, 0xFF20}, {0xFF3B, 0xFF40}, {0xFF5B, 0xFF65},
    };
    return std::ranges::any_of(k_marks, [cp](const auto& r) { return cp >= r.first && cp <= r.second; });
}

/// A book's name as it is matched: the characters it is written with, in
/// lower case (``lower_letter``). ASCII keeps only its letters and digits;
/// past ASCII, only marks (``is_wide_mark``) and what is not UTF-8 are left
/// out, so "1 Паралипоменон" and "1 Царств" stay two books. Text is
/// compared as it is composed: a name written with combining accents
/// matches only one typed the same way.
[[nodiscard]] std::string fold_book(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    char32_t cp = 0;
    for (std::size_t i = 0; i < s.size();) {
        const auto len = util::utf8_char(s.substr(i), cp);
        if (len == 0) {
            ++i;
            continue;
        }
        i += len;
        if (cp < 0x80) {
            const auto c = static_cast<char>(cp);
            if (util::is_alnum(c)) {
                out.push_back(util::to_lower(c));
            }
        } else if (!is_wide_mark(cp)) {
            util::append_utf8(out, lower_letter(cp));
        }
    }
    return out;
}

/// How a name is reduced to what it is matched by.
using Fold = std::string (*)(std::string_view);

/// ``s_in`` as it is matched: its leading ordinal as a digit ("First",
/// "II"), then folded by ``fold``.
[[nodiscard]] std::string normalize_book(std::string_view s_in, Fold fold)
{
    std::string s = util::trim(s_in);
    std::smatch m;
    if (std::regex_search(s, m, k_book_num_prefix_re) && m.position() == 0) {
        const auto raw = util::to_lower(m[1].str());
        std::string num;
        if (auto it = k_ordinal_words.find(raw); it != k_ordinal_words.end()) {
            num = std::string(it->second);
        } else {
            num = raw; // already 1/2/3
        }
        s = num + " " + s.substr(static_cast<std::size_t>(m.length()));
    }
    return fold(s);
}

// Trailing chapter:verse[-verse] (en-dash normalized to '-' before match).
const std::regex k_ref_cv_re(
    R"((\d+)\s*[:.]\s*(\d+)(?:\s*-\s*(\d+))?\s*$)",
    std::regex::ECMAScript);
const std::regex k_ref_c_re(R"((\d+)\s*$)", std::regex::ECMAScript);

[[nodiscard]] std::string normalize_ref_dashes(std::string s)
{
    // UTF-8 en-dash U+2013 -> ASCII hyphen (std::regex is byte-oriented).
    for (;;) {
        const auto pos = s.find("\xE2\x80\x93");
        if (pos == std::string::npos) {
            break;
        }
        s.replace(pos, 3, "-");
    }
    return s;
}

/// ``token``'s book among ``books``, by their names as ``fold`` keeps them:
/// exact, then through the alias table, then by a unique prefix. A name two
/// books are folded to names neither.
[[nodiscard]] std::optional<std::string> resolve_folded(const std::vector<std::string>& books,
                                                        std::string_view token,
                                                        Fold fold)
{
    // Each normalized name and its book; none when two books share it.
    std::unordered_map<std::string, std::optional<std::string>> norm_map;
    for (const auto& book : books) {
        auto n = normalize_book(book, fold);
        if (n.empty()) {
            continue;
        }
        const auto [it, added] = norm_map.try_emplace(std::move(n), book);
        if (!added && it->second != book) {
            it->second.reset();
        }
    }
    const auto t = normalize_book(token, fold);
    if (t.empty()) {
        return std::nullopt;
    }
    if (auto it = norm_map.find(t); it != norm_map.end()) {
        return it->second;
    }

    std::optional<std::string> alias;
    if (auto ait = k_book_aliases.find(t); ait != k_book_aliases.end()) {
        alias = std::string(ait->second);
        if (auto it = norm_map.find(*alias); it != norm_map.end()) {
            return it->second;
        }
    }

    auto unique_prefix = [&](std::string_view target) -> std::optional<std::string> {
        std::optional<std::string> hit;
        for (const auto& [n, book] : norm_map) {
            if (n.size() >= target.size()
                && n.compare(0, target.size(), target) == 0) {
                if (hit || !book) {
                    return std::nullopt;
                }
                hit = book;
            }
        }
        return hit;
    };

    const std::vector<std::string_view> targets =
        alias ? std::vector<std::string_view>{t, *alias}
              : std::vector<std::string_view>{t};
    for (auto target : targets) {
        if (auto hit = unique_prefix(target)) {
            return hit;
        }
    }
    return std::nullopt;
}

/// The books whose names, as ``fold`` keeps them, or aliases start with
/// ``token``'s, in ``books``' order; one of each folded name.
[[nodiscard]] std::vector<std::string> suggest_folded(const std::vector<std::string>& books,
                                                      std::string_view token,
                                                      Fold fold)
{
    std::vector<std::string> out;
    const auto t = normalize_book(token, fold);
    if (t.empty()) {
        return out;
    }

    auto starts_with = [](std::string_view s, std::string_view pfx) {
        return s.size() >= pfx.size() && s.compare(0, pfx.size(), pfx) == 0;
    };

    std::unordered_set<std::string> seen;
    for (const auto& book : books) {
        const auto n = normalize_book(book, fold);
        if (n.empty() || seen.count(n)) {
            continue;
        }
        bool match = starts_with(n, t);
        if (!match) {
            for (const auto& [alias, target] : k_book_aliases) {
                if (target != n) {
                    continue;
                }
                if (starts_with(alias, t)) {
                    match = true;
                    break;
                }
            }
        }
        if (!match) {
            continue;
        }
        seen.insert(n);
        out.push_back(book);
    }
    return out;
}

/// ``token`` is all ASCII.
[[nodiscard]] bool is_ascii(std::string_view token) noexcept
{
    return std::ranges::all_of(token, [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

}  // namespace

std::optional<std::string> resolve_bible_book(const std::vector<std::string>& books,
                                              std::string_view token)
{
    if (token.empty() || books.empty()) {
        return std::nullopt;
    }
    // A book's own name is that book, whichever others are matched alike.
    if (const auto it = std::find(books.begin(), books.end(), util::trim_view(token)); it != books.end()) {
        return *it;
    }
    if (auto hit = resolve_folded(books, token, fold_book)) {
        return hit;
    }
    // Typed in ASCII, a token also matches the names' ASCII letters and
    // digits alone, as abbreviations of accented names are written ("Gn" for
    // "Génesis", "Lv" for "Lévitique").
    return is_ascii(token) ? resolve_folded(books, token, util::fold_alnum) : std::nullopt;
}

std::vector<std::string> suggest_bible_books(const std::vector<std::string>& books,
                                             std::string_view token)
{
    if (token.empty() || books.empty()) {
        return {};
    }
    auto out = suggest_folded(books, token, fold_book);
    // As resolve_bible_book matches a token typed in ASCII.
    if (out.empty() && is_ascii(token)) {
        out = suggest_folded(books, token, util::fold_alnum);
    }
    return out;
}

std::optional<model::BibleRef> parse_bible_reference(
    std::string_view reference,
    const std::vector<std::string>& books)
{
    const std::string ref = normalize_ref_dashes(util::trim(reference));
    if (ref.empty()) {
        return std::nullopt;
    }

    std::optional<int> verse_start;
    std::optional<int> verse_end;
    int chapter = 0;
    std::string book_part;

    // The groups are digit runs of any length; a number too large for an int
    // cannot name a chapter or verse, so the reference simply does not resolve.
    std::smatch m;
    if (std::regex_search(ref, m, k_ref_cv_re)) {
        const auto c = util::parse_leading_int(m[1].str());
        const auto vs = util::parse_leading_int(m[2].str());
        const auto ve = m[3].matched ? util::parse_leading_int(m[3].str()) : vs;
        if (!c || !vs || !ve) {
            return std::nullopt;
        }
        chapter = *c;
        verse_start = *vs;
        verse_end = *ve;
        book_part = ref.substr(0, static_cast<std::size_t>(m.position()));
    } else if (std::regex_search(ref, m, k_ref_c_re)) {
        const auto c = util::parse_leading_int(m[1].str());
        if (!c) {
            return std::nullopt;
        }
        chapter = *c;
        book_part = ref.substr(0, static_cast<std::size_t>(m.position()));
    } else {
        return std::nullopt;
    }

    auto book = resolve_bible_book(books, book_part);
    if (!book || chapter < 1) {
        return std::nullopt;
    }
    if (verse_start && verse_end && *verse_end < *verse_start) {
        std::swap(*verse_start, *verse_end);
    }

    model::BibleRef out;
    out.book = std::move(*book);
    out.chapter = chapter;
    out.verse_start = verse_start;
    out.verse_end = verse_end;
    return out;
}

ParsedBible parse_bible_file(const std::filesystem::path& path)
{
    std::error_code size_error;
    if (const auto size = std::filesystem::file_size(path, size_error);
        !size_error && size > k_max_bible_file_bytes) {
        throw BibleXmlError("Failed to read the file: it is larger than any Bible");
    }
    const auto bytes = util::read_file(path, k_max_bible_file_bytes);
    if (!bytes) {
        throw BibleXmlError("cannot open file", "SeventhSlide could not open that file.");
    }
    return parse_bible_bytes(*bytes);
}

ParsedBible parse_bible_bytes(std::string_view data)
{
    return with_xml_errors<BibleXmlError>([&] { return parse_bytes(data); });
}

}  // namespace seventhslide::parse
