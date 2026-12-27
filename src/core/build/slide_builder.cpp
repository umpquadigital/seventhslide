#include "seventhslide/build/slide_builder.hpp"

#include "seventhslide/build/title_slides.hpp"
#include "seventhslide/layout/chords.hpp"
#include "seventhslide/layout/slide_grouper.hpp"
#include "seventhslide/layout/song_key.hpp"
#include "seventhslide/model/output_library.hpp"
#include "seventhslide/model/static_media.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/theme/song_theme_pack.hpp"
#include "seventhslide/util/find.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

namespace seventhslide::build {
namespace {

[[nodiscard]] layout::BackgroundFill override_from_slide_background(
    const freeform::SlideBackground& bg)
{
    using freeform::SlideBackgroundKind;
    layout::BackgroundFill out;
    switch (bg.kind) {
    case SlideBackgroundKind::None:
        // Nothing of the background theme's: the slide paints no background,
        // and the stacks behind it show.
        break;
    case SlideBackgroundKind::Color:
        out.type = layout::BackgroundType::Color;
        out.color = bg.color.empty() ? std::string(layout::k_default_fill_color) : bg.color;
        break;
    case SlideBackgroundKind::Image:
        out.type = layout::BackgroundType::Image;
        out.image =
            model::media_ref_url(model::k_images_subdir, util::trim_view(bg.image)).value_or("");
        break;
    case SlideBackgroundKind::Video:
        out.type = layout::BackgroundType::Video;
        out.video = model::media_ref_url(model::k_videos_subdir, bg.video).value_or("");
        out.video_loop_fade_ms = bg.video_loop_fade_ms;
        break;
    }
    return out;
}

[[nodiscard]] OutputRuntime runtime_shell(const model::OutputConfig& base,
                                          const theme::ThemeSelection& sel)
{
    OutputRuntime rt;
    rt.output_id = base.id;
    rt.name = base.name;
    rt.theme = theme::resolve_theme(base, sel, theme::resolve_theme_ids(base, sel));
    return rt;
}

struct ThemeOrderSegment {
    std::string verse_order;
    theme::ThemeSelection selection;
};

[[nodiscard]] std::vector<ThemeOrderSegment> song_theme_segments(const SlideBuildInput& input)
{
    std::vector<ThemeOrderSegment> out;
    // Before the order is split, so the titles' numbers run on past a chip.
    auto order = parse::number_titles(input.song.verse_order);
    if (theme::verse_order_has_theme_chips(order)) {
        // A chip with nothing after it plays nothing, but the next one can
        // still take its picks: runs() settles them before any is skipped.
        const auto stored = theme::SongThemeMap::from_json(input.song.theme_map);
        for (auto& run : stored.runs(order)) {
            if (run.verse_order.empty()) {
                continue;
            }
            ThemeOrderSegment w;
            w.verse_order = std::move(run.verse_order);
            w.selection = input.selection;
            w.selection.content_themes = std::move(run.picks);
            out.push_back(std::move(w));
        }
        return out;
    }
    // Themes are chosen only by chips in the play order: with none, the song
    // inherits everything.
    ThemeOrderSegment w;
    w.verse_order = std::move(order);
    w.selection = input.selection;
    w.selection.content_themes = {};
    out.push_back(std::move(w));
    return out;
}

void append_layout_segment(build::LayoutResult& dst, build::LayoutResult src)
{
    const int line_off = static_cast<int>(dst.lines.size());
    const int verse_off = static_cast<int>(dst.verse_codes.size());
    for (auto& ln : src.lines) {
        ln.verse_index += verse_off;
    }
    for (auto& g : src.groups) {
        for (int& idx : g.indices) {
            idx += line_off;
        }
        if (g.owner_line >= 0) {
            g.owner_line += line_off;
        }
    }
    dst.lines.insert(dst.lines.end(),
                     std::make_move_iterator(src.lines.begin()),
                     std::make_move_iterator(src.lines.end()));
    dst.groups.insert(dst.groups.end(),
                      std::make_move_iterator(src.groups.begin()),
                      std::make_move_iterator(src.groups.end()));
    dst.verse_codes.insert(dst.verse_codes.end(),
                           src.verse_codes.begin(),
                           src.verse_codes.end());
    for (const int line : src.row_lines) {
        dst.row_lines.push_back(line >= 0 ? line + line_off : line);
    }
}

/// Theme chips layout each run on its own, so follow-lines cannot peek past a
/// chip. Fill leftover box space with later lines (still follow, not active),
/// then give the title slides that show them the next lyric group's lines.
/// ``slide_themes`` has the theme of each group.
void extend_follow_across_theme_segments(
    build::LayoutResult& layout,
    const std::vector<const theme::ResolvedTheme*>& slide_themes,
    layout::ITextMeasurer& measurer)
{
    for (std::size_t gi = 0; gi < layout.groups.size(); ++gi) {
        auto& g = layout.groups[gi];
        if (g.is_title || g.indices.empty()) {
            continue;
        }
        const auto& theme = *slide_themes[gi];
        if (theme.behavior.follow_lines <= 0 || theme.behavior.active_lines_only) {
            continue;
        }
        const int avail = std::max(1, theme.song.height);

        int used = 0;
        for (std::size_t i = 0; i < g.indices.size(); ++i) {
            const auto& ln = layout.lines[static_cast<std::size_t>(g.indices[i])];
            used += (static_cast<int>(i) < g.active_count) ? ln.active_height_px
                                                           : ln.base_height_px;
        }

        for (int next = g.indices.back() + 1; next < static_cast<int>(layout.lines.size()); ++next) {
            const auto& ln = layout.lines[static_cast<std::size_t>(next)];
            if (ln.is_title) {
                break;
            }
            const int h = build::painted_line_height_px(ln, theme, measurer)
                          + build::verse_gap_px(layout, theme.behavior, next, next - 1);
            if (used > 0 && used + h > avail) {
                break;
            }
            g.indices.push_back(next);
            used += h;
        }
    }

    for (std::size_t gi = 0; gi < layout.groups.size(); ++gi) {
        if (layout.groups[gi].is_title && build::should_show_title_upcoming(*slide_themes[gi])) {
            build::show_upcoming_on_title(layout, gi,
                                          slide_themes[gi]->behavior.active_lines_only);
        }
    }
}

/**
 * Per output, the index of the one whose slides it shows, or -1 where it
 * breaks its own.
 *
 * ``themes`` are the outputs' themes for one run of the content, and ``shows``
 * whether one shows its words. A theme's ``slide_breaks_from`` may name an
 * output whose own theme names a third: the last of such a chain that shows its
 * words leads. A chain that loops has no lead, nor has a theme that names no
 * output in ``outputs`` (one off on this computer is not built).
 */
[[nodiscard]] std::vector<int> slide_break_leads(
    const std::vector<model::OutputConfig>& outputs,
    const std::vector<const theme::ResolvedTheme*>& themes,
    bool (*shows)(const theme::ResolvedTheme&))
{
    const auto named_by = [&](std::size_t i) {
        const auto& id = themes[i]->behavior.slide_breaks_from;
        for (std::size_t o = 0; o < outputs.size(); ++o) {
            if (o != i && !id.empty() && outputs[o].id == id) {
                return o;
            }
        }
        return outputs.size();
    };
    std::vector<int> out(outputs.size(), -1);
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        int lead = -1;
        std::size_t steps = 0;
        for (auto at = named_by(i); at < outputs.size(); at = named_by(at)) {
            if (++steps >= outputs.size()) {
                lead = -1;
                break;
            }
            if (shows(*themes[at])) {
                lead = static_cast<int>(at);
            }
        }
        out[i] = lead;
    }
    return out;
}

void build_song(SlideBuildResult& result,
                const SlideBuildInput& input,
                const std::vector<model::OutputConfig>& outputs,
                layout::ITextMeasurer& measurer)
{
    const auto segments = song_theme_segments(input);

    // Each output's theme per segment; the first is also its runtime theme.
    // Runs that pick the same themes on an output share one resolving. A song
    // with no segments inherits everything.
    result.outputs.reserve(outputs.size());
    for (const auto& base : outputs) {
        if (segments.empty()) {
            auto inherit = input.selection;
            inherit.content_themes = {};
            result.outputs.push_back(runtime_shell(base, inherit));
            continue;
        }
        auto& rt = result.outputs.emplace_back();
        rt.output_id = base.id;
        rt.name = base.name;
        rt.segment_themes.reserve(segments.size());
        std::vector<theme::ThemeIds> seen;
        for (const auto& seg : segments) {
            const auto ids = theme::resolve_theme_ids(base, seg.selection);
            const auto same = std::ranges::find(seen, ids);
            rt.segment_themes.push_back(
                same != seen.end()
                    ? rt.segment_themes[static_cast<std::size_t>(same - seen.begin())]
                    : theme::resolve_theme(base, seg.selection, ids));
            seen.push_back(ids);
        }
        rt.theme = rt.segment_themes.front();
    }

    // Every output laid out together per segment: they share the rows the
    // player's cursor walks, and each line is measured once per output. The
    // chords shown are moved into the key the song is played in, or on a
    // musicians' output, the shapes played with its capo. An output showing
    // another's slides has no say in the rows.
    const build::SongChords chords{layout::song_transposition(input.song),
                                   layout::capo_shapes_transposition(input.song)};
    std::vector<std::vector<int>> leads;
    leads.reserve(segments.size());
    std::vector<std::vector<build::LayoutResult>> segment_layouts;
    segment_layouts.reserve(segments.size());
    for (std::size_t s = 0; s < segments.size(); ++s) {
        std::vector<const theme::ResolvedTheme*> themes;
        themes.reserve(outputs.size());
        for (const auto& rt : result.outputs) {
            themes.push_back(&rt.segment_themes[s]);
        }
        leads.push_back(slide_break_leads(
            outputs, themes, [](const theme::ResolvedTheme& theme) { return theme.song.shown; }));
        segment_layouts.push_back(build::compute_song_layouts(themes, measurer, input.song.lyrics,
                                                              segments[s].verse_order, chords,
                                                              leads.back()));
    }

    // Where each segment's rows start: every output has the same ones.
    std::vector<std::size_t> first_row(segments.size(), 0);
    // Per output, where each segment's slides start.
    std::vector<std::vector<int>> first_slide(outputs.size());
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        auto& rt = result.outputs[i];
        std::vector<const theme::ResolvedTheme*> slide_themes;
        for (std::size_t s = 0; s < segments.size(); ++s) {
            auto part = std::move(segment_layouts[s][i]);
            first_slide[i].push_back(static_cast<int>(rt.layout.groups.size()));
            first_row[s] = rt.layout.row_lines.size();
            rt.slide_style_index.insert(rt.slide_style_index.end(), part.groups.size(),
                                        static_cast<int>(s));
            slide_themes.insert(slide_themes.end(), part.groups.size(), &rt.segment_themes[s]);
            append_layout_segment(rt.layout, std::move(part));
        }
        extend_follow_across_theme_segments(rt.layout, slide_themes, measurer);
        rt.layout.line_to_slide =
            layout::build_line_to_slide(rt.layout.groups, rt.layout.lines.size());
    }

