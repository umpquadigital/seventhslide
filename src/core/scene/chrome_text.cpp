#include <seventhslide/scene/chrome_text.hpp>

#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/model/theme_keys.hpp"
#include "seventhslide/model/timer.hpp"
#include "seventhslide/parse/bible.hpp"
#include "seventhslide/parse/section_labels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace seventhslide::scene {
namespace {

[[nodiscard]] int section_of_line(std::span<const int> line_section, int line)
{
    return line >= 0 && static_cast<std::size_t>(line) < line_section.size()
               ? line_section[static_cast<std::size_t>(line)]
               : -1;
}

[[nodiscard]] bool has_label(std::span<const std::string> codes, int section)
{
    return section >= 0 && static_cast<std::size_t>(section) < codes.size()
           && !codes[static_cast<std::size_t>(section)].empty();
}

/**
 * ``gap`` spaces of the box font between two labels: whole spaces, then one
 * space scaled to the rest. No run is larger than the box font, so a wide gap
 * never makes the row taller, and the gap is plain whitespace, so the labels
 * still wrap there.
 */
void append_indicator_gap(model::RichLine& line, double gap)
{
    const auto pct = static_cast<int>(std::lround(freeform::clamp_indicator_gap(gap) * 100.0));
    const int whole = pct / 100;
    const int rest = pct % 100;
    if (whole > 0) {
        model::TextSpan spaces;
        spaces.text.assign(static_cast<std::size_t>(whole), ' ');
        line.push_back(std::move(spaces));
    }
    if (rest > 0) {
        model::TextSpan part;
        part.text = " ";
        // ``<size>`` stops at 10%: a sliver of a gap rounds up to that.
        part.style.size_pct = model::clamp_size_pct(rest);
        line.push_back(std::move(part));
    }
}

}  // namespace

