#include "seventhslide/build/slide_builder.hpp"

#include "seventhslide/build/title_slides.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/layout/chords.hpp"
#include "seventhslide/layout/slide_grouper.hpp"
#include "seventhslide/layout/song_key.hpp"
#include "seventhslide/layout/word_wrap.hpp"
#include "seventhslide/model/output_library.hpp"
#include "seventhslide/model/static_media.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/parse/section_labels.hpp"
#include "seventhslide/theme/song_theme_pack.hpp"
#include "seventhslide/theme/theme_elements.hpp"
#include "seventhslide/util/find.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace seventhslide::build {
namespace {

[[nodiscard]] std::string image_fill_url(std::string_view stored)
{
    stored = util::trim_view(stored);
    if (stored.empty()) {
        return {};
    }
    if (stored.starts_with("/static/")) {
        return std::string(stored);
    }
    const auto url = model::static_media_url(model::k_images_subdir, stored);
    return url.value_or(std::string{});
}

/// A slide's video background as a ``/static/...`` URL: a library video by
/// name, or a URL already.
[[nodiscard]] std::string video_fill_url(std::string_view stored)
{
    if (stored.starts_with("/static/")) {
        return std::string(stored);
    }
    const auto url = model::static_media_url(model::k_videos_subdir, stored);
    return url.value_or(std::string{});
}

[[nodiscard]] std::optional<layout::BackgroundFill> override_from_slide_background(
    const freeform::SlideBackground& bg)
{
    using freeform::SlideBackgroundKind;
    switch (bg.kind) {
    case SlideBackgroundKind::None: {
        // Nothing of the background theme's: the slide paints no background,
        // and the stacks behind it show.
        layout::BackgroundFill out;
        out.type = layout::BackgroundType::Transparent;
        return out;
    }
    case SlideBackgroundKind::Color: {
        layout::BackgroundFill out;
        out.type = layout::BackgroundType::Color;
        out.color = bg.color.empty() ? std::string(layout::k_default_fill_color) : bg.color;
        return out;
    }
    case SlideBackgroundKind::Image: {
        layout::BackgroundFill out;
        out.type = layout::BackgroundType::Image;
        out.image = image_fill_url(bg.image);
        return out;
    }
    case SlideBackgroundKind::Video: {
        layout::BackgroundFill out;
        out.type = layout::BackgroundType::Video;
        out.video = video_fill_url(bg.video);
        return out;
    }
    }
    return std::nullopt;
}

/// Identity of the output plus the theme resolved for one segment.
struct WorkingOutput {
    std::string id;
    std::string name;
    /// The themes ``theme`` was resolved from.
    theme::ThemeIds ids;
    theme::ResolvedTheme theme;
    /// The content has a text theme of its own here (not the stock design).
    bool text_theme = false;
};

[[nodiscard]] WorkingOutput working_output(const model::OutputConfig& base,
                                           const theme::ThemeSelection& sel)
{
    WorkingOutput working;
    working.id = base.id;
    working.name = base.name;
    working.ids = theme::resolve_theme_ids(base, sel);
    working.theme = theme::resolve_theme(base, sel, working.ids);
    working.text_theme = theme::resolve_text_theme(base, sel, working.ids) != nullptr;
    return working;
}

/// ``working_output`` for ``sel``, which picks what one of ``seen`` (``base``'s
/// for other runs of the same content) picked: that one, resolved once.
[[nodiscard]] WorkingOutput working_output(const model::OutputConfig& base,
                                           const theme::ThemeSelection& sel,
                                           const std::vector<WorkingOutput>& seen)
{
    const auto ids = theme::resolve_theme_ids(base, sel);
    for (const auto& working : seen) {
        if (working.ids == ids) {
            return working;
        }
    }
    return working_output(base, sel);
}

struct ThemeOrderSegment {
    std::string chip_id;
    std::string verse_order;
    theme::ThemeSelection selection;
};

[[nodiscard]] std::vector<ThemeOrderSegment> song_theme_segments(const SlideBuildInput& input)
{
    std::vector<ThemeOrderSegment> out;
    if (theme::verse_order_has_theme_chips(input.song.verse_order)) {
        // A chip with nothing after it plays nothing, but the next one can
        // still take its picks: runs() settles them before any is skipped.
        const auto stored = theme::SongThemeMap::from_json(input.song.theme_map);
        for (auto& run : stored.runs(input.song.verse_order)) {
            if (run.segment.verse_order.empty()) {
                continue;
            }
            ThemeOrderSegment w;
            w.chip_id = std::move(run.segment.chip_id);
            w.verse_order = std::move(run.segment.verse_order);
            w.selection = input.selection;
            w.selection.content_themes = std::move(run.picks);
            out.push_back(std::move(w));
        }
        return out;
    }
    // Themes are chosen only by chips in the play order: with none, the song
    // inherits everything.
    ThemeOrderSegment w;
    w.verse_order = input.song.verse_order;
    w.selection = input.selection;
    w.selection.content_themes = {};
    out.push_back(std::move(w));
    return out;
}

/**
 * The title design this output paints on a song's title slide, if any.
 *
 * Empty when the output's theme (``working.theme``) has no Titles design, and
 * empty when it has one but its ``show_title_slides`` is off - a per-output
 * answer: the song's title cue is still there (every output walks one line
 * cursor), that output just paints its ordinary song design on it. A theme
 * with no element model paints the stock Titles design. ``next`` is the code of
 * the section after the title, for the section tokens; empty for none.
 */
[[nodiscard]] layout::OverlayScene title_overlay_for(const WorkingOutput& working,
                                                     const model::Song& song,
                                                     std::string_view ccli_licence,
                                                     std::string_view next)
{
    const auto& theme = working.theme;
    // No text theme: the stock body still lays the lyrics out, but it is not a
    // title design, so the opening lines may show on the title slide.
    if (!working.text_theme || !theme.behavior.show_title_slides) {
        return {};
    }
    theme::ElementConditions conditions;
    conditions.song_copyright = song.show_copyright;
    const auto boxes = theme::title_boxes(theme.elements, conditions);
    if (boxes.empty()) {
        return {};
    }
    auto vars = layout::song_template_vars(song, ccli_licence);
    vars.merge(parse::section_token_values("t1", next));
    return layout::build_title_overlay_scene(boxes, vars);
}

/// The section title slide ``group`` of ``layout`` shows, or -1.
[[nodiscard]] int title_section(const build::LayoutResult& layout, const layout::SlideGroup& group)
{
    const int line = group.owner_line >= 0 || group.indices.empty() ? group.owner_line
                                                                    : group.indices.front();
    return line >= 0 && static_cast<std::size_t>(line) < layout.lines.size()
               ? layout.lines[static_cast<std::size_t>(line)].verse_index
               : -1;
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

void rebuild_line_map(build::LayoutResult& layout)
{
    layout.line_to_slide = layout::build_line_to_slide(layout.groups, layout.lines.size());
}

/// Theme chips layout each run on its own, so follow-lines cannot peek past a
/// chip. Fill leftover box space with later lines (still follow, not active)
/// and refresh title-upcoming from the next lyric group.
void extend_follow_across_theme_segments(
    build::LayoutResult& layout,
    const std::vector<const theme::ResolvedTheme*>& slide_themes,
    const std::vector<layout::OverlayScene>& overlays,
    bool title_mode,
    layout::ITextMeasurer& measurer)
{
    for (std::size_t gi = 0; gi < layout.groups.size(); ++gi) {
        auto& g = layout.groups[gi];
        if (g.is_title || g.indices.empty()) {
            continue;
        }
        if (gi >= slide_themes.size() || slide_themes[gi]->behavior.follow_lines <= 0
            || slide_themes[gi]->behavior.active_lines_only) {
            continue;
        }
        const auto& theme = *slide_themes[gi];
        const int avail = std::max(1, theme.song.height);

        int used = 0;
        for (std::size_t i = 0; i < g.indices.size(); ++i) {
            const int idx = g.indices[i];
            if (idx < 0 || idx >= static_cast<int>(layout.lines.size())) {
                continue;
            }
            const auto& ln = layout.lines[static_cast<std::size_t>(idx)];
            used += (static_cast<int>(i) < g.active_count) ? ln.active_height_px
                                                           : ln.base_height_px;
        }

        int prev_idx = g.indices.back();
        int next = prev_idx + 1;
        while (next < static_cast<int>(layout.lines.size())) {
            const auto& ln = layout.lines[static_cast<std::size_t>(next)];
            if (ln.is_title) {
                break;
            }
            int h = build::painted_line_height_px(ln, theme, measurer);
            if (build::needs_verse_gap(layout, theme.behavior.fluid_slides, theme.behavior.verse_gap,
                                       next, prev_idx)) {
                h += theme.behavior.verse_gap;
            }
            if (used > 0 && used + h > avail) {
                break;
            }
            g.indices.push_back(next);
            used += h;
            prev_idx = next;
            ++next;
        }
    }

    if (!title_mode) {
        return;
    }
    for (std::size_t gi = 0; gi < layout.groups.size(); ++gi) {
        if (!layout.groups[gi].is_title) {
            continue;
        }
        const bool has_overlay = gi < overlays.size() && !overlays[gi].empty();
        if (gi < slide_themes.size()
            && build::should_show_title_upcoming(true, *slide_themes[gi], has_overlay)) {
            (void)build::show_upcoming_on_title(layout, gi,
                                                slide_themes[gi]->behavior.active_lines_only);
        }
    }
}

[[nodiscard]] OutputRuntime make_runtime_shell(WorkingOutput working)
{
    OutputRuntime rt;
    rt.output_id = std::move(working.id);
    rt.name = std::move(working.name);
    rt.theme = std::move(working.theme);
    return rt;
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
    // One working config per theme segment; each slide records which.
    struct Active {
        build::LayoutResult layout;
        std::vector<theme::ResolvedTheme> segment_themes;
        std::vector<int> slide_segment;
        /// Where each segment's slides start.
        std::vector<int> first_slide;
        std::vector<layout::OverlayScene> slide_overlays;
    };

    const auto segments = song_theme_segments(input);

    // Each output's theme per segment, resolved once. The first is also its
    // runtime theme; a song with no segments inherits everything.
    std::vector<std::vector<WorkingOutput>> workings(outputs.size());
    std::vector<WorkingOutput> shells;
    shells.reserve(outputs.size());
    // Runs that pick the same themes on an output share one resolving.
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        for (const auto& seg : segments) {
            workings[i].push_back(working_output(outputs[i], seg.selection, workings[i]));
        }
        if (!workings[i].empty()) {
            shells.push_back(workings[i].front());
            continue;
        }
        theme::ThemeSelection inherit = input.selection;
        inherit.content_themes = {};
        shells.push_back(working_output(outputs[i], inherit));
    }

    // Whether the song has a title slide at all is the song's call - the slide
    // is a line every output shares, so it cannot exist on some of them only.
    // What each output *paints* there is its own theme's call: see
    // ``title_overlay_for`` and the Titles element context.
    const bool title_mode = build::title_slide_mode_active(input.song.verse_order);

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
        for (std::size_t i = 0; i < outputs.size(); ++i) {
            themes.push_back(&workings[i][s].theme);
        }
        leads.push_back(slide_break_leads(
            outputs, themes, [](const theme::ResolvedTheme& theme) { return theme.song.shown; }));
        segment_layouts.push_back(build::compute_song_layouts(themes, measurer, input.song.lyrics,
                                                              segments[s].verse_order, title_mode,
                                                              chords, leads.back()));
    }

