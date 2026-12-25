#include "seventhslide/layout/chords.hpp"

#include "seventhslide/layout/word_wrap.hpp"
#include "seventhslide/music/chord.hpp"
#include "seventhslide/music/chord_marks.hpp"
#include "seventhslide/music/key.hpp"
#include "seventhslide/music/note.hpp"
#include "seventhslide/music/transpose.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace seventhslide::layout {
namespace {

[[nodiscard]] ChordCell make_cell(
    const std::optional<std::string>& chord,
    std::string syllable,
    const model::TextStyle& style)
{
    ChordCell cell;
    cell.syllable = std::move(syllable);
    cell.style = style;
    if (chord) {
        cell.chord = music::chord_label(*chord);
    }
    return cell;
}

/// ``markup``'s plain text as ``ChordMark::at`` counts it: no line breaks.
[[nodiscard]] std::string marked_plain(std::string_view markup)
{
    std::string out = model::plain_text_lines(model::parse_markup_lines(markup));
    std::erase(out, '\n');
    return out;
}

/// Where each word of ``text`` starts.
[[nodiscard]] std::vector<std::size_t> word_starts(std::string_view text)
{
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (!util::is_space(text[i]) && (i == 0 || util::is_space(text[i - 1]))) {
            out.push_back(i);
        }
    }
    return out;
}

}  // namespace

FontStyle chord_font(const FontStyle& lyric, const ChordStyle& style)
{
    FontStyle font = lyric;
    font.size_px = lyric.size_px * clamped(style).size_pct / 100.0;
    font.bold = true;
    // A chord is named as written whatever case the words are in: Am is not AM.
    font.text_case = canvas::TextCase::None;
    return font;
}

int chord_row_px(ITextMeasurer& measurer, const FontStyle& lyric, const ChordStyle& style)
{
    const double gap = lyric.size_px * clamped(style).gap_pct / 100.0;
    const double cap = measurer.font_metrics(chord_font(lyric, style)).cap_height;
    return static_cast<int>(std::ceil(cap + gap));
}

ChordPlacement place_chord_items(std::span<const ChordLineItem> items,
                                 const FontStyle& lyric,
                                 const FontStyle& chord,
                                 ITextMeasurer& measurer)
{
    ChordPlacement out;
    const double chord_gap = measurer.measure_width(" ", chord);
    const double space_w = measurer.measure_width(" ", lyric);
    out.x.reserve(items.size());
    double x = 0.0;
    // Where the chord row is free again for the next chord.
    double chords_free_at = 0.0;
    double chord_row_end = 0.0;
    // Whether the lyric just before ``x`` is part of a word.
    bool in_word = false;
    for (const auto& item : items) {
        if (item.kind == ChordItemKind::Space) {
            out.x.push_back(x);
            x += space_w;
            in_word = false;
            continue;
        }
        const auto& syllable = item.cell.syllable;
        const auto& name = item.cell.chord;
        if (name && !name->empty()) {
            const double word_end = x;
            x = std::max(x, chords_free_at);
            if (in_word && !syllable.empty() && x - word_end >= space_w) {
                const double hyphen_w = measurer.measure_width("-", lyric);
                out.hyphens.push_back((word_end + x - hyphen_w) * 0.5);
            }
            chord_row_end = x + measurer.measure_width(*name, chord);
            chords_free_at = chord_row_end + chord_gap;
        }
        out.x.push_back(x);
        auto cell_style = item.cell.style;
        cell_style.size_pct = 100;
        x += measurer.measure_width(syllable, span_font_style(lyric, cell_style));
        in_word = in_word || !syllable.empty();
    }
    out.width = std::max(x, chord_row_end);
    return out;
}

