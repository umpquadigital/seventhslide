#include <seventhslide/parse/lyrics_blocks.hpp>

#include "seventhslide/util/find.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace seventhslide::parse {
namespace {

constexpr std::string_view k_digits = "0123456789";

/// One ``---[Label]---`` header and what follows it up to the next, both as
/// written. Views into the lyrics.
struct Section {
    std::string_view label;
    std::string_view body;
};

/// The sections of ``lyrics``, in order; none when it has no header (callers
/// treat it as plain). What comes before the first header is in none.
[[nodiscard]] std::vector<Section> split_verse_headers(std::string_view lyrics)
{
    static constexpr std::string_view k_open = "---[";
    static constexpr std::string_view k_close = "]---\n";

    std::vector<Section> out;
    std::size_t pos = 0;
    std::size_t search = 0;
    // The first ']' at or after the last label searched from. Labels only
    // start further on, so each byte is searched for a ']' once.
    std::size_t bracket = 0;
    bool bracket_known = false;
    while (search < lyrics.size()) {
        const auto open = lyrics.find(k_open, search);
        if (open == std::string_view::npos) {
            break;
        }
        const auto label_start = open + k_open.size();
        // A label holds no ']', so it ends at the first ']' after it, and
        // that one must start "]---\n".
        if (!bracket_known || bracket < label_start) {
            bracket = lyrics.find(']', label_start);
            bracket_known = true;
        }
        if (bracket == std::string_view::npos) {
            break;
        }
        if (!lyrics.substr(bracket).starts_with(k_close)) {
            search = open + 1;
            continue;
        }
        if (!out.empty()) {
            out.back().body = lyrics.substr(pos, open - pos);
        }
        out.push_back({.label = lyrics.substr(label_start, bracket - label_start), .body = {}});
        pos = bracket + k_close.size();
        search = pos;
    }
    if (!out.empty()) {
        out.back().body = lyrics.substr(pos);
    }
    return out;
}

[[nodiscard]] LyricsBlocks verses_from_plain(std::string_view lyrics_text,
                                             std::string_view verse_order,
                                             bool suppress_titles)
{
    LyricsBlocks out;
    std::vector<std::string> body_verses;
    for (const auto chunk : util::split(lyrics_text, "\n\n")) {
        if (!chunk.empty()) {
            body_verses.emplace_back(chunk);
        }
    }

    // Lyrics without headers have no codes to pick: any verse token plays
    // them all, once.
    bool emitted_body = false;
    for (auto token_sv : util::split_ws(verse_order)) {
        const auto token = util::to_lower(token_sv);
        if (is_theme_code(token)) {
            continue;
        }
        if (is_title_code(token)) {
            if (suppress_titles) {
                out.verses.emplace_back();
                out.verse_codes.push_back(base_verse_code(token));
            }
        } else if (!emitted_body) {
            for (auto& v : body_verses) {
                out.verses.push_back(v);
                out.verse_codes.emplace_back();
            }
            emitted_body = true;
        }
    }
    return out;
}

/// Whether ``label`` (already trimmed) ends in a digit and a section letter, as
/// ``Verse:1a`` does.
[[nodiscard]] bool label_has_section_letter(std::string_view label)
{
    const auto n = label.size();
    return n >= 2 && util::is_alpha(label[n - 1]) && util::is_digit(label[n - 2]);
}

/// ``Verse:1a`` -> ``Verse:1``; a label without a section letter is unchanged.
[[nodiscard]] std::string strip_section_letter(std::string_view label)
{
    // ``^(.+:\d+)[a-z]$``, ignoring case.
    if (label_has_section_letter(label)) {
        const auto unlettered = label.substr(0, label.size() - 1);
        const auto at = unlettered.find_last_not_of(k_digits);
        if (at != std::string_view::npos && at > 0 && unlettered[at] == ':') {
            return std::string(unlettered);
        }
    }
    return std::string(label);
}

/// The type whose label equals ``name`` ignoring ASCII case, or null.
[[nodiscard]] const VerseType* verse_type_named(std::string_view name) noexcept
{
    for (const auto& type : k_verse_types) {
        if (util::iequals(type.name, name)) {
            return &type;
        }
    }
    return nullptr;
}

[[nodiscard]] std::vector<std::string> normalize_order_tokens(std::string_view verse_order)
{
    std::vector<std::string> out;
    for (auto token_sv : util::split_ws(verse_order)) {
        auto token = util::to_lower(token_sv);
        auto base = base_verse_code(token);
        const bool lettered = base != token;
        if (lettered && !out.empty() && out.back() == base) {
            continue;
        }
        out.push_back(std::move(base));
    }
    return out;
}

struct Block {
    std::string label;  ///< the first section's, without its letter
    std::string code;
    std::string content;
    bool lettered = false;
};

/// ``next`` after ``body`` in one verse, a forced break between them.
void join_section(std::string& body, std::string_view next)
{
    body.push_back('\n');
    body.append(model::k_forced_split);
    body.push_back('\n');
    body.append(next);
}

/// ``sections`` as verses: lettered sections of one verse that follow each
/// other become one block, their bodies split by forced breaks. Titles are
/// never joined, and with ``skip_titles`` they are dropped first.
[[nodiscard]] std::vector<Block> verse_blocks(const std::vector<Section>& sections,
                                              bool skip_titles)
{
    std::vector<Block> blocks;
    for (const auto& section : sections) {
        const auto label = util::trim_view(section.label);
        auto content = util::trim(section.body);
        auto code = label_to_code(label);
        if (skip_titles && is_title_code(code)) {
            continue;
        }
        const bool lettered = label_has_section_letter(label);
        if (!blocks.empty() && blocks.back().code == code && !is_title_code(code)
            && (lettered || blocks.back().lettered)) {
            Block& joined = blocks.back();
            join_section(joined.content, content);
            joined.lettered = true;
            continue;
        }
        blocks.push_back(
            Block{strip_section_letter(label), std::move(code), std::move(content), lettered});
    }
    return blocks;
}

[[nodiscard]] LyricsBlocks verses_from_blocks(const std::vector<Section>& sections,
                                              std::string_view verse_order,
                                              bool suppress_titles)
{
    const std::vector<Block> blocks = verse_blocks(sections, suppress_titles);

    LyricsBlocks out;
    for (const auto& token : normalize_order_tokens(verse_order)) {
        if (is_theme_code(token)) {
            continue;
        }
        if (suppress_titles && is_title_code(token)) {
            out.verses.emplace_back();
            out.verse_codes.push_back(token);
            continue;
        }
        // One token is one section, even where its verse's lettered sections
        // are apart in the lyrics: they play joined, as adjacent ones do. A
        // title in parts is one title slide too; it shows the song's title,
        // not its body.
        const Block* first = nullptr;
        std::string section;
        for (const auto& b : blocks) {
            if (b.code != token) {
                continue;
            }
            if (first == nullptr) {
                first = &b;
                section = b.content;
            } else {
                join_section(section, b.content);
            }
        }
        if (first != nullptr) {
            out.verses.push_back(std::move(section));
            out.verse_codes.push_back(first->code);
        }
    }
    return out;
}

}  // namespace