    // Every output has the plan's rows. Each row reads (Line Controller,
    // remote, conversions) as the line that shows exactly that row: a part
    // where some output splits the line, not the whole line one with room
    // shows across several rows.
    const std::size_t rows =
        result.outputs.empty() ? 0 : result.outputs.front().layout.row_lines.size();
    std::vector<const build::LayoutLine*> row_source(rows, nullptr);
    for (const bool exact : {true, false}) {
        for (const auto& rt : result.outputs) {
            const auto& row_lines = rt.layout.row_lines;
            std::vector<int> covers(rt.layout.lines.size(), 0);
            for (const int line : row_lines) {
                if (line >= 0) {
                    ++covers[static_cast<std::size_t>(line)];
                }
            }
            for (std::size_t r = 0; r < rows && r < row_lines.size(); ++r) {
                const int line = row_lines[r];
                if (row_source[r] != nullptr || line < 0
                    || (exact && covers[static_cast<std::size_t>(line)] != 1)) {
                    continue;
                }
                row_source[r] = &rt.layout.lines[static_cast<std::size_t>(line)];
            }
        }
    }

    std::vector<int> row_verse_indices;
    row_verse_indices.reserve(rows);
    result.player.all_lines.reserve(rows);
    result.player.all_line_labels.reserve(rows);
    // Every row of the line list is markup; the title is plain text.
    const std::string title_text = model::escape_markup_text(
        input.song.title.empty() ? "Title slide" : input.song.title);
    for (const auto* ln : row_source) {
        if (ln == nullptr) {  // not reachable: a row exists because some output shows it
            result.player.all_lines.emplace_back();
            result.player.all_line_labels.emplace_back();
            result.player.all_line_chords.emplace_back();
            row_verse_indices.push_back(-1);
            continue;
        }
        result.player.all_lines.push_back(ln->is_title ? title_text : ln->text);
        // Only where the chords sit on exactly the words the row reads.
        const bool chords_fit = !ln->is_title && !ln->chord_text.empty()
            && layout::strip_chords(ln->chord_text) == result.player.all_lines.back();
        result.player.all_line_chords.push_back(chords_fit ? ln->chord_text : std::string());
        result.player.all_line_labels.push_back(ln->label);
        row_verse_indices.push_back(ln->verse_index);
    }