    // Where each segment's rows start: every output has the same ones.
    std::vector<std::size_t> first_row(segments.size(), 0);
    std::vector<Active> actives;
    actives.reserve(shells.size());
    for (std::size_t i = 0; i < shells.size(); ++i) {
        Active a;
        a.segment_themes.reserve(segments.size());

        for (std::size_t s = 0; s < segments.size(); ++s) {
            const auto& seg = segments[s];
            auto& working = workings[i][s];
            auto part = std::move(segment_layouts[s][i]);
            // The section after ``title``, which may be in a later run.
            const auto section_after = [&](int title) {
                const int own = parse::next_labelled_section(part.verse_codes, title);
                if (own >= 0) {
                    return part.verse_codes[static_cast<std::size_t>(own)];
                }
                for (std::size_t r = s + 1; r < segments.size(); ++r) {
                    const auto& codes = segment_layouts[r][i].verse_codes;
                    if (const int later = parse::next_labelled_section(codes, -1); later >= 0) {
                        return codes[static_cast<std::size_t>(later)];
                    }
                }
                return std::string();
            };
            const auto first_title = std::ranges::find_if(
                part.verse_codes, [](const auto& code) { return parse::is_title_code(code); });
            // A title the order leaves out plays before all of it.
            const auto next = section_after(
                first_title == part.verse_codes.end()
                    ? -1
                    : static_cast<int>(first_title - part.verse_codes.begin()));
            const auto overlay =
                title_overlay_for(working, input.song, input.ccli_licence_number, next);
            const bool has_overlay = !overlay.empty();
            if (title_mode) {
                build::apply_title_slide_layout(
                    part, working.theme, seg.verse_order, true, has_overlay);
            }
            auto part_overlays = layout::assign_overlay_to_title_slides(part.groups, overlay);
            // A title can play more than once, with a different section next.
            for (std::size_t g = 0; g < part.groups.size(); ++g) {
                if (!part.groups[g].is_title) {
                    continue;
                }
                const auto after = section_after(title_section(part, part.groups[g]));
                if (after != next) {
                    part_overlays[g] = title_overlay_for(working, input.song,
                                                         input.ccli_licence_number, after);
                }
            }
            const int segment = static_cast<int>(a.segment_themes.size());
            a.first_slide.push_back(static_cast<int>(a.layout.groups.size()));
            first_row[s] = a.layout.row_lines.size();
            a.slide_segment.insert(a.slide_segment.end(), part.groups.size(), segment);
            a.slide_overlays.insert(a.slide_overlays.end(),
                                    std::make_move_iterator(part_overlays.begin()),
                                    std::make_move_iterator(part_overlays.end()));
            append_layout_segment(a.layout, std::move(part));
            a.segment_themes.push_back(std::move(working.theme));
        }
        if (a.slide_overlays.size() < a.layout.groups.size()) {
            a.slide_overlays.resize(a.layout.groups.size());
        }
        std::vector<const theme::ResolvedTheme*> slide_themes;
        slide_themes.reserve(a.slide_segment.size());
        for (const int segment : a.slide_segment) {
            slide_themes.push_back(&a.segment_themes[static_cast<std::size_t>(segment)]);
        }
        extend_follow_across_theme_segments(
            a.layout, slide_themes, a.slide_overlays, title_mode, measurer);
        rebuild_line_map(a.layout);
        actives.push_back(std::move(a));
    }

