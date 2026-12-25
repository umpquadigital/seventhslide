// Chord names; see seventhslide/music/chord.hpp.

#include "seventhslide/music/chord.hpp"

#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <vector>

namespace seventhslide::music {
namespace {

/// The words and signs a chord's quality is made of, besides numbers.
constexpr std::string_view k_parts[] = {
    "maj", "Maj", "MA", "Ma", "ma", "min", "mi", "m", "M", "dim", "aug", "sus", "add", "alt",
    "omit", "no", "+", "-", "°", "ø", "Δ", "^", "(", ")", ",", "#", "b", k_sharp_sign, k_flat_sign,
};

/// The length of the longest part of a quality ``s`` has at ``at`` whose
/// rest, from ``reaches``, is all parts; 0 for none. Besides ``k_parts``, a
/// part is a run of digits (``digits`` long from ``at``), a ``/`` before a
/// digit (``6/9``), or an ``o`` before one (``o7``: an ``o`` alone would make
/// "Go" a chord).
[[nodiscard]] std::size_t part_at(std::string_view s,
                                  std::size_t at,
                                  std::size_t digits,
                                  const std::vector<bool>& reaches)
{
    const auto rest = s.substr(at);
    std::size_t best = 0;
    const auto fits = [&](std::size_t length) {
        if (length > best && reaches[at + length]) {
            best = length;
        }
    };
    if (digits > 0) {
        fits(digits);
    }
    if (rest.size() >= 2 && (rest.front() == '/' || rest.front() == 'o') && util::is_digit(rest[1])) {
        fits(1);
    }
    for (const auto part : k_parts) {
        if (rest.starts_with(part)) {
            fits(part.size());
        }
    }
    return best;
}

/// ``quality`` (see ``parse_chord``) cut into its parts, in order; nullopt
/// when it is not all parts, or when its parentheses do not pair up or it
/// has a comma outside them (``maj7(#11,13)``, but not ``G,``).
[[nodiscard]] std::optional<std::vector<std::string_view>> quality_parts(std::string_view quality)
{
    int depth = 0;
    for (const char c : quality) {
        if (c == '(') {
            ++depth;
        } else if (c == ')' && --depth < 0) {
            return std::nullopt;
        } else if (c == ',' && depth == 0) {
            return std::nullopt;
        }
    }
    if (depth != 0) {
        return std::nullopt;
    }
    // Read from the end: whether the rest from each place is all parts, so
    // a part that fits but leaves what is no part is passed over ("madd9"
    // is "m" + "add" + "9", though "ma" fits its start too).
    const std::size_t n = quality.size();
    std::vector<bool> reaches(n + 1, false);
    std::vector<std::size_t> length(n, 0);
    reaches[n] = true;
    // How many digits run from ``at``, counted on the way back.
    std::size_t digits = 0;
    for (std::size_t at = n; at-- > 0;) {
        digits = util::is_digit(quality[at]) ? digits + 1 : 0;
        length[at] = part_at(quality, at, digits, reaches);
        reaches[at] = length[at] > 0;
    }
    if (!reaches[0]) {
        return std::nullopt;
    }
    std::vector<std::string_view> parts;
    for (std::size_t at = 0; at < n; at += length[at]) {
        parts.push_back(quality.substr(at, length[at]));
    }
    return parts;
}

/// Whether ``rest``, what follows a root, starts with the number 5.
[[nodiscard]] bool starts_with_five(std::string_view rest) noexcept
{
    return rest.starts_with('5') && (rest.size() == 1 || !util::is_digit(rest[1]));
}

/// ``quality`` as shown: every ``#`` a ♯, and a ``b`` before a digit a ♭.
[[nodiscard]] std::string quality_display(std::string_view quality)
{
    std::string out;
    out.reserve(quality.size() * 3);
    for (std::size_t i = 0; i < quality.size(); ++i) {
        const char c = quality[i];
        if (c == '#') {
            out += k_sharp_sign;
        } else if (c == 'b' && i + 1 < quality.size() && util::is_digit(quality[i + 1])) {
            out += k_flat_sign;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

/// ``quality`` as it stands right after a root: the sharps and flats it starts
/// with go in parentheses with their numbers (``(#5)``, ``(b5b9)``), or they
/// would read as the root's (``F##9``, ``C#5``).
[[nodiscard]] std::string after_root(std::string_view quality)
{
    std::size_t end = 0;
    for (const auto part : quality_parts(quality).value_or(std::vector<std::string_view>{})) {
        const bool sign = part == "#" || part == "b" || part == k_sharp_sign || part == k_flat_sign;
        if (!sign && (end == 0 || !util::is_digit(part.front()))) {
            break;
        }
        end += part.size();
    }
    if (end == 0) {
        return std::string(quality);
    }
    return '(' + std::string(quality.substr(0, end)) + ')' + std::string(quality.substr(end));
}

[[nodiscard]] std::string written(const Chord& chord, std::string (*note)(Note), std::string_view quality)
{
    std::string out;
    if (chord.optional) {
        out += '(';
    }
    out += note(chord.root);
    out += after_root(quality);
    if (chord.bass) {
        out += '/';
        out += note(*chord.bass);
    }
    if (chord.optional) {
        out += ')';
    }
    return out;
}

}  // namespace

std::optional<Chord> parse_chord(std::string_view text)
{
    text = util::trim_view(text);
    Chord chord;
    if (text.size() >= 2 && text.front() == '(' && text.back() == ')') {
        chord.optional = true;
        text = util::trim_view(text.substr(1, text.size() - 2));
    }
    auto root = read_note(text);
    if (root && std::abs(root->note.accidental) > 1 && starts_with_five(text.substr(root->length))) {
        root = read_note(text, 1);
    }
    if (!root) {
        return std::nullopt;
    }
    chord.root = root->note;
    auto rest = text.substr(root->length);
    if (const auto slash = rest.rfind('/'); slash != std::string_view::npos) {
        const auto after = rest.substr(slash + 1);
        if (const auto bass = read_note(after); bass && bass->length == after.size()) {
            chord.bass = bass->note;
            rest = rest.substr(0, slash);
        }
    }
    if (!quality_parts(rest)) {
        return std::nullopt;
    }
    chord.quality = std::string(rest);
    return chord;
}

bool is_no_chord(std::string_view text) noexcept
{
    text = util::trim_view(text);
    return util::iequals(text, "N.C.") || util::iequals(text, "N.C") || util::iequals(text, "NC");
}

std::string chord_text(const Chord& chord)
{
    return written(chord, note_text, chord.quality);
}

std::string chord_display(const Chord& chord)
{
    return written(chord, note_display, quality_display(chord.quality));
}

std::string chord_label(std::string_view text)
{
    if (const auto chord = parse_chord(text)) {
        return chord_display(*chord);
    }
    return std::string(text);
}

namespace {

[[nodiscard]] bool is_minor_mark(std::string_view part) noexcept
{
    return part == "m" || part == "mi" || part == "min" || part == "-";
}

}  // namespace

std::size_t minor_mark_length(std::string_view quality)
{
    const auto read = quality_parts(quality);
    if (!read || read->empty() || !is_minor_mark(read->front())) {
        return 0;
    }
    return read->front().size();
}

ChordFamily chord_family(const Chord& chord)
{
    const auto read = quality_parts(chord.quality);
    if (!read || read->empty()) {
        return ChordFamily::Major;
    }
    const auto& parts = *read;
    const auto has = [&](std::string_view part) { return std::ranges::find(parts, part) != parts.end(); };
    const auto first = parts.front();
    const bool minor = is_minor_mark(first);
    // A minor seventh with a flat fifth is half diminished: m7b5, mi7(b5).
    bool flat_fifth = false;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        flat_fifth = flat_fifth || ((parts[i] == "b" || parts[i] == k_flat_sign) && parts[i + 1] == "5");
    }
    if (has("dim") || has("°") || has("o") || has("ø") || (minor && flat_fifth)) {
        return ChordFamily::Diminished;
    }
    if (minor) {
        return ChordFamily::Minor;
    }
    if (has("sus") || has("aug") || first == "+" || chord.quality == "5") {
        return ChordFamily::Other;
    }
    return ChordFamily::Major;
}

}  // namespace seventhslide::music