const VerseType* verse_type_for_code(char code) noexcept
{
    return util::find_by(k_verse_types, code, &VerseType::code);
}

std::string canonicalize_verse_type(std::string_view type)
{
    const auto* found = verse_type_named(util::trim_view(type));
    return found != nullptr ? std::string(found->name) : std::string();
}

int clamp_verse_number(int number) noexcept
{
    return std::clamp(number, k_min_verse_number, k_max_verse_number);
}

std::string verse_code_from_label(std::string_view type, int number)
{
    const auto* found = verse_type_named(util::trim_view(type));
    if (found == nullptr) {
        return {};
    }
    return std::string(1, found->code) + std::to_string(clamp_verse_number(number));
}

VerseLabel verse_label_from_code(std::string_view code)
{
    const auto base = util::to_lower(base_verse_code(code));
    // A code is one letter and a number (``misc`` is none).
    if (base.empty() || (base.size() > 1 && util::is_alpha(base[1]))) {
        return {};
    }
    const auto* found = verse_type_for_code(base[0]);
    if (found == nullptr) {
        return {};
    }
    // No digits is the first verse, and more than an int holds is the last.
    int number = k_min_verse_number;
    if (base.size() > 1 && util::is_digit(base[1])) {
        number = util::parse_leading_int(base.substr(1)).value_or(k_max_verse_number);
    }
    return {.type = std::string(found->name), .number = clamp_verse_number(number)};
}

std::string verse_indicator_text(std::string_view type, int number)
{
    return util::to_upper(verse_code_from_label(type, number));
}

std::string label_to_code(std::string_view label)
{
    const auto* found = verse_type_named(label.substr(0, label.find(':')));
    if (found == nullptr) {
        return "misc";
    }
    // The digits it ends in, before any section letter, else all it has.
    auto tail = util::trim_view(label);
    if (label_has_section_letter(tail)) {
        tail.remove_suffix(1);
    }
    std::string digits(tail.substr(tail.find_last_not_of(k_digits) + 1));
    if (digits.empty()) {
        digits = util::digits_in(label);
    }
    return found->code + (digits.empty() ? "1" : digits);
}

bool is_title_code(std::string_view code)
{
    // ``^t\d+[a-z]?$``
    const auto base = base_verse_code(code);
    return base.starts_with('t') && util::all_digits(std::string_view(base).substr(1));
}