    // Every output has the plan's rows. Each row reads (Line Controller,
    // remote, conversions) as the line that shows exactly that row: a part
    // where some output splits the line, not the whole line one with room
    // shows across several rows.
    const std::size_t rows = actives.empty() ? 0 : actives.front().layout.row_lines.size();
    std::vector<const build::LayoutLine*> row_source(rows, nullptr);
    for (const bool exact : {true, false}) {
        for (const auto& a : actives) {
            const auto& row_lines = a.layout.row_lines;
            std::vector<int> covers(a.layout.lines.size(), 0);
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
                row_source[r] = &a.layout.lines[static_cast<std::size_t>(line)];
            }
        }
    }

    const int total_lines = static_cast<int>(rows);
    result.player.total_lines = total_lines;
    result.player.line_cursor = 0;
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
        const bool title_row = title_mode && parse::is_title_code(ln->label);
        result.player.all_lines.push_back(title_row ? title_text : ln->text);
        // Only where the chords sit on exactly the words the row reads.
        const bool chords_fit = !title_row && !ln->chord_text.empty()
            && layout::strip_chords(ln->chord_text) == result.player.all_lines.back();
        result.player.all_line_chords.push_back(chords_fit ? ln->chord_text : std::string());
        result.player.all_line_labels.push_back(ln->label);
        row_verse_indices.push_back(ln->verse_index);
    }

    // In a segment where an output shows another's slides, it changes slide on
    // that one's rows: where it shows nothing on a row, it still goes where its
    // lead goes. Slides never go back as the rows go on.
    std::vector<std::vector<int>> row_slides;
    row_slides.reserve(actives.size());
    for (const auto& a : actives) {
        row_slides.push_back(build::row_to_slide(a.layout));
    }
    for (std::size_t i = 0; i < shells.size(); ++i) {
        OutputRuntime rt = make_runtime_shell(std::move(shells[i]));
        auto& a = actives[i];
        rt.layout = std::move(a.layout);
        rt.verse_codes = rt.layout.verse_codes;
        rt.verse_indices = row_verse_indices;
        rt.line_to_slide = row_slides[i];
        for (std::size_t s = 0; s < segments.size(); ++s) {
            const bool led = leads[s][i] >= 0;
            const std::size_t lead = led ? static_cast<std::size_t>(leads[s][i]) : i;
            const int shift = a.first_slide[s] - actives[lead].first_slide[s];
            const std::size_t end = s + 1 < segments.size() ? first_row[s + 1] : rows;
            for (std::size_t r = first_row[s]; r < end; ++r) {
                const int before = r > 0 ? rt.line_to_slide[r - 1] : 0;
                rt.line_to_slide[r] = std::max(before, row_slides[lead][r] + shift);
            }
        }
        rt.led_slides.reserve(a.slide_segment.size());
        for (const int segment : a.slide_segment) {
            rt.led_slides.push_back(leads[static_cast<std::size_t>(segment)][i] >= 0);
        }
        rt.segment_themes = std::move(a.segment_themes);
        rt.slide_style_index = std::move(a.slide_segment);
        rt.slide_overlays = std::move(a.slide_overlays);
        if (rt.slide_overlays.size() < rt.layout.groups.size()) {
            rt.slide_overlays.resize(rt.layout.groups.size());
        }
        result.outputs.push_back(std::move(rt));
    }
}