    // In a segment where an output shows another's slides, it changes slide on
    // that one's rows: where it shows nothing on a row, it still goes where its
    // lead goes. Slides never go back as the rows go on.
    std::vector<std::vector<int>> row_slides;
    row_slides.reserve(outputs.size());
    for (const auto& rt : result.outputs) {
        row_slides.push_back(build::row_to_slide(rt.layout));
    }
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        auto& rt = result.outputs[i];
        rt.verse_codes = rt.layout.verse_codes;
        rt.verse_indices = row_verse_indices;
        rt.line_to_slide = row_slides[i];
        for (std::size_t s = 0; s < segments.size(); ++s) {
            const bool led = leads[s][i] >= 0;
            const std::size_t lead = led ? static_cast<std::size_t>(leads[s][i]) : i;
            const int shift = first_slide[i][s] - first_slide[lead][s];
            const std::size_t end = s + 1 < segments.size() ? first_row[s + 1] : rows;
            for (std::size_t r = first_row[s]; r < end; ++r) {
                const int before = r > 0 ? rt.line_to_slide[r - 1] : 0;
                rt.line_to_slide[r] = std::max(before, row_slides[lead][r] + shift);
            }
        }
        rt.led_slides.reserve(rt.slide_style_index.size());
        for (const int segment : rt.slide_style_index) {
            rt.led_slides.push_back(leads[static_cast<std::size_t>(segment)][i] >= 0);
        }
    }
}

