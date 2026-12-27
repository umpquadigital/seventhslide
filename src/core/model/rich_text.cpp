// Rich text: the inline markup's grammar. Reading and writing the tags
// (``<b>``, ``<size=NN>``, ``<p=...>``...) and their entities, line formats,
// and the plain text of runs. Song-file import is rich_text_import.cpp, and
// the editor's operations on runs (re-fitting them after typing, styling a
// range, loading and saving an editor document) are rich_text_edit.cpp.

#include <seventhslide/model/rich_text.hpp>

#include "rich_text_internal.hpp"

#include <seventhslide/util/numbers.hpp>
#include <seventhslide/util/strings.hpp>

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::model {
namespace {

// Each matcher is given one tag, from its '<' to its first '>'.

/// ``<color=#RGB>`` / ``#RRGGBB`` / ``#RGBA`` / ``#RRGGBBAA``.
[[nodiscard]] std::optional<std::string> match_color_open(std::string_view raw_tag)
{
    constexpr std::string_view open = "<color=#";
    if (!util::starts_with_ci(raw_tag, open)) {
        return std::nullopt;
    }
    const auto digits = raw_tag.substr(open.size(), raw_tag.size() - open.size() - 1);
    const auto count = digits.size();
    if ((count != 3 && count != 4 && count != 6 && count != 8)
        || !std::ranges::all_of(digits, util::is_hex_digit)) {
        return std::nullopt;
    }
    return "#" + util::to_lower(digits);
}

/// ``<name=NN>`` with NN = 1-3 digits; ``open`` is ``"<name="``. ``size`` is a
/// percent of the surrounding font size, ``rise`` of the box's, and ``gap`` of
/// the run's own.
[[nodiscard]] std::optional<int> match_number_open(std::string_view raw_tag,
                                                   std::string_view open)
{
    if (!util::starts_with_ci(raw_tag, open)) {
        return std::nullopt;
    }
    const auto digits = raw_tag.substr(open.size(), raw_tag.size() - open.size() - 1);
    if (digits.size() > 3 || !std::ranges::all_of(digits, util::is_digit)) {
        return std::nullopt;
    }
    return util::parse_leading_int(digits);
}

/// ``<font=Name>`` - 1-64 chars, no ``<>&``. Quotes around the name are optional.
[[nodiscard]] std::optional<std::string> match_font_open(std::string_view raw_tag)
{
    constexpr std::string_view open = "<font=";
    if (!util::starts_with_ci(raw_tag, open)) {
        return std::nullopt;
    }
    auto name = util::trim_view(raw_tag.substr(open.size(), raw_tag.size() - open.size() - 1));
    if (name.size() >= 2
        && ((name.front() == '"' && name.back() == '"')
            || (name.front() == '\'' && name.back() == '\''))) {
        name = util::trim_view(name.substr(1, name.size() - 2));
    }
    if (name.empty() || name.size() > 64 || name.find_first_of("<&") != std::string_view::npos) {
        return std::nullopt;
    }
    return std::string(name);
}

struct StyleState {
    /// The tags open here by name, the innermost last.
    std::map<std::string, std::vector<MarkupTag>, std::less<>> open;

    /// A closer with nothing open changes nothing.
    void take(const MarkupTag& tag)
    {
        auto& same = open[tag.name];
        if (!tag.close) {
            same.push_back(tag);
        } else if (!same.empty()) {
            same.pop_back();
        }
    }

    [[nodiscard]] const MarkupTag* innermost(std::string_view name) const
    {
        const auto it = open.find(name);
        return it != open.end() && !it->second.empty() ? &it->second.back() : nullptr;
    }

    [[nodiscard]] TextStyle current() const
    {
        TextStyle s;
        s.bold = innermost("b") != nullptr;
        s.italic = innermost("i") != nullptr;
        s.underline = innermost("u") != nullptr;
        if (const auto* size = innermost("size")) {
            s.size_pct = clamp_size_pct(size->number);
        }
        if (const auto* color = innermost("color")) {
            s.color = color->value;
        }
        if (const auto* font = innermost("font")) {
            s.font_family = font->value;
        }
        if (const auto* gap = innermost("gap")) {
            s.margin_right_pct = std::clamp(gap->number, 0, k_max_gap_pct);
            s.margin_for_space = true;
        }
        const auto* rise = innermost("rise");
        if (rise != nullptr && clamp_rise_pct(rise->number) > 0) {
            s.baseline_rise_pct = clamp_rise_pct(rise->number);
        } else if (innermost("super") != nullptr) {
            s.baseline_rise_pct = k_super_rise_pct;
        }
        return s;
    }
};

/// Wrap one span in canonical tags (color -> font -> size -> super/rise -> gap -> b -> i -> u).
/// Verbose but stable for parse<->format span equality; storage may keep
/// editor-authored nesting.
void append_wrapped_span(std::string& out, const TextSpan& span)
{
    if (span.text.empty()) {
        return;
    }
    const TextStyle& style = span.style;
    std::string closing;
    const auto wrap = [&](const std::string& open, std::string_view close) {
        out += open;
        closing.insert(0, close);
    };
    if (const std::string color = canonical_color_tag(style.color); !color.empty()) {
        wrap("<color=" + color + ">", "</color>");
    }
    if (!style.font_family.empty()) {
        wrap("<font=" + style.font_family + ">", "</font>");
    }
    if (style.size_pct != 100) {
        wrap("<size=" + std::to_string(style.size_pct) + ">", "</size>");
    }
    if (style.baseline_rise_pct == k_super_rise_pct) {
        wrap("<super>", "</super>");
    } else if (style.baseline_rise_pct != 0) {
        wrap("<rise=" + std::to_string(style.baseline_rise_pct) + ">", "</rise>");
    }
    if (style.margin_for_space) {
        wrap("<gap=" + std::to_string(std::clamp(style.margin_right_pct, 0, k_max_gap_pct)) + ">",
             "</gap>");
    }
    if (style.bold) {
        wrap("<b>", "</b>");
    }
    if (style.italic) {
        wrap("<i>", "</i>");
    }
    if (style.underline) {
        wrap("<u>", "</u>");
    }
    out += escape_markup_text(span.text);
    out += closing;
}

} // namespace

int clamp_size_pct(int raw) noexcept
{
    return std::clamp(raw, 10, 400);
}

int clamp_rise_pct(int raw) noexcept
{
    return std::clamp(raw, 0, 100);
}

bool TextStyle::has_inline_style() const noexcept
{
    return bold || italic || underline || size_pct != 100 || size_px > 0.0
        || baseline_rise_pct != 0 || !color.empty() || !font_family.empty() || margin_right_pct != 0
        || margin_for_space;
}

namespace {

/// ``format`` as the ``p`` tag's value ("align:center,before:50"); empty for
/// none.
[[nodiscard]] std::string format_line_format(const LineFormat& format)
{
    std::string out;
    const auto add = [&out](std::string_view key, const std::string& value) {
        if (!out.empty()) {
            out.push_back(',');
        }
        out += key;
        out.push_back(':');
        out += value;
    };
    if (!format.align.empty()) {
        add("align", format.align);
    }
    if (format.before_pct >= 0) {
        add("before", std::to_string(format.before_pct));
    }
    if (format.after_pct >= 0) {
        add("after", std::to_string(format.after_pct));
    }
    if (format.indent_pct >= 0) {
        add("indent", std::to_string(format.indent_pct));
    }
    if (format.line_pct > 0) {
        add("line", std::to_string(format.line_pct));
    }
    return out;
}

/// A ``p`` tag's value back; nullopt when any of it is not one.
[[nodiscard]] std::optional<LineFormat> parse_line_format(std::string_view value)
{
    LineFormat out;
    while (!value.empty()) {
        const auto comma = value.find(',');
        const std::string_view item = value.substr(0, comma);
        value = comma == std::string_view::npos ? std::string_view{} : value.substr(comma + 1);
        const auto colon = item.find(':');
        if (colon == std::string_view::npos) {
            return std::nullopt;
        }
        const std::string_view key = item.substr(0, colon);
        const std::string_view val = item.substr(colon + 1);
        if (key == "align") {
            if (val != "left" && val != "center" && val != "right") {
                return std::nullopt;
            }
            out.align = std::string(val);
            continue;
        }
        const auto asked = util::number_of<int>(val);
        if (!asked || *asked < 0) {
            return std::nullopt;
        }
        const int number = std::min(*asked, k_max_line_format_pct);
        if (key == "before") {
            out.before_pct = number;
        } else if (key == "after") {
            out.after_pct = number;
        } else if (key == "indent") {
            out.indent_pct = number;
        } else if (key == "line") {
            out.line_pct = number;
        } else {
            return std::nullopt;
        }
    }
    return out;
}

} // namespace

std::optional<MarkupTag> match_markup_tag(std::string_view text)
{
    if (text.size() < 3 || text.front() != '<') {
        return std::nullopt;
    }
    const std::size_t gt = text.substr(0, k_max_markup_tag_bytes).find('>');
    if (gt == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view raw = text.substr(0, gt + 1);
    MarkupTag tag;
    tag.length = raw.size();

    if (raw.starts_with("<p=")) {
        const auto value = raw.substr(3, raw.size() - 4);
        if (!parse_line_format(value)) {
            return std::nullopt;
        }
        tag.name = "p";
        tag.value = value;
        return tag;
    }
    if (raw[1] == '/') {
        const std::string name = util::to_lower(raw.substr(2, raw.size() - 3));
        if (name == "size" || name == "rise" || name == "gap" || name == "color"
            || name == "font") {
            tag.name = name;
        } else {
            tag.name = canonical_style_name(name);
        }
        if (tag.name.empty()) {
            return std::nullopt;
        }
        tag.close = true;
        return tag;
    }
    for (const std::string_view open : {"<size=", "<rise=", "<gap="}) {
        if (const auto number = match_number_open(raw, open)) {
            tag.name = open.substr(1, open.size() - 2);
            tag.number = *number;
            return tag;
        }
    }
    if (auto color = match_color_open(raw)) {
        tag.name = "color";
        tag.value = std::move(*color);
        return tag;
    }
    if (auto font = match_font_open(raw)) {
        tag.name = "font";
        tag.value = std::move(*font);
        return tag;
    }
    tag.name = canonical_style_name(raw.substr(1, raw.size() - 2));
    if (tag.name.empty()) {
        return std::nullopt;
    }
    return tag;
}

std::string escape_markup_text(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const std::string_view rest = text.substr(i);
        if (text[i] == '<' && match_markup_tag(rest)) {
            out += "&lt;";
        } else if (text[i] == '&' && markup_entity(rest)) {
            out += "&amp;";
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

RichLine parse_inline_markup(std::string_view text)
{
    RichLine line;
    StyleState state;
    std::string pending;
    LineFormat format;

    for (std::size_t i = 0; i < text.size();) {
        const std::string_view rest = text.substr(i);
        if (text[i] == '<') {
            if (const auto tag = match_markup_tag(rest)) {
                if (tag->name == "p") {
                    // A paragraph's own settings, at its start; anywhere
                    // else it means nothing.
                    if (i == 0) {
                        format = parse_line_format(tag->value).value_or(LineFormat{});
                    }
                    i += tag->length;
                    continue;
                }
                append_styled(line, pending, state.current());
                pending.clear();
                state.take(*tag);
                i += tag->length;
                continue;
            }
        } else if (text[i] == '&') {
            if (const auto entity = markup_entity(rest)) {
                pending.push_back(entity->first);
                i += entity->second;
                continue;
            }
        }
        pending.push_back(text[i]);
        ++i;
    }
    append_styled(line, pending, state.current());
    if (format.any()) {
        if (line.empty()) {
            line.push_back(TextSpan{});
        }
        for (auto& span : line) {
            span.style.line = format;
        }
    }
    return line;
}

std::string format_inline_markup(const RichLine& line)
{
    std::string out;
    if (!line.empty() && line.front().style.line.any()) {
        out += "<p=" + format_line_format(line.front().style.line) + ">";
    }
    for (const TextSpan& span : line) {
        append_wrapped_span(out, span);
    }
    return out;
}

std::vector<RichLine> parse_markup_lines(std::string_view text)
{
    // Every newline ends a line, so a trailing one leaves an empty last line
    // and empty text is one empty line.
    std::vector<RichLine> lines;
    for (const auto line : util::split(text, "\n")) {
        lines.push_back(parse_inline_markup(line));
    }
    return lines;
}

std::string format_markup_lines(const std::vector<RichLine>& lines)
{
    return util::join(lines | std::views::transform(format_inline_markup), "\n");
}

std::string plain_text(const RichLine& line)
{
    std::string out;
    for (const TextSpan& span : line) {
        out += span.text;
    }
    return out;
}

std::string strip_markup_tags(std::string_view text)
{
    return plain_text_lines(parse_markup_lines(text));
}

bool is_forced_break_line(const RichLine& line)
{
    const std::string plain = plain_text(line);
    return is_forced_split_marker(util::trim_view(plain));
}

std::string plain_text_lines(const std::vector<RichLine>& lines)
{
    return util::join(lines | std::views::transform(plain_text), "\n");
}

} // namespace seventhslide::model