int first_line_on_slide(std::span<const int> line_to_slide, int slide_index)
{
    for (std::size_t i = 0; i < line_to_slide.size(); ++i) {
        if (line_to_slide[i] == slide_index) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

namespace {

/// The items of the sections ``wanted`` takes (by index), as
/// ``build_indicator_items_from_sections`` writes them.
[[nodiscard]] std::vector<IndicatorItem> section_items(std::span<const std::string> section_codes,
                                                       int current_section,
                                                       freeform::IndicatorLabel label,
                                                       auto&& wanted)
{
    std::vector<IndicatorItem> items;
    // A Bible verse shows its number alone, and its chapter too where the
    // chapter changes from the verse before: ``16 17 18``, ``36 4:1``.
    int chapter = 0;
    for (std::size_t i = 0; i < section_codes.size(); ++i) {
        const auto& code = section_codes[i];
        if (code.empty()) {
            continue;
        }
        IndicatorItem item;
        // Read for every section, shown or not: each chapter follows the last.
        if (const auto ref = parse::parse_verse_ref(code)) {
            item.label = chapter == 0 || chapter == ref->chapter ? std::to_string(ref->verse)
                                                                 : code;
            chapter = ref->chapter;
        } else {
            item.label = parse::section_label(code, parse::SectionLabel::Code);
        }
        if (label != freeform::IndicatorLabel::Code) {
            if (auto written = parse::section_label(code, label); !written.empty()) {
                item.label = std::move(written);
            }
        }
        if (!wanted(static_cast<int>(i))) {
            continue;
        }
        item.active = static_cast<int>(i) == current_section;
        items.push_back(std::move(item));
    }
    return items;
}

}  // namespace

std::vector<IndicatorItem> build_indicator_items_from_sections(
    std::span<const std::string> section_codes,
    int current_section,
    freeform::IndicatorLabel label)
{
    return section_items(section_codes, current_section, label, [](int) { return true; });
}

std::vector<IndicatorItem> slide_number_indicator(int slide_index, int slide_count)
{
    if (slide_count < 1) {
        return {};
    }
    const int n = slide_count;
    const int shown = std::clamp(slide_index, 0, n - 1) + 1;
    IndicatorItem item;
    item.label = std::to_string(shown) + "/" + std::to_string(n);
    item.active = true;
    return {std::move(item)};
}

SectionCursor section_at_line(const IndicatorSections& play, int line, int slide_index)
{
    SectionCursor out;
    out.current = section_of_line(
        play.line_section, line >= 0 ? line : first_line_on_slide(play.line_to_slide, slide_index));
    if (out.current >= 0) {
        out.next = parse::next_labelled_section(play.codes, out.current);
    }
    return out;
}

SectionCursor section_on_slide(const IndicatorSections& play, int slide_index)
{
    SectionCursor out;
    out.current =
        section_of_line(play.line_section, first_line_on_slide(play.line_to_slide, slide_index));
    int last = -1;
    for (std::size_t i = 0; i < play.line_to_slide.size(); ++i) {
        if (play.line_to_slide[i] == slide_index) {
            last = std::max(last, section_of_line(play.line_section, static_cast<int>(i)));
        }
    }
    if (last >= 0) {
        out.next = parse::next_labelled_section(play.codes, last);
    }
    return out;
}

std::vector<IndicatorItem> indicator_items(std::span<const std::string> codes,
                                           SectionCursor cursor,
                                           const freeform::IndicatorLook& look,
                                           int slide_index,
                                           int slide_count)
{
    using freeform::IndicatorShows;
    if (look.shows == IndicatorShows::SlideNumber) {
        return slide_number_indicator(slide_index, slide_count);
    }
    const bool labelled = has_label(codes, cursor.current);
    std::vector<IndicatorItem> items;
    if (look.shows != IndicatorShows::All || labelled) {
        items = section_items(codes, cursor.current, look.label, [&](int section) {
            switch (look.shows) {
            case IndicatorShows::Current:
                return section == cursor.current;
            case IndicatorShows::Next:
                return section == cursor.next;
            case IndicatorShows::CurrentNext:
                return cursor.current >= 0 && section >= cursor.current
                       && (cursor.next < 0 || section <= cursor.next);
            case IndicatorShows::Remaining:
                return cursor.current >= 0 && section >= cursor.current;
            case IndicatorShows::All:
            case IndicatorShows::SlideNumber:
                break;
            }
            return true;
        });
    }
    if (look.shows == IndicatorShows::Next && !items.empty()) {
        items.front().active = true;
    }
    if (items.empty() && !labelled && look.fallback == freeform::IndicatorFallback::Slide) {
        return slide_number_indicator(slide_index, slide_count);
    }
    return items;
}

std::vector<IndicatorItem> resolve_indicator_items(
    const IndicatorSections& play,
    int current_line,
    int slide_index,
    int slide_count,
    const freeform::IndicatorLook& look)
{
    return indicator_items(play.codes, section_at_line(play, current_line, slide_index), look,
                           slide_index, slide_count);
}

model::RichLine indicator_line(const std::vector<IndicatorItem>& items, double gap)
{
    // The default gap is one space ending each label, in the label's own
    // style; any other gap is a span of its own between labels.
    const bool default_gap = freeform::clamp_indicator_gap(gap) == freeform::k_default_indicator_gap;
    model::RichLine line;
    line.reserve(default_gap ? items.size() : items.size() * 3);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const bool last = i + 1 == items.size();
        model::TextSpan span;
        span.text = items[i].label;
        if (!last && default_gap) {
            span.text.push_back(' ');
        }
        if (items[i].active) {
            span.style.bold = true;
        } else {
            span.style.color = std::string(k_indicator_inactive_color);
        }
        line.push_back(std::move(span));
        if (!last && !default_gap) {
            append_indicator_gap(line, gap);
        }
    }
    return line;
}

std::string format_indicator_markup(const std::vector<IndicatorItem>& items, double gap)
{
    const auto line = indicator_line(items, gap);
    return line.empty() ? std::string{} : model::format_inline_markup(line);
}

std::map<std::string, std::string> copyright_token_values(const model::Song& song,
                                                          std::string_view ccli_licence)
{
    return layout::song_token_values(layout::song_template_vars(song, ccli_licence));
}

namespace {

[[nodiscard]] std::string format_bible_reference_citation(const model::BiblePassage& passage)
{
    if (!passage.ref.empty()) {
        return passage.ref;
    }
    if (passage.book.empty()) {
        return {};
    }
    std::string ref = passage.book;
    if (passage.chapter > 0) {
        ref.push_back(' ');
        ref += std::to_string(passage.chapter);
        if (passage.verse_start > 0) {
            ref.push_back(':');
            ref += std::to_string(passage.verse_start);
            if (passage.verse_end > passage.verse_start) {
                ref.push_back('-');
                ref += std::to_string(passage.verse_end);
            }
        }
    }
    return ref;
}

[[nodiscard]] std::string format_bible_verses_token(const model::BiblePassage& passage)
{
    if (passage.verse_start <= 0) {
        return {};
    }
    if (passage.verse_end > passage.verse_start) {
        return std::to_string(passage.verse_start) + "-"
            + std::to_string(passage.verse_end);
    }
    return std::to_string(passage.verse_start);
}

}  // namespace

std::map<std::string, std::string> bible_ref_token_values(const model::BiblePassage& passage)
{
    std::map<std::string, std::string> vars;
    for (const auto name : k_bible_ref_variables) {
        vars[std::string(name)] = "";
    }
    vars["book"] = passage.book;
    vars["chapter"] = passage.chapter > 0 ? std::to_string(passage.chapter) : "";
    vars["verse-start"] = passage.verse_start > 0 ? std::to_string(passage.verse_start) : "";
    vars["verse-end"] = passage.verse_end > 0 ? std::to_string(passage.verse_end) : "";
    vars["verses"] = format_bible_verses_token(passage);
    const auto ref = format_bible_reference_citation(passage);
    vars["reference"] = ref;
    vars["ref"] = ref;
    vars["version"] = passage.version;
    return vars;
}

std::vector<IndicatorItem> build_indicator_items(const build::OutputRuntime& runtime,
                                                 int slide_index,
                                                 freeform::IndicatorLabel label)
{
    return build_indicator_items_from_sections(
        runtime.verse_codes,
        section_of_line(runtime.verse_indices,
                        first_line_on_slide(runtime.line_to_slide, slide_index)),
        label);
}

std::string format_wall_clock_hms(int hour24,
                                  int minute,
                                  int second,
                                  bool clock_24h,
                                  bool clock_seconds)
{
    int h = hour24;
    std::string suffix;
    if (!clock_24h) {
        suffix = (h >= 12) ? " PM" : " AM";
        h = h % 12;
        if (h == 0) {
            h = 12;
        }
    }
    char buf[32];
    if (clock_24h) {
        if (clock_seconds) {
            std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, minute, second);
        } else {
            std::snprintf(buf, sizeof(buf), "%02d:%02d", h, minute);
        }
    } else if (clock_seconds) {
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, minute, second);
    } else {
        std::snprintf(buf, sizeof(buf), "%d:%02d", h, minute);
    }
    return std::string(buf) + suffix;
}

