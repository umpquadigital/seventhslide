// Freeform cues, line control, and the spans that tie cues to slides.

#include "seventhslide/freeform/doc_edit.hpp"

#include "doc_internal.hpp"

#include "seventhslide/layout/chords.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/util/find.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace seventhslide::freeform {
namespace {

/// ``gone`` leaves ``deck``, ``next`` the cue after it if any. A line ``gone``
/// started is started by ``next`` now, with the room above it; a line it was
/// inside goes on from the cue before.
void forget_cue_flow(Deck& deck, const Cue& gone, const Cue* next)
{
    CueFlow was;
    if (const auto* flow = deck.flow_of(gone)) {
        was = *flow;
        std::erase_if(deck.cue_flow, [&](const CueFlow& f) { return f.id == gone.id; });
    }
    if (next == nullptr) {
        return;
    }
    auto* after = util::find_by(deck.cue_flow, next->id, &CueFlow::id);
    if (was.runs_on) {
        if (after != nullptr) {
            after->in_word = after->in_word && was.in_word;
        }
        return;
    }
    if (after != nullptr) {
        after->runs_on = false;
        after->in_word = false;
        after->gap_above = std::max(after->gap_above, was.gap_above);
    } else if (was.gap_above > 0) {
        deck.cue_flow.push_back({.id = next->id, .gap_above = was.gap_above});
    }
}

/// The cue at ``index`` of a line-controlled document, or why there is none
/// to edit.
struct CueTarget {
    Cue* cue = nullptr;
    EditResult error;
};

[[nodiscard]] CueTarget cue_to_edit(Document& doc, int index)
{
    if (!doc.line_control) {
        return {.error = EditResult::fail("line control is off")};
    }
    auto* cue = util::at(doc.cues, index);
    if (cue == nullptr) {
        return {.error = EditResult::fail("cue index out of range")};
    }
    return {.cue = cue};
}

/// A line of markup without the spaces at its ends, those inside its tags
/// too, and how many bytes of its words went from the start.
struct TrimmedLine {
    std::string markup;
    std::size_t lead = 0;
};

[[nodiscard]] TrimmedLine trim_line(std::string_view markup)
{
    auto line = model::parse_inline_markup(markup);
    std::size_t lead = 0;
    while (!line.empty()) {
        std::string& text = line.front().text;
        const auto spaces = static_cast<std::size_t>(
            std::ranges::find_if_not(text, util::is_space) - text.begin());
        lead += spaces;
        text.erase(0, spaces);
        if (!text.empty()) {
            break;
        }
        line.erase(line.begin());
    }
    while (!line.empty()) {
        std::string& text = line.back().text;
        while (!text.empty() && util::is_space(text.back())) {
            text.pop_back();
        }
        if (!text.empty()) {
            break;
        }
        line.pop_back();
    }
    return {.markup = model::format_inline_markup(line), .lead = lead};
}

}  // namespace

EditResult insert_cue(Document& doc, int index, std::string text)
{
    if (!doc.line_control) {
        return EditResult::fail("line control is off");
    }
    const int n = static_cast<int>(doc.cues.size());
    if (index < 0 || index > n) {
        return EditResult::fail("cue index out of range");
    }
    Cue cue;
    cue.id = alloc_id(doc, 'c');
    cue.text = std::move(text);
    if (n > 0) {
        const auto inherit_from = static_cast<std::size_t>(index > 0 ? index - 1 : 0);
        cue.verse_type = doc.cues[inherit_from].verse_type;
        cue.verse_number = doc.cues[inherit_from].verse_number;
        // A line added inside a Bible verse carries it on, without showing it again.
        cue.chapter = doc.cues[inherit_from].chapter;
        cue.verse = doc.cues[inherit_from].verse;
    }
    doc.cues.insert(doc.cues.begin() + index, std::move(cue));
    for (auto& deck : doc.decks) {
        pad_map(deck, n);
        // The slide of the cue before, or of the first cue.
        const int beside = deck.line_to_slide.empty()
                               ? 0
                               : deck.line_to_slide[static_cast<std::size_t>(std::max(0, index - 1))];
        const int slide = std::clamp(beside, 0, std::max(0, deck.slide_count() - 1));
        deck.line_to_slide.insert(deck.line_to_slide.begin() + index, slide);
        // Nothing runs on from a cue that just arrived.
        if (index + 1 <= n) {
            const auto& next_id = doc.cues[static_cast<std::size_t>(index + 1)].id;
            if (auto* after = util::find_by(deck.cue_flow, next_id, &CueFlow::id)) {
                after->runs_on = false;
                after->in_word = false;
            }
        }
    }
    return EditResult::success();
}