void build_bible(SlideBuildResult& result,
                 const SlideBuildInput& input,
                 const std::vector<model::OutputConfig>& outputs,
                 layout::ITextMeasurer& measurer)
{
    result.outputs.reserve(outputs.size());
    for (const auto& base : outputs) {
        result.outputs.push_back(runtime_shell(base, input.selection));
    }

    // An output that shows another's slides has no say in how the verses are
    // cut.
    std::vector<const theme::ResolvedTheme*> themes;
    themes.reserve(outputs.size());
    for (const auto& rt : result.outputs) {
        themes.push_back(&rt.theme);
    }
    const auto leads = slide_break_leads(
        outputs, themes, [](const theme::ResolvedTheme& theme) { return theme.bible.shown; });
    std::vector<const theme::ResolvedTheme*> bible_themes;
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        if (themes[i]->bible.shown && leads[i] < 0) {
            bible_themes.push_back(themes[i]);
        }
    }
    const auto plan = build::plan_bible_chunks(input.bible.chapter,
                                               input.bible.verses,
                                               bible_themes,
                                               measurer);
    const int total_lines = static_cast<int>(plan.plain_lines.size());

    result.player.all_lines = plan.plain_lines;
    result.player.all_line_labels = plan.line_labels;

    // The outputs that cut their own slides first: the others show theirs,
    // whether or not they show the passage themselves (a design may show
    // only what comes next).
    for (const bool led : {false, true}) {
        for (std::size_t i = 0; i < outputs.size(); ++i) {
            if ((leads[i] >= 0) != led) {
                continue;
            }
            auto& rt = result.outputs[i];
            if (!led && !rt.theme.bible.shown) {
                set_empty_slides(rt, total_lines);
                rt.bible_plan = plan;  // for the verse tokens in its other text
                continue;
            }
            build::BibleOutputSlides slides;
            if (led) {
                const auto& lead = result.outputs[static_cast<std::size_t>(leads[i])];
                slides = build::bible_slides_following(
                    plan, lead.line_to_slide, lead.slide_count(),
                    rt.theme.bible.show_verse_numbers);
                rt.led_slides.assign(slides.slides.size(), true);
            } else {
                slides = build::build_bible_slides_for_output(rt.theme, plan, measurer);
            }
            rt.slide_texts.reserve(slides.slides.size());
            rt.slide_citations.reserve(slides.slides.size());
            for (auto& slide : slides.slides) {
                rt.slide_texts.push_back(std::move(slide.text));
                rt.slide_citations.push_back(std::move(slide.citations));
            }
            rt.line_to_slide = std::move(slides.line_to_slide);
            pad_line_to_slide(rt.line_to_slide, total_lines,
                              static_cast<int>(rt.slide_texts.size()) - 1);
            rt.bible_plan = plan;
        }
    }
}