void build_bible(SlideBuildResult& result,
                 const SlideBuildInput& input,
                 const std::vector<model::OutputConfig>& outputs,
                 layout::ITextMeasurer& measurer)
{
    std::vector<WorkingOutput> workings;
    workings.reserve(outputs.size());
    for (const auto& base : outputs) {
        workings.push_back(working_output(base, input.selection));
    }

    // An output that shows another's slides has no say in how the verses are
    // cut.
    std::vector<const theme::ResolvedTheme*> themes;
    themes.reserve(workings.size());
    for (const auto& working : workings) {
        themes.push_back(&working.theme);
    }
    const auto leads = slide_break_leads(
        outputs, themes, [](const theme::ResolvedTheme& theme) { return theme.bible.shown; });
    std::vector<const theme::ResolvedTheme*> bible_themes;
    for (std::size_t i = 0; i < workings.size(); ++i) {
        if (workings[i].theme.bible.shown && leads[i] < 0) {
            bible_themes.push_back(&workings[i].theme);
        }
    }
    const auto plan = build::plan_bible_chunks(input.bible.chapter,
                                               input.bible.verses,
                                               bible_themes,
                                               measurer);
    const int total_lines = static_cast<int>(plan.plain_lines.size());

    result.player.total_lines = total_lines;
    result.player.all_lines = plan.plain_lines;
    result.player.all_line_labels = plan.line_labels;
    result.player.line_cursor = 0;

    // The outputs that cut their own slides first: the others show theirs,
    // whether or not they show the passage themselves (a design may show
    // only what comes next).
    std::vector<OutputRuntime> runtimes(workings.size());
    for (const bool led : {false, true}) {
        for (std::size_t i = 0; i < workings.size(); ++i) {
            if ((leads[i] >= 0) != led) {
                continue;
            }
            const auto& working = workings[i];
            OutputRuntime& rt = runtimes[i];
            rt = make_runtime_shell(working);
            if (!led && !working.theme.bible.shown) {
                set_empty_slides(rt, total_lines);
                rt.bible_plan = plan;  // for the verse tokens in its other text
                continue;
            }
            build::BibleOutputSlides slides;
            if (led) {
                const auto& lead = runtimes[static_cast<std::size_t>(leads[i])];
                slides = build::bible_slides_following(
                    plan, lead.line_to_slide, lead.slide_count(),
                    build::bible_citation_style(working.theme).shown);
                rt.led_slides.assign(slides.slides.size(), true);
            } else {
                slides = build::build_bible_slides_for_output(working.theme, plan, measurer);
            }
            rt.slide_texts.reserve(slides.slides.size());
            rt.slide_citations.reserve(slides.slides.size());
            for (auto& slide : slides.slides) {
                rt.slide_texts.push_back(std::move(slide.text));
                rt.slide_citations.push_back(std::move(slide.citations));
            }
            rt.line_to_slide = std::move(slides.line_to_slide);
            pad_line_to_slide(rt.line_to_slide, total_lines,
                              std::max(0, static_cast<int>(rt.slide_texts.size()) - 1));
            rt.bible_plan = plan;
        }
    }
    for (auto& rt : runtimes) {
        result.outputs.push_back(std::move(rt));
    }
}