EditResult duplicate_cue(Document& doc, int index)
{
    const auto target = cue_to_edit(doc, index);
    if (!target.cue) {
        return target.error;
    }
    const Cue from = *target.cue;
    if (const auto put = insert_cue(doc, index + 1, from.text); !put) {
        return put;
    }
    share_cue_overlays(doc, from, 0, doc.cues[static_cast<std::size_t>(index) + 1]);
    return EditResult::success();
}

EditResult split_cue(Document& doc, int index, std::string_view text)
{
    const auto target = cue_to_edit(doc, index);
    if (!target.cue) {
        return target.error;
    }
    const auto lines = util::split(text, "\n");
    std::string whole;
    for (const auto line : lines) {
        whole += line;
    }
    // As one line first, so what was typed since is styled as the words round
    // it are before they part.
    if (const auto typed = rename_cue(doc, index, whole); !typed) {
        return typed;
    }
    const Cue from = doc.cues[static_cast<std::size_t>(index)];
    std::vector<std::vector<CueFlow>> flows;
    for (const auto& deck : doc.decks) {
        flows.push_back(deck.cue_flow);
    }
    std::size_t at = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto line = trim_line(lines[i]);
        const std::string plain = model::plain_text_lines(
            model::parse_markup_lines(layout::take_chord_marks(lines[i]).markup));
        if (i > 0) {
            const int put_at = index + static_cast<int>(i);
            if (const auto put = insert_cue(doc, put_at, line.markup); !put) {
                return put;
            }
            share_cue_overlays(doc, from, at + line.lead, doc.cues[static_cast<std::size_t>(put_at)]);
        }
        at += plain.size();
    }
    // The cue after follows the last line as it followed the whole.
    for (std::size_t d = 0; d < doc.decks.size(); ++d) {
        doc.decks[d].cue_flow = std::move(flows[d]);
    }
    return rename_cue(doc, index, trim_line(lines.front()).markup);
}

bool can_delete_cue(const Document& doc, int index) noexcept
{
    if (!doc.line_control) {
        return false;
    }
    const int cues = static_cast<int>(doc.cues.size());
    if (cues <= 1 || index < 0 || index >= cues) {
        return false;
    }
    for (const auto& deck : doc.decks) {
        const int n_map = static_cast<int>(deck.line_to_slide.size());
        if (index >= n_map) {
            continue;
        }
        const int slide = deck.line_to_slide[static_cast<std::size_t>(index)];
        if (std::ranges::count(deck.line_to_slide, slide) <= 1) {
            return false;
        }
    }
    return true;
}

EditResult delete_cue(Document& doc, int index)
{
    if (const auto target = cue_to_edit(doc, index); !target.cue) {
        return target.error;
    }
    if (static_cast<int>(doc.cues.size()) <= 1) {
        return EditResult::fail("at least one cue is required");
    }
    if (!can_delete_cue(doc, index)) {
        return EditResult::fail("would orphan a slide");
    }
    Cue* next = util::at(doc.cues, index + 1);
    for (auto& deck : doc.decks) {
        forget_cue_flow(deck, doc.cues[static_cast<std::size_t>(index)], next);
    }
    // The next cue starts a section where it started one, and where the cue
    // gone started its: neither the first line of a section going nor a
    // section going whole, between a verse and its repeat, joins two.
    if (next != nullptr) {
        const auto sections = cue_sections(doc.cues);
        if (sections.starts_section(index) || sections.starts_section(index + 1)) {
            next->section_start = true;
        }
    }
    doc.cues.erase(doc.cues.begin() + index);
    prune_cue_overlays(doc);
    tidy_section_starts(doc.cues);
    for (auto& deck : doc.decks) {
        if (index < static_cast<int>(deck.line_to_slide.size())) {
            deck.line_to_slide.erase(deck.line_to_slide.begin() + index);
        }
    }
    return EditResult::success();
}