std::string format_timer(std::int64_t seconds)
{
    const auto left = seconds < 0 ? -seconds : seconds;
    const auto hours = left / 3600;
    const auto minutes = static_cast<int>(left / 60 % 60);
    const auto rest = static_cast<int>(left % 60);
    char buf[24];
    if (hours > 0) {
        std::snprintf(buf, sizeof(buf), ":%02d:%02d", minutes, rest);
    } else {
        std::snprintf(buf, sizeof(buf), "%d:%02d", minutes, rest);
    }
    return (seconds < 0 ? "-" : "") + (hours > 0 ? std::to_string(hours) : std::string()) + buf;
}

std::optional<int> parse_timer(std::string_view text)
{
    text = util::trim_view(text);
    std::vector<int> parts{0};
    bool typed = false;  // a digit since the last colon
    for (const char c : text) {
        if (c == ':' && typed && parts.size() < 3) {
            parts.push_back(0);
            typed = false;
        } else if (util::is_digit(c) && parts.back() <= model::k_timer_max_length_s) {
            parts.back() = parts.back() * 10 + (c - '0');
            typed = true;
        } else {
            return std::nullopt;
        }
    }
    if (!typed) {
        return std::nullopt;
    }
    if (parts.size() == 1) {
        parts.push_back(0);  // minutes
    }
    std::int64_t seconds = parts.front();
    for (std::size_t i = 1; i < parts.size(); ++i) {
        if (parts[i] > 59) {
            return std::nullopt;
        }
        seconds = seconds * 60 + parts[i];
    }
    return seconds <= model::k_timer_max_length_s ? std::optional(static_cast<int>(seconds)) : std::nullopt;
}

}  // namespace seventhslide::scene