[[nodiscard]] const freeform::CompiledDeck* find_compiled_deck(
    const freeform::CompiledPlayback& compiled,
    std::string_view output_id)
{
    return util::find_by(compiled.decks, output_id, &freeform::CompiledDeck::output_id);
}


void apply_compiled_playback(SlideBuildResult& result,
                             const SlideBuildInput& input,
                             const std::vector<model::OutputConfig>& outputs,
                             const freeform::CompiledPlayback& compiled)
{
    result.player.total_lines = static_cast<int>(compiled.lines.size());
    result.player.all_lines = compiled.lines;
    result.player.all_line_labels = compiled.line_labels;
    result.player.line_cursor = 0;

    theme::ThemeSelection sel = input.selection;
    // A library song or bible retargeted through a Freeform build is resolved
    // as Freeform: it takes no theme. A rundown row keeps its own kind so the
    // service's picks for that kind still apply.
    if (sel.kind != model::ContentKind::Freeform && !sel.from_service) {
        sel.kind = model::ContentKind::Freeform;
    }
    // Freeform fill is per-slide: neither the item's themes nor a song's
    // theme chips apply.
    sel.content_themes = {};

    const int total_lines = result.player.total_lines;
    for (const auto& base : outputs) {
        OutputRuntime rt = make_runtime_shell(working_output(base, sel));
        rt.verse_codes.clear();
        rt.verse_indices.clear();

        const auto* deck = find_compiled_deck(compiled, rt.output_id);
        if (deck == nullptr) {
            set_empty_slides(rt, total_lines);
            result.outputs.push_back(std::move(rt));
            continue;
        }

        rt.line_to_slide = deck->line_to_slide;
        pad_line_to_slide(rt.line_to_slide, total_lines,
                          std::max(0, static_cast<int>(deck->slides.size()) - 1));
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
        rt.slide_overlays.clear();
        rt.slide_bg_overrides.clear();
        rt.slide_overlays.reserve(deck->slides.size());
        rt.slide_bg_overrides.reserve(deck->slides.size());
        for (const auto& slide : deck->slides) {
            // Freeform text boxes are objects, not theme overlay: they belong to
            // the z-ordered object stack so they can sit above or below a shape.
            // ``slide_overlays`` stays empty here and keeps its one job -
            // song / bible title-slide overlays.
            rt.slide_overlays.emplace_back();
            rt.slide_bg_overrides.push_back(override_from_slide_background(slide.background));
        }
        if (rt.slide_overlays.empty()) {
            rt.slide_overlays.emplace_back();
        }
        if (rt.slide_bg_overrides.size() < rt.slide_overlays.size()) {
            rt.slide_bg_overrides.resize(rt.slide_overlays.size());
        }
        result.outputs.push_back(std::move(rt));
    }
}