EditResult rename_cue(Document& doc, int index, std::string text)
{
    auto* cue = util::at(doc.cues, index);
    if (cue == nullptr) {
        return EditResult::fail("cue index out of range");
    }
    if (cue->text != text) {
        const Cue before = *cue;
        cue->text = std::move(text);
        carry_cue_overlays(doc, before, *cue);
    }
    return EditResult::success();
}

EditResult reword_cue(Document& doc, int index, std::string_view words)
{
    const auto* cue = util::at(doc.cues, index);
    return rename_cue(doc, index,
                      cue != nullptr ? layout::reword_under_chords(cue->text, words) : std::string{});
}

EditResult set_cue_verse(Document& doc, int index, std::string type, int number)
{
    auto target = cue_to_edit(doc, index);
    if (!target.cue) {
        return target.error;
    }
    auto& cue = *target.cue;
    const Cue before = cue;
    cue.verse_type = parse::canonicalize_verse_type(type);
    cue.verse_number = cue.verse_type.empty() ? parse::k_min_verse_number
                                              : parse::clamp_verse_number(number);
    cue.chapter = 0;
    cue.verse = 0;
    cue.show_ref = false;
    carry_cue_overlays(doc, before, cue);
    tidy_section_starts(doc.cues);
    return EditResult::success();
}

EditResult set_cue_scripture(Document& doc, int index, int chapter, int verse)
{
    auto target = cue_to_edit(doc, index);
    if (!target.cue) {
        return target.error;
    }
    auto& cue = *target.cue;
    const Cue before = cue;
    if (before.chapter <= 0) {
        cue.show_ref = true;
    }
    cue.verse_type.clear();
    cue.verse_number = parse::k_min_verse_number;
    cue.chapter = std::clamp(chapter, 1, parse::k_max_bible_chapter);
    cue.verse = std::clamp(verse, 1, parse::k_max_bible_verse);
    carry_cue_overlays(doc, before, cue);
    tidy_section_starts(doc.cues);
    return EditResult::success();
}

EditResult set_cue_section_start(Document& doc, int index, bool on)
{
    auto target = cue_to_edit(doc, index);
    if (!target.cue) {
        return target.error;
    }
    if (on && !can_start_section(doc.cues, index)) {
        return EditResult::fail("only a cue with the same label as the cue before can start a "
                                "section of its own");
    }
    target.cue->section_start = on;
    return EditResult::success();
}

EditResult set_cue_ref_shown(Document& doc, int index, bool shown)
{
    auto target = cue_to_edit(doc, index);
    if (!target.cue) {
        return target.error;
    }
    auto& cue = *target.cue;
    if (cue.chapter <= 0) {
        return EditResult::fail("the cue has no Bible verse");
    }
    const Cue before = cue;
    cue.show_ref = shown;
    carry_cue_overlays(doc, before, cue);
    return EditResult::success();
}

EditResult place_slide_thumb(Document& doc, std::string_view output_id, int slide_index,
                             int last_cue)
{
    if (!doc.line_control) {
        return EditResult::fail("line control is off");
    }
    auto* deck = find_deck(doc, output_id);
    if (!deck) {
        return EditResult::fail("unknown deck");
    }
    if (slide_index < 0 || slide_index >= deck->slide_count()) {
        return EditResult::fail("slide index out of range");
    }
    const int cues = static_cast<int>(doc.cues.size());
    pad_map(*deck, cues);
    if (cues == 0) {
        return EditResult::success();
    }
    if (last_cue < 0 || last_cue >= cues) {
        return EditResult::fail("cue index out of range");
    }
    if (last_cue < slide_index) {
        return EditResult::fail("would leave a slide without lines");
    }
    auto& map = deck->line_to_slide;
    auto previous = map;
    const auto slide_of = [&map](int cue) -> int& { return map[static_cast<std::size_t>(cue)]; };
    // Dropped above its own lines, the slide takes the line there from an
    // earlier slide, and the slide before it the line before, and so on. The
    // first slide ends it at the latest: no line is on an earlier one.
    for (int s = slide_index, c = last_cue; slide_of(c) < s; --s, --c) {
        slide_of(c) = s;
    }
    const int next = std::min(slide_index + 1, deck->slide_count() - 1);
    for (int c = 0; c < cues; ++c) {
        slide_of(c) = c <= last_cue ? std::min(slide_of(c), slide_index) : std::max(slide_of(c), next);
    }
    if (!std::ranges::all_of(previous, [&](int s) { return std::ranges::binary_search(map, s); })) {
        map = std::move(previous);
        return EditResult::fail("would leave a slide without lines");
    }
    return EditResult::success();
}