bool is_theme_code(std::string_view code)
{
    // ``^th\d+$`` - distinct from title ``t1`` (second character is not a digit).
    return code.starts_with("th") && util::all_digits(code.substr(2));
}

std::string base_verse_code(std::string_view code)
{
    // ``^([a-z]+\d+)([a-z])$``
    const auto digits = std::ranges::find_if_not(code, util::is_lower);
    const auto letter = std::find_if_not(digits, code.end(), util::is_digit);
    const bool lettered = digits != code.begin() && letter != digits
        && code.end() - letter == 1 && util::is_lower(*letter);
    return std::string(lettered ? code.substr(0, code.size() - 1) : code);
}

bool same_verse_sections(std::string_view a, std::string_view b)
{
    const auto ba = base_verse_code(a);
    const auto bb = base_verse_code(b);
    // Both must be section codes (base dropped a trailing letter).
    return ba != a && bb != b && ba == bb;
}

bool is_verse_header(std::string_view line) noexcept
{
    // As split_verse_headers finds one: "---[", a label without "]", "]---".
    constexpr std::string_view open = "---[";
    constexpr std::string_view close = "]---";
    if (line.size() < open.size() + close.size() || !line.starts_with(open) || !line.ends_with(close)) {
        return false;
    }
    const auto label = line.substr(open.size(), line.size() - open.size() - close.size());
    return label.find(']') == std::string_view::npos;
}

LyricsBlocks parse_verses(std::string_view lyrics,
                          std::string_view verse_order,
                          bool suppress_titles)
{
    const auto sections = split_verse_headers(lyrics);
    if (sections.empty()) {
        return verses_from_plain(lyrics, verse_order, suppress_titles);
    }
    return verses_from_blocks(sections, verse_order, suppress_titles);
}

std::vector<LabelledVerse> labelled_verses(std::string_view lyrics)
{
    std::vector<LabelledVerse> out;
    const auto sections = split_verse_headers(lyrics);
    if (sections.empty()) {
        // Blank-line blocks; any run of blank lines is one break.
        for (const auto part : util::split(lyrics, "\n\n")) {
            if (auto chunk = util::trim(part); !chunk.empty()) {
                out.push_back(LabelledVerse{"Verse:" + std::to_string(out.size() + 1),
                                            std::move(chunk)});
            }
        }
        return out;
    }
    for (auto& b : verse_blocks(sections, false)) {
        out.push_back(LabelledVerse{std::move(b.label), std::move(b.content)});
    }
    return out;
}

std::string join_labelled_verses(const std::vector<LabelledVerse>& verses)
{
    std::string out;
    for (std::size_t i = 0; i < verses.size(); ++i) {
        if (i > 0) {
            out.push_back('\n');
        }
        out += "---[";
        out += verses[i].label;
        out += "]---\n";
        out += verses[i].content;
        out.push_back('\n');
    }
    return out;
}

bool has_verse_order(std::string_view verse_order)
{
    return std::ranges::any_of(util::split_ws(verse_order), [](std::string_view token) {
        return !is_theme_code(util::to_lower(token));
    });
}

std::optional<std::string> validate_verse_order(std::string_view verse_order,
                                                std::string_view lyrics)
{
    const auto sections = split_verse_headers(lyrics);
    if (sections.empty()) {
        // Plain / OpenSong lyrics have no ---[Label]--- headers to check against.
        return std::nullopt;
    }
    std::set<std::string> codes;
    for (const auto& section : sections) {
        codes.insert(label_to_code(util::trim_view(section.label)));
    }
    std::vector<std::string> missing;
    for (auto token_sv : util::split_ws(verse_order)) {
        const auto token = util::to_lower(token_sv);
        // ``v1a`` asks for ``v1``: the codes have no section letters.
        if (!is_title_code(token) && !is_theme_code(token)
            && !codes.contains(base_verse_code(token))) {
            missing.push_back(token);
        }
    }
    if (missing.empty()) {
        return std::nullopt;
    }
    return "Invalid codes: " + util::join(missing, ", ") + "\nValid codes: " + util::join(codes, ", ");
}

std::optional<std::string> validate_no_blank_lines_in_verse(std::string_view lyrics)
{
    for (const auto& section : split_verse_headers(lyrics)) {
        // Trimmed, a body starts and ends with words, so a blank line in it is
        // in the middle. An empty body is one blank line to split.
        const auto words = util::trim_view(section.body);
        const bool blank_within =
            !words.empty() && std::ranges::any_of(util::split(words, "\n"), [](std::string_view line) {
                return util::trim_view(line).empty();
            });
        if (blank_within) {
            return "\"" + std::string(section.label)
                + "\" contains a blank line in the middle of the verse. "
                  "Blank lines are only allowed between verses, not within "
                  "them.";
        }
    }
    return std::nullopt;
}