std::vector<WrapRun> wrap_chord_items(std::span<const ChordLineItem> items,
                                      const FontStyle& lyric,
                                      const FontStyle& chord,
                                      ITextMeasurer& measurer,
                                      double max_width)
{
    auto skip_spaces = [&](std::size_t k) {
        while (k < items.size() && items[k].kind == ChordItemKind::Space) {
            ++k;
        }
        return k;
    };
    // The cells from ``k`` to the next space, and whether one has a syllable.
    auto word_from = [&](std::size_t k) {
        bool syllable = false;
        while (k < items.size() && items[k].kind == ChordItemKind::Cell) {
            syllable = syllable || !items[k].cell.syllable.empty();
            ++k;
        }
        return std::pair{k, syllable};
    };

    auto width = [&](std::size_t begin, std::size_t end) {
        return place_chord_items(items.subspan(begin, end - begin), lyric, chord, measurer).width;
    };

    std::vector<WrapRun> rows;
    std::size_t i = skip_spaces(0);
    while (i < items.size()) {
        auto [word_end, syllable] = word_from(i);
        if (word_end > i + 1 && width(i, word_end) > max_width) {
            // Too wide for any row: it breaks where its cells do.
            word_end = i + 1;
        } else if (!syllable) {
            // A chord alone before a word is played going into it: it starts
            // the word's row rather than ending the row before over nothing,
            // where the two fit a row.
            const std::size_t next = skip_spaces(word_end);
            if (const auto [next_end, next_syllable] = word_from(next);
                next_syllable && width(i, next_end) <= max_width) {
                word_end = next_end;
            }
        }
        if (rows.empty() || width(rows.back().start, word_end) > max_width) {
            rows.push_back({i, word_end});
        } else {
            rows.back().end = word_end;
        }
        i = skip_spaces(word_end);
    }
    return rows;
}

void cut_wide_syllables(std::vector<ChordLineItem>& items,
                        const FontStyle& lyric,
                        ITextMeasurer& measurer,
                        double max_width)
{
    std::vector<ChordLineItem> out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        std::vector<std::string> pieces;
        if (item.kind == ChordItemKind::Cell && !item.cell.syllable.empty()) {
            auto style = item.cell.style;
            style.size_pct = 100;
            const auto font = span_font_style(lyric, style);
            if (measurer.measure_width(item.cell.syllable, font) > max_width) {
                pieces = cut_text_to_width(
                    item.cell.syllable,
                    [&](std::string_view text) { return measurer.measure_width(text, font); },
                    max_width);
            }
        }
        if (pieces.size() <= 1) {
            if (!out.empty()) {
                out.push_back(item);
            }
            continue;
        }
        if (out.empty()) {
            out.assign(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(i));
        }
        for (std::size_t k = 0; k < pieces.size(); ++k) {
            ChordCell cell = item.cell;
            cell.syllable = std::move(pieces[k]);
            if (k > 0) {
                cell.chord.reset();
            }
            out.push_back(ChordLineItem::make_cell(std::move(cell)));
        }
    }
    // Nothing was cut unless something is in ``out``: the first cut copies
    // everything before it, the rest follows.
    if (!out.empty()) {
        items = std::move(out);
    }
}

ChordRows wrap_chord_line(ChordLine line,
                          const FontStyle& lyric,
                          const ChordStyle& style,
                          ITextMeasurer& measurer,
                          double max_width)
{
    ChordRows out;
    out.line = std::move(line);
    cut_wide_syllables(out.line.items, lyric, measurer, max_width);
    out.rows = wrap_chord_items(out.line.items, lyric, chord_font(lyric, style), measurer, max_width);
    return out;
}

ChordLine chord_line_part(const ChordLine& line, WrapRun run)
{
    run.end = std::min(run.end, line.items.size());
    ChordLine out;
    if (run.start < run.end) {
        const auto first = line.items.begin() + static_cast<std::ptrdiff_t>(run.start);
        out.items.assign(first, first + static_cast<std::ptrdiff_t>(run.end - run.start));
    }
    return out;
}