EditResult set_line_control(Document& doc, bool on, bool flatten, std::string_view flatten_from)
{
    if (on == doc.line_control) {
        return EditResult::success();
    }
    if (on) {
        doc.line_control = true;
        for (auto& deck : doc.decks) {
            if (deck.slides.empty()) {
                deck.slides.push_back(empty_slide(doc));
            }
        }
        if (doc.cues.empty()) {
            // A line for each slide to hold, with no words: anything here
            // would show on a box that shows cues.
            const int slides = doc.decks.empty() ? 1 : doc.decks.front().slide_count();
            for (int i = 0; i < slides; ++i) {
                Cue cue;
                cue.id = alloc_id(doc, 'c');
                doc.cues.push_back(std::move(cue));
            }
        }
        for (auto& deck : doc.decks) {
            if (deck.slide_count() == static_cast<int>(doc.cues.size())) {
                deck.line_to_slide = identity_map(deck.slide_count());
            } else {
                pad_map(deck, static_cast<int>(doc.cues.size()));
            }
        }
        return EditResult::success();
    }

    if (!can_disable_line_control(doc)) {
        if (!flatten) {
            return EditResult::fail("flatten required: slide counts differ");
        }
        const Deck* src = flatten_from.empty() ? nullptr : find_deck(doc, flatten_from);
        if (!src) {
            src = &doc.decks.front();
        }
        const int n = std::max(1, src->slide_count());
        for (auto& deck : doc.decks) {
            while (deck.slide_count() < n) {
                deck.slides.push_back(empty_slide(doc));
            }
            if (deck.slide_count() > n) {
                deck.slides.resize(static_cast<std::size_t>(n));
            }
        }
    }
    doc.line_control = false;
    doc.cues.clear();
    for (auto& deck : doc.decks) {
        if (deck.slides.empty()) {
            deck.slides.push_back(empty_slide(doc));
        }
        deck.line_to_slide = identity_map(deck.slide_count());
        deck.cue_flow.clear();
    }
    return EditResult::success();
}

std::vector<ListRow> deck_list_rows(const Document& doc, const Deck& deck)
{
    std::vector<ListRow> rows;
    const int slides = deck.slide_count();
    // Only line control lists the cues. Those past a short map are on the
    // last slide.
    std::vector<int> map;
    if (doc.line_control) {
        map = deck.line_to_slide;
        map.resize(doc.cues.size(), std::max(0, slides - 1));
    }
    // Each slide's cues in their order, then the slide.
    std::vector<std::vector<int>> on_slide(static_cast<std::size_t>(std::max(0, slides)));
    for (std::size_t c = 0; c < map.size(); ++c) {
        if (map[c] >= 0 && map[c] < slides) {
            on_slide[static_cast<std::size_t>(map[c])].push_back(static_cast<int>(c));
        }
    }
    rows.reserve(map.size() + on_slide.size());
    for (int s = 0; s < slides; ++s) {
        for (const int c : on_slide[static_cast<std::size_t>(s)]) {
            rows.push_back(ListRow{ListRowKind::Cue, c, s});
        }
        rows.push_back(ListRow{ListRowKind::Slide, -1, s});
    }
    return rows;
}

std::optional<CueSpan> span_of(const Document& doc, const Deck& deck, int slide_index)
{
    if (slide_index < 0 || slide_index >= deck.slide_count()) {
        return std::nullopt;
    }
    const int cues = static_cast<int>(doc.cues.size());
    CueSpan span;
    span.first_cue = cues;
    span.last_cue = -1;
    if (!doc.line_control) {
        if (slide_index < cues) {
            span.first_cue = slide_index;
            span.last_cue = slide_index;
        }
        return span;
    }
    const auto& map = deck.line_to_slide;
    const int last_slide = std::max(0, deck.slide_count() - 1);
    for (int c = 0; c < cues; ++c) {
        // A map shorter than the cues puts the rest on the last slide.
        const int s = c < static_cast<int>(map.size()) ? map[static_cast<std::size_t>(c)]
                                                       : last_slide;
        if (s == slide_index) {
            span.first_cue = std::min(span.first_cue, c);
            span.last_cue = c;
        }
    }
    return span;
}

} // namespace seventhslide::freeform
