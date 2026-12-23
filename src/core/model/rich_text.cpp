// Rich text: the inline markup's grammar. Reading and writing the tags
// (``<b>``, ``<size=NN>``, ``<p=...>``...) and their entities, line formats,
// and the plain text of runs. Song-file import is rich_text_import.cpp, and
// the editor's operations on runs (re-fitting them after typing, styling a
// range, loading and saving an editor document) are rich_text_edit.cpp.

#include <seventhslide/model/rich_text.hpp>

#include "rich_text_internal.hpp"

#include <seventhslide/util/strings.hpp>

#include <algorithm>
#include <charconv>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace seventhslide::model {
namespace {

/// ``<color=#RGB>`` / ``#RRGGBB`` / ``#RGBA`` / ``#RRGGBBAA``.
[[nodiscard]] std::optional<std::string> match_color_open(std::string_view raw_tag)
{
    if (raw_tag.size() < 11 || raw_tag.front() != '<' || raw_tag.back() != '>') {
        return std::nullopt;
    }
    const std::string lower = util::to_lower(raw_tag);
    if (!util::starts_with_ci(lower, "<color=#")) {
        return std::nullopt;
    }
    const std::size_t hex_start = 8; // after "<color=#"
    if (hex_start >= lower.size() - 1) {
        return std::nullopt;
    }
    std::size_t i = hex_start;
    while (i < lower.size() - 1 && util::is_hex_digit(lower[i])) {
        ++i;
    }
    const std::size_t digits = i - hex_start;
    if ((digits != 3 && digits != 4 && digits != 6 && digits != 8)
        || i != lower.size() - 1) {
        return std::nullopt;
    }
    return "#" + lower.substr(hex_start, digits);
}

/// ``<name=NN>`` with NN = 1-3 digits; ``open`` is ``"<name="``. ``size`` is a
/// percent of the surrounding font size, ``rise`` of the box's, and ``gap`` of
/// the run's own.
[[nodiscard]] std::optional<int> match_number_open(std::string_view raw_tag,
                                                   std::string_view open)
{
    if (raw_tag.size() < open.size() + 2 || raw_tag.back() != '>'
        || !util::starts_with_ci(raw_tag, open)) {
        return std::nullopt;
    }
    const auto digits = raw_tag.substr(open.size(), raw_tag.size() - open.size() - 1);
    if (digits.size() > 3) {
        return std::nullopt;
    }
    int value = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10 + (c - '0');
    }
    return value;
}

/// ``<font=Name>`` - 1-64 chars, no ``<>&``. Quotes around the name are optional.
[[nodiscard]] std::optional<std::string> match_font_open(std::string_view raw_tag)
{
    if (raw_tag.size() < 8 || raw_tag.front() != '<' || raw_tag.back() != '>') {
        return std::nullopt;
    }
    if (!util::starts_with_ci(raw_tag, "<font=")) {
        return std::nullopt;
    }
    std::string_view name = util::trim_view(raw_tag.substr(6, raw_tag.size() - 7));
    if (name.size() >= 2
        && ((name.front() == '"' && name.back() == '"')
            || (name.front() == '\'' && name.back() == '\''))) {
        name = util::trim_view(name.substr(1, name.size() - 2));
    }
    if (name.empty() || name.size() > 64) {
        return std::nullopt;
    }
    for (char c : name) {
        if (c == '<' || c == '>' || c == '&') {
            return std::nullopt;
        }
    }
    return std::string(name);
}

struct StyleState {
    int bold = 0;
    int italic = 0;
    int underline = 0;
    int super = 0;
    std::vector<int> size_stack{100};
    std::vector<int> rise_stack{0};
    std::vector<int> gap_stack{-1};  // -1: no gap asked for
    std::vector<std::string> color_stack{""};
    std::vector<std::string> font_stack{""};

    [[nodiscard]] TextStyle current() const noexcept
    {
        TextStyle s;
        s.bold = bold > 0;
        s.italic = italic > 0;
        s.underline = underline > 0;
        s.size_pct = size_stack.empty() ? 100 : size_stack.back();
        s.color = color_stack.empty() ? "" : color_stack.back();
        s.font_family = font_stack.empty() ? "" : font_stack.back();
        if (!gap_stack.empty() && gap_stack.back() >= 0) {
            s.margin_right_pct = gap_stack.back();
            s.margin_for_space = true;
        }
        const int rise = rise_stack.empty() ? 0 : rise_stack.back();
        if (rise > 0) {
            s.baseline_rise_pct = rise;
        } else if (super > 0) {
            s.baseline_rise_pct = k_super_rise_pct;
        }
        return s;
    }

    void open(const MarkupTag& tag)
    {
        if (tag.name == "size") {
            size_stack.push_back(clamp_size_pct(tag.number));
        } else if (tag.name == "rise") {
            rise_stack.push_back(clamp_rise_pct(tag.number));
        } else if (tag.name == "gap") {
            gap_stack.push_back(std::clamp(tag.number, 0, k_max_gap_pct));
        } else if (tag.name == "color") {
            color_stack.push_back(tag.value);
        } else if (tag.name == "font") {
            font_stack.push_back(tag.value);
        } else if (tag.name == "b") {
            ++bold;
        } else if (tag.name == "i") {
            ++italic;
        } else if (tag.name == "u") {
            ++underline;
        } else if (tag.name == "super") {
            ++super;
        }
    }

    /// A closer with nothing open changes nothing.
    void close(std::string_view name)
    {
        // The first of each stack is the style outside every tag.
        const auto pop = [](auto& stack) {
            if (stack.size() > 1) {
                stack.pop_back();
            }
        };
        if (name == "size") {
            pop(size_stack);
        } else if (name == "rise") {
            pop(rise_stack);
        } else if (name == "gap") {
            pop(gap_stack);
        } else if (name == "color") {
            pop(color_stack);
        } else if (name == "font") {
            pop(font_stack);
        } else if (name == "b" && bold > 0) {
            --bold;
        } else if (name == "i" && italic > 0) {
            --italic;
        } else if (name == "u" && underline > 0) {
            --underline;
        } else if (name == "super" && super > 0) {
            --super;
        }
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

std::string format_line_format(const LineFormat& format)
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

std::optional<LineFormat> parse_line_format(std::string_view value)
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
        int number = 0;
        const auto [end, ec] = std::from_chars(val.data(), val.data() + val.size(), number);
        if (ec != std::errc{} || end != val.data() + val.size() || number < 0) {
            return std::nullopt;
        }
        number = std::min(number, k_max_line_format_pct);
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

std::optional<MarkupTag> match_markup_tag(std::string_view text)
{
    if (text.starts_with("<p=")) {
        const auto close = text.substr(0, k_max_markup_tag_bytes).find('>');
        if (close == std::string_view::npos) {
            return std::nullopt;
        }
        const std::string_view value = text.substr(3, close - 3);
        if (!parse_line_format(value)) {
            return std::nullopt;
        }
        MarkupTag tag;
        tag.name = "p";
        tag.value = std::string(value);
        tag.length = close + 1;
        return tag;
    }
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
                if (tag->close) {
                    state.close(tag->name);
                } else {
                    state.open(*tag);
                }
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
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const std::string_view rest = text.substr(i);
        if (text[i] == '<') {
            if (const auto tag = match_markup_tag(rest)) {
                i += tag->length;
                continue;
            }
        } else if (text[i] == '&') {
            if (const auto entity = markup_entity(rest)) {
                out.push_back(entity->first);
                i += entity->second;
                continue;
            }
        }
        out.push_back(text[i]);
        ++i;
    }
    return out;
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