namespace {

/// The digits after ``label``'s first ``:`` that has any, as a number (one too
/// large for an int is past every verse's); nullopt when no ``:`` is followed
/// by a digit.
[[nodiscard]] std::optional<int> first_colon_number(std::string_view label)
{
    for (std::size_t i = 0; i + 1 < label.size(); ++i) {
        if (label[i] == ':' && util::is_digit(label[i + 1])) {
            return util::parse_leading_int(label.substr(i + 1)).value_or(k_max_verse_number + 1);
        }
    }
    return std::nullopt;
}

/// Where the last ``:<digits>`` that has something before it starts, and
/// where its digits end; nullopt when there is none.
[[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> last_colon_digits(
    std::string_view label)
{
    for (std::size_t i = label.size(); i-- > 1;) {
        if (label[i] == ':' && i + 1 < label.size() && util::is_digit(label[i + 1])) {
            std::size_t end = i + 1;
            while (end < label.size() && util::is_digit(label[end])) {
                ++end;
            }
            return std::pair{i, end};
        }
    }
    return std::nullopt;
}

/// ``label`` lowered and cut after its verse number: ``Verse:2a`` -> ``verse:2``.
[[nodiscard]] std::string verse_identity(std::string_view label)
{
    const auto lower = util::to_lower(label);
    const auto at = last_colon_digits(lower);
    return at ? lower.substr(0, at->second) : lower;
}

} // namespace

std::string verse_display_name(std::string_view label)
{
    const auto at = last_colon_digits(label);
    if (!at) {
        return std::string(label);
    }
    std::string out(label.substr(0, at->first));
    out += ' ';
    out += label.substr(at->first + 1, at->second - at->first - 1);
    return out;
}

std::string_view editor_verse_type(std::string_view label)
{
    static_assert(k_verse_types.front().code == 'v', "an unnamed type reads as Verse");
    const auto* type = verse_type_named(label.substr(0, label.find(':')));
    return type != nullptr && type->code != 't' ? type->name : k_verse_types.front().name;
}

int verse_number(std::string_view label)
{
    return clamp_verse_number(first_colon_number(label).value_or(k_min_verse_number));
}

std::string make_verse_label(std::string_view type, int number)
{
    std::string out = type.empty() ? std::string(k_verse_types.front().name) : std::string(type);
    out += ':';
    out += std::to_string(clamp_verse_number(number));
    return out;
}

int find_verse_label(const std::vector<std::string>& labels,
                     std::string_view type,
                     int number,
                     int except)
{
    const auto want = util::to_lower(type) + ':' + std::to_string(number);
    for (std::size_t i = 0; i < labels.size(); ++i) {
        if (static_cast<int>(i) != except && verse_identity(labels[i]) == want) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int next_free_verse_number(const std::vector<std::string>& labels,
                           std::string_view type,
                           int preferred,
                           int except)
{
    const auto prefix = util::to_lower(type) + ':';
    std::array<bool, k_max_verse_number + 1> taken{};
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const auto lower = util::to_lower(labels[i]);
        if (static_cast<int>(i) == except || !lower.starts_with(prefix)) {
            continue;
        }
        if (const auto n = first_colon_number(lower); n && *n <= k_max_verse_number) {
            taken[static_cast<std::size_t>(*n)] = true;
        }
    }
    // From ``preferred`` up, then from 1.
    const int from = clamp_verse_number(preferred);
    for (int i = 0; i < k_max_verse_number; ++i) {
        const int number = (from - 1 + i) % k_max_verse_number + 1;
        if (!taken[static_cast<std::size_t>(number)]) {
            return number;
        }
    }
    return -1;
}

std::string number_titles(std::string_view verse_order)
{
    std::string out;
    std::string before;  // the base code of the token before
    int titles = 0;
    for (const auto token : util::split_ws(verse_order)) {
        const auto code = util::to_lower(token);
        auto base = base_verse_code(code);
        if (!out.empty()) {
            out.push_back(' ');
        }
        if (is_title_code(code)) {
            const bool next_part = base != code && base == before;
            if (!next_part) {
                ++titles;
            }
            out.push_back(token.front());
            out += std::to_string(titles);
            out += token.substr(base.size());
        } else {
            out += token;
        }
        before = std::move(base);
    }
    return out;
}

std::vector<std::string> verse_order_tokens(std::string_view order)
{
    std::vector<std::string> out;
    for (const auto token : util::split_ws(order)) {
        out.push_back(util::to_upper(token));
    }
    return out;
}

}  // namespace seventhslide::parse