model::RichLine chord_items_lyric(std::span<const ChordLineItem> items)
{
    static const model::TextStyle k_plain;
    model::RichLine out;
    const ChordCell* last = nullptr;
    bool gap = false;
    for (const auto& item : items) {
        if (item.kind == ChordItemKind::Space) {
            gap = true;
            continue;
        }
        if (item.cell.syllable.empty()) {
            continue;
        }
        if (gap && last != nullptr) {
            // Between two cells of one style a space is in that style
            // (``<b>one two</b>``); anywhere else it is plain.
            model::append_styled(out, " ",
                                 last->style == item.cell.style ? item.cell.style : k_plain);
        }
        model::append_styled(out, item.cell.syllable, item.cell.style);
        last = &item.cell;
        gap = false;
    }
    return out;
}

bool has_chords(std::string_view text) noexcept
{
    return music::next_chord_mark(text, 0).has_value();
}

std::string strip_chords(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    music::for_each_chord_mark(
        text, [&](std::string_view words) { out += words; }, [](std::string_view) {});
    return out;
}

std::vector<music::Chord> chords_in(std::string_view text)
{
    std::vector<music::Chord> out;
    music::for_each_chord_mark(
        text, [](std::string_view) {},
        [&](std::string_view marker) {
            if (auto chord = music::parse_chord(marker)) {
                out.push_back(std::move(*chord));
            }
        });
    return out;
}

namespace {

/// ``text``, one line, with its chords moved as ``transpose_lyrics`` moves
/// them, onto ``out``; ``t`` is left written in the key of the last change
/// of key in it, what the next line's chords are moved from.
void move_chord_marks(std::string_view text, music::Transposition& t, std::string& out)
{
    if (music::pitch_mod(t.semitones) == 0) {
        out += text;
        return;
    }
    music::for_each_chord_mark(
        text, [&](std::string_view words) { out += words; },
        [&](std::string_view marker) {
            out += '[';
            if (const auto key = music::key_change_named(marker)) {
                out += music::key_change_text(music::transposed_key(*key, t.semitones, t.spelling));
                t.written = key;
            } else {
                out += music::transpose_chord_text(marker, t);
            }
            out += ']';
        });
}

}  // namespace

std::string transpose_lyrics(std::string_view lyrics, const music::Transposition& t)
{
    if (music::pitch_mod(t.semitones) == 0) {
        return std::string(lyrics);
    }
    auto moving = t;
    std::string out;
    out.reserve(lyrics.size() + 16);
    for (const auto line : util::split(lyrics, "\n")) {
        if (parse::is_verse_header(line)) {
            out += line;
        } else {
            move_chord_marks(line, moving, out);
        }
        out += '\n';
    }
    out.pop_back();
    return out;
}

std::string without_key_changes(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    music::for_each_chord_mark(
        text, [&](std::string_view words) { out += words; },
        [&](std::string_view marker) {
            // A change of key holds no '[', so only the last '[' of a mark
            // can open one; a '[' before it is a word character.
            const auto last = marker.rfind('[');
            const auto change = last == std::string_view::npos ? marker : marker.substr(last + 1);
            if (last != std::string_view::npos) {
                out += '[';
                out += marker.substr(0, last);
            }
            if (!music::key_change_named(change)) {
                out += '[';
                out += change;
                out += ']';
            }
        });
    return out;
}

std::string lyric_without_chords(std::string_view raw_line)
{
    std::string s = strip_chords(raw_line);
    const auto repeats = std::ranges::unique(s, [](char a, char b) { return a == ' ' && b == ' '; });
    s.erase(repeats.begin(), repeats.end());
    return util::trim(s);
}