void build_freeform(SlideBuildResult& result,
                    const SlideBuildInput& input,
                    const std::vector<model::OutputConfig>& outputs,
                    layout::ITextMeasurer& measurer)
{
    // A deck keeps the canvas it was designed on; each output paints its deck
    // mapped onto its own canvas. Copy the document only when a deck moves.
    const auto canvases = output_deck_canvases(outputs);
    // Only these outputs' decks are read below; laying out the others (a
    // thumbnail builds one output of a deck made for several) is wasted.
    std::set<std::string, std::less<>> wanted;
    for (const auto& oc : outputs) {
        wanted.insert(oc.id);
    }
    if (freeform::decks_fit_canvases(input.freeform.document, canvases)) {
        apply_compiled_playback(result, input, outputs,
                                freeform::compile(input.freeform.document, &measurer, &wanted));
        return;
    }
    auto fitted = input.freeform.document;
    freeform::fit_decks_to_canvases(fitted, canvases);
    apply_compiled_playback(result, input, outputs, freeform::compile(fitted, &measurer, &wanted));
}

void build_empty(SlideBuildResult& result,
                 const SlideBuildInput& input,
                 const std::vector<model::OutputConfig>& outputs)
{
    result.player = {};
    for (const auto& base : outputs) {
        // Image / video / divider all land here; only the media context has
        // anything to fold, and a divider simply has no areas to place.
        OutputRuntime rt = make_runtime_shell(working_output(base, input.selection));
        // Cleared: no slides (media / divider).
        rt.slide_texts.clear();
        rt.line_to_slide.clear();
        rt.slide_overlays.clear();
        rt.slide_bg_overrides.clear();
        result.outputs.push_back(std::move(rt));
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
    if (total_lines < 0) {
        total_lines = 0;
    }
    const int last = std::max(0, last_slide_idx);
    while (static_cast<int>(line_to_slide.size()) < total_lines) {
        line_to_slide.push_back(last);
    }
    if (static_cast<int>(line_to_slide.size()) > total_lines) {
        line_to_slide.resize(static_cast<std::size_t>(total_lines));
    }
}

void set_empty_slides(OutputRuntime& rt, int total_lines)
{
    rt.layout = {};
    rt.slide_texts = {""};
    rt.slide_citations.clear();
    rt.line_to_slide.assign(static_cast<std::size_t>(std::max(0, total_lines)), 0);
    rt.verse_codes.clear();
    rt.verse_indices.clear();
    rt.slide_overlays = {layout::OverlayScene{}};
    rt.slide_bg_overrides.clear();
    rt.compiled_slides.clear();
    rt.led_slides.clear();
    rt.index = 0;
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
    result.kind = input.kind;

    switch (input.kind) {
    case BuildKind::Song:
        if (outputs.empty()) {
            build_empty(result, input, outputs);
            result.kind = BuildKind::Song;
        } else {
            build_song(result, input, outputs, measurer);
        }
        break;
    case BuildKind::Bible:
        build_bible(result, input, outputs, measurer);
        break;
    case BuildKind::Freeform:
        build_freeform(result, input, outputs, measurer);
        break;
    case BuildKind::Empty:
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
    if (slide_index >= 0 && slide_index < static_cast<int>(slide_style_index.size())) {
        const int segment = slide_style_index[static_cast<std::size_t>(slide_index)];
        if (segment >= 0 && segment < static_cast<int>(segment_themes.size())) {
            return segment_themes[static_cast<std::size_t>(segment)];
        }
    }
    return theme;
}

}  // namespace seventhslide::build