void apply_compiled_playback(SlideBuildResult& result,
                             const SlideBuildInput& input,
                             const std::vector<model::OutputConfig>& outputs,
                             const freeform::CompiledPlayback& compiled)
{
    result.player.all_lines = compiled.lines;
    result.player.all_line_labels = compiled.line_labels;

    const int total_lines = result.player.total_lines();
    for (const auto& base : outputs) {
        auto& rt = result.outputs.emplace_back(runtime_shell(base, input.selection));
        const auto* deck =
            util::find_by(compiled.decks, rt.output_id, &freeform::CompiledDeck::output_id);
        if (deck == nullptr) {
            set_empty_slides(rt, total_lines);
            continue;
        }

        rt.line_to_slide = deck->line_to_slide;
        pad_line_to_slide(rt.line_to_slide, total_lines, static_cast<int>(deck->slides.size()) - 1);
        if (!compiled.verse_codes.empty()) {
            rt.verse_codes = compiled.verse_codes;
            rt.verse_indices = compiled.verse_indices;
            rt.verse_indices.resize(static_cast<std::size_t>(std::max(0, total_lines)), -1);
        }
        rt.compiled_slides = deck->slides;
        rt.slide_texts.assign(deck->slides.size(), "");
        if (rt.slide_texts.empty()) {
            rt.slide_texts.emplace_back();
        }
        rt.slide_bg_overrides.reserve(deck->slides.size());
        for (const auto& slide : deck->slides) {
            rt.slide_bg_overrides.push_back(override_from_slide_background(slide.background));
        }
    }
}

void build_freeform(SlideBuildResult& result,
                    const SlideBuildInput& input,
                    const std::vector<model::OutputConfig>& outputs,
                    layout::ITextMeasurer& measurer)
{
    // A deck keeps the canvas it was designed on; each output paints its deck
    // mapped onto its own canvas.
    auto fitted = input.freeform;
    freeform::fit_decks_to_canvases(fitted, output_deck_canvases(outputs));
    // Only these outputs' decks are read below; laying out the others (a
    // thumbnail builds one output of a deck made for several) is wasted.
    std::set<std::string, std::less<>> wanted;
    for (const auto& oc : outputs) {
        wanted.insert(oc.id);
    }
    apply_compiled_playback(result, input, outputs,
                            freeform::compile(std::move(fitted), &measurer, &wanted));
}

void build_empty(SlideBuildResult& result,
                 const SlideBuildInput& input,
                 const std::vector<model::OutputConfig>& outputs)
{
    for (const auto& base : outputs) {
        result.outputs.push_back(runtime_shell(base, input.selection));
    }
}

} // namespace

int OutputRuntime::slide_count() const noexcept
{
    if (!compiled_slides.empty()) {
        return static_cast<int>(compiled_slides.size());
    }
    if (!layout.groups.empty()) {
        return static_cast<int>(layout.groups.size());
    }
    if (!slide_texts.empty()) {
        return static_cast<int>(slide_texts.size());
    }
    return 0;
}

void pad_line_to_slide(std::vector<int>& line_to_slide, int total_lines, int last_slide_idx)
{
    line_to_slide.resize(static_cast<std::size_t>(std::max(0, total_lines)),
                         std::max(0, last_slide_idx));
}

void set_empty_slides(OutputRuntime& rt, int total_lines)
{
    rt.slide_texts = {""};
    rt.line_to_slide.assign(static_cast<std::size_t>(std::max(0, total_lines)), 0);
}

freeform::DeckCanvases output_deck_canvases(const std::vector<model::OutputConfig>& outputs)
{
    freeform::DeckCanvases out;
    for (const auto& oc : outputs) {
        out[oc.id] = model::output_canvas(oc);
    }
    return out;
}

SlideBuildResult build_slides(const SlideBuildInput& input, layout::ITextMeasurer& measurer)
{
    return build_slides(input, input.outputs, measurer);
}

SlideBuildResult build_slides(const SlideBuildInput& input,
                              const std::vector<model::OutputConfig>& outputs,
                              layout::ITextMeasurer& measurer)
{
    SlideBuildResult result;
    result.kind = input.selection.kind;

    switch (result.kind) {
    case BuildKind::Song:
        build_song(result, input, outputs, measurer);
        break;
    case BuildKind::Bible:
        build_bible(result, input, outputs, measurer);
        break;
    case BuildKind::Freeform:
        build_freeform(result, input, outputs, measurer);
        break;
    default:
        build_empty(result, input, outputs);
        break;
    }
    return result;
}

bool OutputRuntime::follows_breaks(int slide_index) const
{
    return slide_index >= 0 && slide_index < static_cast<int>(led_slides.size())
        && led_slides[static_cast<std::size_t>(slide_index)];
}

const theme::ResolvedTheme& OutputRuntime::theme_for_slide(int slide_index) const
{
    if (const int* segment = util::at(slide_style_index, slide_index)) {
        if (const auto* own = util::at(segment_themes, *segment)) {
            return *own;
        }
    }
    return theme;
}

}  // namespace seventhslide::build