std::string lyric_with_chords(std::string_view raw_line)
{
    const auto taken = take_chord_marks(raw_line);
    std::string lyric = lyric_without_chords(raw_line);
    if (taken.marks.empty()) {
        return lyric;
    }
    // Collapsing and trimming only drop spaces, so walking the two plain texts
    // side by side says where each character of the first ended up.
    const std::string before = model::plain_text_lines(model::parse_markup_lines(taken.markup));
    const std::string after = model::plain_text_lines(model::parse_markup_lines(lyric));
    std::vector<std::size_t> moved(before.size() + 1, after.size());
    std::size_t j = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        moved[i] = std::min(j, after.size());
        if (j < after.size() && before[i] == after[j]) {
            ++j;
        }
    }
    auto marks = taken.marks;
    for (auto& mark : marks) {
        mark.at = moved[std::min(mark.at, before.size())];
    }
    return put_chord_marks(lyric, marks);
}

ChordMarks take_chord_marks(std::string_view markup)
{
    ChordMarks out;
    out.markup = std::string(markup);
    if (!has_chords(markup)) {
        return out;
    }
    auto lines = model::parse_markup_lines(markup);
    std::size_t plain = 0;
    for (auto& line : lines) {
        for (auto& span : line) {
            std::string kept;
            kept.reserve(span.text.size());
            music::for_each_chord_mark(
                span.text, [&](std::string_view words) { kept += words; },
                [&](std::string_view chord) { out.marks.push_back({plain + kept.size(), std::string(chord)}); });
            plain += kept.size();
            span.text = std::move(kept);
        }
        std::erase_if(line, [](const model::TextSpan& span) { return span.text.empty(); });
    }
    if (!out.marks.empty()) {
        out.markup = model::format_markup_lines(lines);
    }
    return out;
}

std::string put_chord_marks(std::string_view markup, const std::vector<ChordMark>& marks)
{
    if (marks.empty()) {
        return std::string(markup);
    }
    auto sorted = marks;
    std::ranges::stable_sort(sorted, {}, &ChordMark::at);
    auto lines = model::parse_markup_lines(markup);
    if (lines.empty()) {
        lines.emplace_back();
    }
    auto marker = [](const ChordMark& mark) { return "[" + mark.chord + "]"; };
    std::size_t next = 0;
    std::size_t plain = 0;
    for (auto& line : lines) {
        for (auto& span : line) {
            std::string text;
            text.reserve(span.text.size() + 8);
            for (std::size_t i = 0; i < span.text.size(); ++i) {
                while (next < sorted.size() && sorted[next].at <= plain + i) {
                    text += marker(sorted[next++]);
                }
                text.push_back(span.text[i]);
            }
            plain += span.text.size();
            span.text = std::move(text);
        }
    }
    // What is left goes after the text, in the last run's style.
    auto& last = lines.back();
    if (last.empty()) {
        last.push_back({});
    }
    while (next < sorted.size()) {
        last.back().text += marker(sorted[next++]);
    }
    return model::format_markup_lines(lines);
}

std::string reword_under_chords(std::string_view markup, std::string_view words)
{
    const auto old = take_chord_marks(markup);
    if (words == old.markup) {
        return std::string(markup);
    }
    const std::string before = marked_plain(old.markup);
    if (old.marks.empty() || util::trim_view(before).empty()) {
        return std::string(words);
    }
    auto typed = take_chord_marks(words);
    const std::string after = marked_plain(typed.markup);

    // What changed lies between the start and the end the two share.
    const std::size_t most = std::min(before.size(), after.size());
    std::size_t head = 0;
    while (head < most && before[head] == after[head]) {
        ++head;
    }
    std::size_t tail = 0;
    while (tail < most - head
           && before[before.size() - 1 - tail] == after[after.size() - 1 - tail]) {
        ++tail;
    }
    const std::size_t old_end = before.size() - tail;
    const std::size_t new_end = after.size() - tail;
    const auto old_words = word_starts(before);
    const auto new_words = word_starts(after);

    // Where a chord at ``at`` goes; nowhere when its word is gone.
    const auto moved = [&](std::size_t at) -> std::optional<std::size_t> {
        if (at < head) {
            return at;
        }
        if (at >= old_end) {
            return at - old_end + new_end;
        }
        // In what changed: the same letter of the word in the same place.
        const auto word = static_cast<std::size_t>(
            std::ranges::upper_bound(old_words, at) - old_words.begin());
        if (word == 0 || word > new_words.size() || new_words[word - 1] >= new_end) {
            return std::nullopt;
        }
        const std::size_t start = new_words[word - 1];
        std::size_t to = start;
        while (to < start + (at - old_words[word - 1]) && to < after.size()
               && !util::is_space(after[to])) {
            ++to;
        }
        while (to > start && to < after.size()
               && (static_cast<unsigned char>(after[to]) & 0xC0U) == 0x80U) {
            --to;
        }
        return to;
    };
    std::vector<ChordMark> marks;
    for (const auto& mark : old.marks) {
        const auto at = moved(mark.at);
        if (at && std::ranges::find(typed.marks, *at, &ChordMark::at) == typed.marks.end()) {
            marks.push_back({*at, mark.chord});
        }
    }
    marks.insert(marks.end(), typed.marks.begin(), typed.marks.end());
    return put_chord_marks(typed.markup, marks);
}

ChordLine parse_chord_line(std::string_view line)
{
    // The one markup parser decides what is a tag: every tag styles the
    // syllables it covers and none is shown as text. ``span_of`` gives each
    // byte of the plain text the span (and so the style) it came from.
    const auto spans = model::parse_inline_markup(line);
    std::string text;
    std::vector<std::size_t> span_of;
    for (std::size_t k = 0; k < spans.size(); ++k) {
        text += spans[k].text;
        span_of.insert(span_of.end(), spans[k].text.size(), k);
    }
    static const model::TextStyle k_plain;
    auto style_at = [&](std::size_t i) -> const model::TextStyle& {
        return i < span_of.size() ? spans[span_of[i]].style : k_plain;
    };

    ChordLine result;
    std::optional<std::string> pending_chord;
    auto emit = [&](std::string syllable, const model::TextStyle& style) {
        result.items.push_back(
            ChordLineItem::make_cell(make_cell(pending_chord, std::move(syllable), style)));
        pending_chord.reset();
    };

    const std::string_view all = text;
    const auto offset = [&](std::string_view piece) { return static_cast<std::size_t>(piece.data() - all.data()); };
    const auto words = [&](std::string_view run) {
        const std::size_t base = offset(run);
        std::size_t i = 0;
        while (i < run.size()) {
            const std::size_t at = base + i;
            // A '[' with no ']' after it is a character of its own.
            if (run[i] == '[') {
                emit("[", style_at(at));
                ++i;
                continue;
            }
            // Space run
            if (util::is_space(run[i])) {
                std::size_t j = i + 1;
                while (j < run.size() && util::is_space(run[j])) {
                    ++j;
                }
                if (pending_chord) {
                    emit("", style_at(at));
                }
                result.items.push_back(ChordLineItem::space());
                i = j;
                continue;
            }
            // Word: up to a chord, a space or a change of style (each cell has one).
            std::size_t j = i + 1;
            while (j < run.size() && run[j] != '[' && !util::is_space(run[j])
                   && span_of[base + j] == span_of[at]) {
                ++j;
            }
            emit(std::string(run.substr(i, j - i)), style_at(at));
            i = j;
        }
    };
    music::for_each_chord_mark(all, words, [&](std::string_view chord) {
        if (pending_chord) {
            emit("", style_at(offset(chord) - 1));
        }
        pending_chord = std::string(chord);
    });

    if (pending_chord) {
        emit("", text.empty() ? k_plain : style_at(text.size() - 1));
    }

    while (!result.items.empty() && result.items.front().kind == ChordItemKind::Space) {
        result.items.erase(result.items.begin());
    }
    while (!result.items.empty() && result.items.back().kind == ChordItemKind::Space) {
        result.items.pop_back();
    }
    return result;
}

}  // namespace seventhslide::layout
