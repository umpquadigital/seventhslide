#include <seventhslide/scene/scene_builder.hpp>

#include "seventhslide/build/bible_layout.hpp"
#include "seventhslide/build/song_layout.hpp"

#include "seventhslide/freeform/builds.hpp"
#include "seventhslide/freeform/paint.hpp"
#include "seventhslide/layout/box_font.hpp"
#include "seventhslide/layout/chords.hpp"
#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/layout/shrink_fit.hpp"
#include "seventhslide/layout/word_wrap.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/model/transition.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/parse/section_labels.hpp"
#include "seventhslide/scene/chrome_text.hpp"
#include "seventhslide/scene/text_metrics.hpp"
#include "seventhslide/theme/show_values.hpp"
#include "seventhslide/theme/theme_elements.hpp"
#include "seventhslide/util/find.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace seventhslide::scene {

SceneBackground background_of(const theme::ResolvedTheme& theme,
                              const std::optional<layout::BackgroundFill>& fill)
{
    return fill ? *fill : theme.background;
}

namespace {

/// Where the theme puts a picture, video, page or live source on the frame.
/// The fit is the caller's: only some media take one.
[[nodiscard]] SceneMediaArea scene_area_of(const theme::MediaRect& rect) noexcept
{
    // Every field bound by name: one added to MediaRect stops this compiling
    // until it is copied here or left out on purpose.
    [[maybe_unused]] const auto& [enabled, x, y, width, height, z, fit] = rect;
    return {.enabled = rect.enabled,
            .x = rect.x,
            .y = rect.y,
            .width = rect.width,
            .height = rect.height,
            .z = rect.z};
}

/// The text theme context a frame of ``mode`` is designed and transitions
/// in; none for a Freeform (it has its own), an empty output, or audio, which
/// paints nothing and so cuts what its stack showed, as a stack cleared does.
[[nodiscard]] std::optional<theme::ElementContext> content_context_of(SceneMode mode) noexcept
{
    switch (mode) {
    case SceneMode::Song:
        return theme::ElementContext::Song;
    case SceneMode::Bible:
        return theme::ElementContext::Bible;
    case SceneMode::Image:
        return theme::ElementContext::Image;
    case SceneMode::Video:
        return theme::ElementContext::Video;
    case SceneMode::Web:
        return theme::ElementContext::Web;
    case SceneMode::Live:
        return theme::ElementContext::Live;
    case SceneMode::Audio:
    case SceneMode::Freeform:
    case SceneMode::Empty:
        break;
    }
    return std::nullopt;
}

}  // namespace

SceneTextBoxStyle painted_box(SceneTextBoxStyle box)
{
    box.line_height = layout::clamp_css_line_height(box.line_height);
    box.letter_spacing = layout::clamp_letter_spacing_px(box.letter_spacing);
    return box;
}

void place_frame_media(SceneFrame& frame, const theme::ResolvedTheme& theme)
{
    if (frame.image) {
        frame.image->area = scene_area_of(theme.image);
        frame.image->fit = theme.image.fit;
    }
    if (frame.video) {
        frame.video->area = scene_area_of(theme.video);
    }
    if (frame.web) {
        frame.web->area = scene_area_of(theme.web);
        frame.web->fit = theme.web.fit;
    }
    // A live source fills the Video area, as a video does, and its theme says
    // what shows once its signal is lost.
    if (frame.live) {
        frame.live->area = scene_area_of(theme.live);
        frame.live->clear_when_lost =
            theme.behavior.live_signal_loss == theme::LiveSignalLoss::Clear;
    }
}

layout::OverlayBox stand_in_label(std::string_view text,
                                  const canvas::BoxRect& at,
                                  geom::CanvasSize canvas)
{
    // The designer's stand-ins are 36 px on the reference canvas.
    constexpr int k_reference_size = 36;
    const auto mapping = geom::CanvasMapping::stretch(geom::k_reference_canvas, canvas);
    layout::OverlayBox box;
    static_cast<canvas::BoxRect&>(box) = at;
    box.font_family = std::string(canvas::k_default_font_family);
    box.font_size = std::max(1, mapping.font_size(k_reference_size));
    box.font_color = "#aaaaaa";
    box.text_align = "center";
    box.vertical_align = "middle";
    box.lines.push_back(model::parse_inline_markup(text));
    return box;
}

namespace {

void append_runs_line(SceneTextContent& content,
                      std::string_view text,
                      SceneLineRole role,
                      const canvas::LineType& type,
                      int margin_top_px,
                      bool wrap_continue = false)
{
    SceneTextLine line;
    line.runs = model::parse_inline_markup(text);
    line.role = role;
    line.type = type;
    line.margin_top_px = margin_top_px;
    line.wrap_continue = wrap_continue;
    content.lines.push_back(std::move(line));
}

/// ``fragments``, the rows of the line ``source`` (its text, markup or plain),
/// each a visual line. A row that starts where ``source`` has no space between
/// it and the row before continues a word cut between them.
void append_visual_fragments(SceneTextContent& content,
                             const std::vector<std::string>& fragments,
                             std::string_view source,
                             SceneLineRole role,
                             const canvas::LineType& type,
                             int margin_top_px)
{
    const std::string whole = model::plain_text(model::parse_inline_markup(source));
    std::size_t at = 0;
    for (std::size_t f = 0; f < fragments.size(); ++f) {
        append_runs_line(content,
                         fragments[f],
                         role,
                         type,
                         f == 0 ? margin_top_px : 0,
                         f > 0);
        const std::size_t after_row = at;
        while (at < whole.size() && util::is_space(whole[at])) {
            ++at;
        }
        content.lines.back().wrap_in_word = f > 0 && at == after_row && at < whole.size();
        at += model::plain_text(content.lines.back().runs).size();
    }
}

[[nodiscard]] int text_avail_w(const SceneTextBoxStyle& box) noexcept
{
    return std::max(1, box.width);
}

/// ``text`` as the rows it wraps to in ``content``'s box, set in ``type``.
/// Unwrapped without a measurer.
void append_wrapped_text(SceneTextContent& content,
                         std::string_view text,
                         SceneLineRole role,
                         const canvas::LineType& type,
                         int margin_top_px,
                         layout::ITextMeasurer* measurer)
{
    if (!measurer || text.empty()) {
        append_runs_line(content, text, role, type, margin_top_px);
        return;
    }
    const auto measure =
        layout::bind_run_measurer(*measurer, layout::make_font_style(content.box, type));
    const auto fragments = layout::wrap_marked_text_to_width(
        text, measure, static_cast<double>(text_avail_w(content.box)));
    append_visual_fragments(content, fragments, text, role, type, margin_top_px);
}

/// ``chords`` as the rows it wraps to in ``content``'s box at the size it is
/// painted at (``wrap_chord_line``, as song layout counted them), each a chord
/// row over its words. Unwrapped without a measurer.
void append_chord_rows(SceneTextContent& content,
                       const layout::ChordLine& chords,
                       SceneLineRole role,
                       const canvas::LineType& type,
                       int margin_top_px,
                       layout::ITextMeasurer* measurer)
{
    layout::ChordRows wrapped;
    if (measurer != nullptr) {
        wrapped = layout::wrap_chord_line(chords, layout::make_font_style(content.box, type),
                                          content.chords, *measurer,
                                          static_cast<double>(text_avail_w(content.box)));
    }
    if (wrapped.rows.empty()) {
        wrapped.line = chords;
        wrapped.rows.push_back({0, chords.items.size()});
    }
    for (std::size_t r = 0; r < wrapped.rows.size(); ++r) {
        SceneTextLine line;
        line.chords = layout::chord_line_part(wrapped.line, wrapped.rows[r]);
        line.runs = layout::chord_items_lyric(line.chords.items);
        line.role = role;
        line.type = type;
        line.margin_top_px = r == 0 ? margin_top_px : 0;
        line.wrap_continue = r > 0;
        line.wrap_in_word = wrapped.continues_word(r);
        line.has_chords = true;
        content.lines.push_back(std::move(line));
    }
}

void append_layout_line(SceneTextContent& content,
                        const build::LayoutLine& ln,
                        SceneLineRole role,
                        const canvas::LineType& type,
                        const canvas::LineType& baked,
                        int margin_top_px,
                        layout::ITextMeasurer* measurer,
                        bool rewrap)
{
    if (!ln.chords.items.empty()) {
        append_chord_rows(content, ln.chords, role, type, margin_top_px, measurer);
        return;
    }

    // Layout baked the fragments in ``baked``'s font (the other lines', under
    // follow-lines); a line painted in another font is wrapped again at it.
    // Follow leftovers can also come from a later theme chip; wrap with this
    // slide's box so leftover room is filled at the current font.
    const bool wrap_again = measurer != nullptr
                            && (rewrap || role == SceneLineRole::Follow
                                || layout::make_font_style(content.box, type)
                                       != layout::make_font_style(content.box, baked));
    if (!wrap_again && !ln.wrap_fragments.empty()) {
        const auto first_row = content.lines.size();
        append_visual_fragments(content, ln.wrap_fragments, ln.text, role, type, margin_top_px);
        if (ln.evened) {
            for (auto r = first_row + 1; r < content.lines.size(); ++r) {
                content.lines[r].wrap_kept = true;
            }
        }
        return;
    }

    append_wrapped_text(content, ln.text, role, type, margin_top_px, measurer);
}

}  // namespace

SceneTextContent build_song_slide_text(const build::LayoutResult& layout,
                                       const theme::ResolvedTheme& theme,
                                       int group_index,
                                       layout::ITextMeasurer* measurer,
                                       bool rewrap)
{
    SceneTextContent content;
    content.box = painted_box(theme.song);
    content.z = theme.song.z;
    content.chords = theme.song.chords;
    const auto* group = util::at(layout.groups, group_index);
    if (group == nullptr) {
        return content;
    }

    const int follow = theme.behavior.follow_lines;
    // Under follow-lines the active line and the other lines are set in their
    // own types; layout measured in the other lines' (build::song_layout).
    static const canvas::LineType k_box_type;
    const canvas::LineType& others = follow > 0 ? theme.song.other_lines : k_box_type;
    const canvas::LineType& active = follow > 0 ? theme.song.active_line : k_box_type;

    for (std::size_t i = 0; i < group->indices.size(); ++i) {
        const int idx = group->indices[i];
        const auto* ln = util::at(layout.lines, idx);
        if (ln == nullptr) {
            continue;
        }

        SceneLineRole role = SceneLineRole::Normal;
        const canvas::LineType* type = &others;
        const bool leftover =
            group->active_count < static_cast<int>(group->indices.size());
        if (follow > 0 || leftover) {
            const bool is_active = static_cast<int>(i) < group->active_count;
            role = is_active ? SceneLineRole::Active : SceneLineRole::Follow;
            if (is_active) {
                type = &active;
            }
        }

        const int margin =
            i > 0 ? build::verse_gap_px(layout, theme.behavior, idx, group->indices[i - 1]) : 0;
        append_layout_line(content, *ln, role, *type, others, margin, measurer, rewrap);
    }
    return content;
}

namespace {

[[nodiscard]] std::optional<SceneTextContent> build_song_text(
    const build::OutputRuntime& rt,
    const theme::ResolvedTheme& theme,
    int slide_index,
    layout::ITextMeasurer* measurer,
    bool rewrap)
{
    // Same contract as the passage box: the body switches off, the chrome
    // (copyright / indicator / clock) and the background stay.
    if (!theme.song.shown) {
        return std::nullopt;
    }
    auto content = build_song_slide_text(rt.layout, theme, slide_index, measurer, rewrap);
    if (content.lines.empty()) {
        return std::nullopt;
    }
    return content;
}

[[nodiscard]] std::optional<SceneTextContent> build_bible_text(
    const build::OutputRuntime& rt,
    const theme::ResolvedTheme& theme,
    int slide_index,
    layout::ITextMeasurer* measurer)
{
    if (!theme.bible.shown) {
        return std::nullopt;
    }
    if (slide_index < 0 || slide_index >= static_cast<int>(rt.slide_texts.size())) {
        return std::nullopt;
    }
    const auto slot = static_cast<std::size_t>(slide_index);
    const std::string& raw = rt.slide_texts[slot];
    if (raw.empty()) {
        return std::nullopt;
    }
    // Runtimes built outside ``build_bible`` may carry text without citations.
    static const std::vector<std::string> k_no_citations;
    const auto& citations =
        slot < rt.slide_citations.size() ? rt.slide_citations[slot] : k_no_citations;
    auto content = build_bible_text_content(raw, citations, theme, measurer);
    if (content.lines.empty()) {
        return std::nullopt;
    }
    return content;
}

/// The height ``content``'s rows take, measured.
[[nodiscard]] double text_height(SceneTextContent& content, layout::ITextMeasurer& measurer)
{
    measure_text_content(content, measurer);
    double height = 0.0;
    for (const auto& line : content.lines) {
        height += line.margin_top_px + (line.metrics ? line.metrics->height : 0.0);
    }
    return height;
}

/// ``to``'s body boxes as ``from``'s with their type scaled by ``scale``: the
/// size, the letter spacing, the follow-lines types' and verse numbers' own
/// sizes, and the gap between verses.
void scale_body_type(theme::ResolvedTheme& to, const theme::ResolvedTheme& from, double scale)
{
    to.song = from.song;
    to.bible = from.bible;
    for (canvas::TextBox* box : {static_cast<canvas::TextBox*>(&to.song),
                                 static_cast<canvas::TextBox*>(&to.bible)}) {
        box->font_size = layout::scaled_font_size(box->font_size, scale);
        box->letter_spacing *= scale;
    }
    for (canvas::LineType* type : {&to.song.active_line, &to.song.other_lines}) {
        if (type->size > 0) {
            type->size = layout::scaled_font_size(type->size, scale);
        }
    }
    if (to.bible.verse_font_size > 0) {
        to.bible.verse_font_size = layout::scaled_font_size(to.bible.verse_font_size, scale);
    }
    to.behavior.verse_gap = static_cast<int>(std::lround(from.behavior.verse_gap * scale));
}

/**
 * The body text ``build(theme, rewrap)`` makes for slide ``slide_index``. One
 * that is another output's (``OutputRuntime::follows_breaks``), and so not cut
 * to fit this one's box, whose rows run past the box is built again with the
 * type shrunk (``scale_body_type``) to the largest of the steps a text box
 * set to shrink takes that fits, its lines wrapped again at that size. The
 * steps go down from ``largest``, the largest type the text is set in.
 */
template <class Build>
[[nodiscard]] std::optional<SceneTextContent> fitted_body_text(const build::OutputRuntime& rt,
                                                               int slide_index,
                                                               const theme::ResolvedTheme& theme,
                                                               layout::ITextMeasurer* measurer,
                                                               int largest,
                                                               Build build)
{
    auto text = build(theme, false);
    if (!text || !rt.follows_breaks(slide_index) || measurer == nullptr
        || text_height(*text, *measurer) <= text->box.height) {
        return text;
    }
    const auto scales = layout::shrink_scales(largest);
    if (scales.empty()) {
        return text;
    }
    theme::ResolvedTheme smaller = theme;
    return layout::shrink_to_fit(
        scales,
        [&](double scale) {
            scale_body_type(smaller, theme, scale);
            return build(smaller, true);
        },
        [measurer](std::optional<SceneTextContent>& laid) {
            return !laid || text_height(*laid, *measurer) <= laid->box.height;
        });
}

/// Whether video object ``obj`` runs once ``plan``'s step has played: on
/// show, or once its click has come.
[[nodiscard]] bool video_plays(const canvas::Object& obj,
                               const std::string& id,
                               const freeform::StepPlan& plan)
{
    if (obj.type != canvas::ObjectType::Video) {
        return false;
    }
    return obj.video.start == canvas::VideoStart::OnShow || plan.playing_after.contains(id);
}

/// Image, video, a web page and a live source own the canvas.
[[nodiscard]] bool owns_canvas(SceneMode mode) noexcept
{
    return mode == SceneMode::Image || mode == SceneMode::Video || mode == SceneMode::Web
           || mode == SceneMode::Live;
}

/// Whether a frame's background is its background theme's: media is over plain
/// black, and a Freeform slide's is its own.
[[nodiscard]] bool shows_background_theme(SceneMode mode) noexcept
{
    return !owns_canvas(mode) && mode != SceneMode::Freeform;
}

/// How far into the change a frame's builds start: once the slide's own
/// transition (``content``) is in, unless the step stays on the slide.
[[nodiscard]] int builds_after_ms(const SceneFrameRequest& req, const model::Transition& content)
{
    return !req.within_slide && content.plays() ? content.duration_ms : 0;
}

/// Slide ``slide_index``'s plan at build step ``step``, and whether its
/// builds play (``animate``, unless the step is past the slide's last); null
/// for a slide ``rt`` has not compiled.
struct StepAt {
    const freeform::CompiledSlide* slide = nullptr;
    const freeform::StepPlan* plan = nullptr;
    bool animate = false;
};

[[nodiscard]] StepAt step_at(const build::OutputRuntime& rt, int slide_index, int step, bool animate)
{
    const auto* slide = util::at(rt.compiled_slides, slide_index);
    if (slide == nullptr) {
        return {};
    }
    const int last = static_cast<int>(slide->steps.size()) - 1;
    // Past this slide's last step (another output's slide has more): fully
    // built, and nothing plays.
    if (step > last) {
        step = last;
        animate = false;
    }
    return {slide, &slide->steps[static_cast<std::size_t>(std::max(0, step))], animate};
}

/// When the last of the builds a slide's objects play at ``step`` is done,
/// starting ``after_ms`` into the change; 0 when nothing plays.
[[nodiscard]] int builds_end_at(const build::OutputRuntime& rt,
                                int slide_index,
                                int step,
                                bool animate,
                                int after_ms)
{
    const auto at = step_at(rt, slide_index, step, animate);
    int end_ms = 0;
    if (at.slide == nullptr || !at.animate) {
        return end_ms;
    }
    for (const auto& obj : at.slide->objects) {
        if (obj.indicator) {
            continue;
        }
        for (const auto& play : at.plan->plays) {
            if (play.object_id == obj.id) {
                end_ms = std::max(end_ms, freeform::later_ms(after_ms, play.end_ms()));
            }
        }
    }
    return end_ms;
}

/// What an indicator reads of ``rt``: a song's or a Freeform item's sections.
[[nodiscard]] IndicatorSections sections_of(const build::OutputRuntime& rt)
{
    return {.codes = rt.verse_codes,
            .line_section = rt.verse_indices,
            .line_to_slide = rt.line_to_slide};
}

/// The section tokens of a theme's text boxes on ``slide_index``: a song's
/// sections, or a passage's verses. ``line_index`` is the cursor's line
/// (``SceneFrameRequest::line_index``).
[[nodiscard]] std::map<std::string, std::string> slide_section_tokens(
    const build::OutputRuntime& rt, SceneMode mode, int slide_index, int line_index)
{
    if (mode != SceneMode::Bible) {
        const auto at = section_on_slide(sections_of(rt), slide_index);
        return parse::section_token_values(rt.verse_codes, at.current, at.next);
    }
    // A long verse is several lines, each labelled with it.
    std::vector<std::string> verses;
    std::vector<int> line_verse;
    line_verse.reserve(rt.bible_plan.line_labels.size());
    for (const auto& label : rt.bible_plan.line_labels) {
        if (verses.empty() || verses.back() != label) {
            verses.push_back(label);
        }
        line_verse.push_back(static_cast<int>(verses.size()) - 1);
    }
    const IndicatorSections play{
        .codes = verses, .line_section = line_verse, .line_to_slide = rt.line_to_slide};
    // An output that shows none of the passage has a single slide for all of
    // it, so there the cursor's line gives the verse.
    const bool cut = rt.theme.bible.shown || rt.follows_breaks(slide_index);
    const auto at = cut ? section_on_slide(play, slide_index)
                        : section_at_line(play, line_index, slide_index);
    return parse::section_token_values(play.codes, at.current, at.next);
}

/// A slide's objects at build step ``step``: those shown once it has played,
/// and with ``animate`` those it plays too, each with its build, starting
/// ``after_ms`` into the change (once the slide is in). When the last build is
/// done is ``builds_end_at``'s. Section tokens are filled for ``line_index``
/// (``SceneFrameRequest::line_index``).
[[nodiscard]] std::vector<SceneObject> objects_at(const build::OutputRuntime& rt,
                                                  int slide_index,
                                                  int step,
                                                  bool animate,
                                                  int after_ms,
                                                  int line_index)
{
    const auto at = step_at(rt, slide_index, step, animate);
    if (at.slide == nullptr) {
        return {};
    }
    const int section = section_at_line(sections_of(rt), line_index, slide_index).current;
    const auto& slide = *at.slide;
    const auto& plan = *at.plan;
    std::vector<SceneObject> out;
    for (const auto& obj : slide.objects) {
        if (obj.indicator) {
            continue;  // joins the stack with its words (append_resolved_indicators)
        }
        std::vector<SceneBuild> builds;
        if (at.animate) {
            for (const auto& play : plan.plays) {
                if (play.object_id != obj.id) {
                    continue;
                }
                builds.push_back({.effect = play.animation.effect,
                                  .direction = play.animation.direction,
                                  .start_ms = freeform::later_ms(after_ms, play.start_ms),
                                  .duration_ms = play.animation.duration_ms});
            }
        }
        if (!plan.shown_after.contains(obj.id) && builds.empty()) {
            continue;
        }
        SceneObject so;
        so.z = obj.z;
        so.id = obj.id;
        so.transition = obj.transition;
        const auto words = obj.by_section.find(section);
        so.text = words != obj.by_section.end() ? words->second.text : obj.text;
        so.object = words != obj.by_section.end() ? words->second.object : obj.object;
        if (!so.text && !so.object) {
            continue;
        }
        so.builds = std::move(builds);
        so.plays = so.object && video_plays(*so.object, so.id, plan);
        out.push_back(std::move(so));
    }
    return out;
}

/// An indicator's box with its line for this frame, labels ``gap`` spaces
/// apart; no line when there is nothing to show.
[[nodiscard]] layout::OverlayBox indicator_overlay(layout::OverlayBox box,
                                                   const std::vector<IndicatorItem>& items,
                                                   double gap)
{
    if (!items.empty()) {
        box.lines.push_back(indicator_line(items, gap));
    }
    return box;
}

void append_resolved_indicators(SceneFrame& frame, const build::OutputRuntime& rt, int line_index)
{
    const auto* slide = util::at(rt.compiled_slides, frame.slide_index);
    if (slide == nullptr) {
        return;
    }
    for (const auto& obj : slide->objects) {
        if (!obj.indicator) {
            continue;
        }
        const auto items = resolve_indicator_items(
            sections_of(rt), line_index, frame.slide_index, rt.slide_count(),
            obj.indicator->look);
        auto box = indicator_overlay(obj.indicator->box, items, obj.indicator->gap);
        box.id = obj.id;
        if (box.lines.empty()) {
            continue;
        }
        // An indicator is a Freeform object like any other; its text just
        // resolves this late. It joins the stack so it keeps its z.
        SceneObject so;
        so.z = obj.z;
        so.id = obj.id;
        so.transition = obj.transition;
        so.text = std::move(box);
        // Its frame, when it has one.
        so.object = obj.object;
        frame.objects.push_back(std::move(so));
    }
    std::ranges::stable_sort(frame.objects, {}, &SceneObject::z);
}

/**
 * Rebuild ``runs`` with every marker as its own ``cite`` span.
 *
 * ``markers`` index ``plain_text(runs)``. A marker's layout space is dropped
 * because the citation's right margin is the painted gap. Body text around a
 * marker keeps its span's style.
 */
[[nodiscard]] model::RichLine restyle_citation_markers(
    const model::RichLine& runs,
    std::string_view plain,
    const std::vector<build::BibleCitationMarker>& markers,
    const model::TextStyle& cite)
{
    model::RichLine out;
    std::size_t mi = 0;
    std::size_t span_start = 0;
    for (const auto& span : runs) {
        const std::size_t span_end = span_start + span.text.size();
        const auto push_body = [&](std::size_t from, std::size_t to) {
            if (to <= from) {
                return;
            }
            model::TextSpan piece = span;
            piece.text = span.text.substr(from - span_start, to - from);
            out.push_back(std::move(piece));
        };
        std::size_t pos = span_start;
        while (pos < span_end) {
            while (mi < markers.size() && markers[mi].end() <= pos) {
                ++mi;
            }
            if (mi == markers.size() || markers[mi].offset >= span_end) {
                push_body(pos, span_end);
                break;
            }
            const auto& m = markers[mi];
            push_body(pos, m.offset);
            if (pos <= m.offset) {
                out.push_back(model::TextSpan{
                    .text = std::string(plain.substr(m.offset, m.length)), .style = cite});
            }
            pos = std::min(span_end, m.end());
        }
        span_start = span_end;
    }
    return out;
}

/// Set the markers of ``citations`` on every row in ``look``.
void apply_bible_citation_spans(SceneTextContent& content,
                                const model::TextStyle& look,
                                const std::vector<std::string>& citations)
{
    for (auto& line : content.lines) {
        const std::string plain = model::plain_text(line.runs);
        const auto markers = build::find_bible_citation_markers(plain, citations);
        if (!markers.empty()) {
            line.runs = restyle_citation_markers(line.runs, plain, markers, look);
        }
    }
}

/**
 * Slide position an element's "Show on" rule counts.
 *
 * A song's slide list interleaves two designs: title groups paint from the
 * Titles context, every other group from Song. Counting raw item slides would
 * make "First 1" in the Song design land on a slide that design never paints -
 * the designer sets 1, sees nothing, and has to know to say 2. So each context
 * counts only the slides it actually paints: "First 1" is the first lyric
 * slide, whether or not the song opens with a title.
 *
 * Non-song modes have one design for the whole item, so they count item slides.
 */
struct ContextSlidePos {
    int index = 0;
    int count = 1;
};

[[nodiscard]] ContextSlidePos context_slide_pos(const build::OutputRuntime& rt,
                                                int slide_index,
                                                bool song_mode,
                                                bool title_slide)
{
    if (!song_mode || rt.layout.groups.empty()) {
        return {slide_index, rt.slide_count()};
    }
    int index = 0;
    int count = 0;
    for (std::size_t i = 0; i < rt.layout.groups.size(); ++i) {
        if (rt.layout.groups[i].is_title != title_slide) {
            continue;
        }
        if (static_cast<int>(i) < slide_index) {
            ++index;
        }
        ++count;
    }
    return {index, std::max(1, count)};
}

/**
 * The slide number an indicator and ``{slide-num}`` show, counted among the
 * slides its design paints. Unlike ``context_slide_pos``, that includes title slides when the
 * theme's title slides are off, so no two slides share a number.
 */
[[nodiscard]] ContextSlidePos numbered_slide_pos(const build::OutputRuntime& rt, int slide_index,
                                                 bool title_design)
{
    ContextSlidePos out{0, 0};
    for (int i = 0; i < static_cast<int>(rt.layout.groups.size()); ++i) {
        if ((song_slide_context(rt, i) == theme::ElementContext::Titles) == title_design) {
            out.index += i < slide_index ? 1 : 0;
            ++out.count;
        }
    }
    return out.count > 0 ? out : ContextSlidePos{slide_index, rt.slide_count()};
}

/// Make objects of the title boxes that ignore a blank, so each is the same
/// object, holding still, in a change to a blank and back.
void lift_boxes_that_ignore_blank(SceneFrame& frame)
{
    auto& boxes = frame.overlay.boxes;
    for (auto& box : boxes) {
        if (box.ignores_blank) {
            // It changes with the slide's words, as the boxes do.
            SceneObject so;
            so.z = box.z;
            so.id = box.id;
            so.transition = frame.content_transition;
            so.ignores_blank = true;
            so.text = std::move(box);
            frame.objects.push_back(std::move(so));
        }
    }
    std::erase_if(boxes, [](const layout::OverlayBox& box) { return box.ignores_blank; });
}

/// How often the play order has come to the section on ``slide_index``, this
/// time included; 0 for a title, and for lyrics with no sections.
[[nodiscard]] std::ptrdiff_t section_plays(const build::OutputRuntime& rt, int slide_index)
{
    const int current = section_on_slide(sections_of(rt), slide_index).current;
    if (current < 0 || static_cast<std::size_t>(current) >= rt.verse_codes.size()) {
        return 0;
    }
    const auto here = rt.verse_codes.begin() + current;
    if (here->empty() || parse::is_title_code(*here)) {
        return 0;
    }
    return std::count(rt.verse_codes.begin(), here + 1, *here);
}

/// ``lines``, each broken in two wherever a filled-in value has a line break.
[[nodiscard]] std::vector<model::RichLine> split_at_line_breaks(
    const std::vector<model::RichLine>& lines)
{
    std::vector<model::RichLine> out;
    out.reserve(lines.size());
    for (const auto& line : lines) {
        out.emplace_back();
        for (const auto& span : line) {
            bool first = true;
            for (const auto part : util::split(span.text, "\n")) {
                if (!std::exchange(first, false)) {
                    out.emplace_back();
                }
                out.back().push_back({std::string(part), span.style});
            }
        }
    }
    return out;
}

}  // namespace

std::vector<SceneObject> build_theme_element_objects(
    const std::vector<theme::Element>& elements,
    const std::map<std::string, std::string>& tokens,
    const IndicatorSource& indicators,
    bool skip_static_text,
    std::string_view suppress_id,
    const std::optional<PictureStandIn>& picture_stand_in,
    const UpcomingSource& upcoming)
{
    std::vector<SceneObject> out;
    for (const auto& el : elements) {
        const auto& o = el.object;
        if (!suppress_id.empty() && o.id == suppress_id) {
            continue;
        }
        if (skip_static_text && o.type == freeform::ObjectType::Text
            && el.binding == theme::ElementBinding::Static) {
            continue;
        }
        SceneObject so;
        so.z = o.z;
        so.id = o.id;
        so.transition = o.transition;
        so.ignores_blank = el.ignore_blank;
        switch (el.binding) {
        case theme::ElementBinding::Lyrics:
        case theme::ElementBinding::BibleText:
        case theme::ElementBinding::VideoArea:
        case theme::ElementBinding::ImageArea:
        case theme::ElementBinding::WebArea:
            continue;  // projected onto the typed body fields before layout
        case theme::ElementBinding::Upcoming: {
            if (o.type != freeform::ObjectType::Text || !upcoming.lines) {
                continue;
            }
            const auto lines = upcoming.lines(el.body);
            const bool framed = canvas::paints_frame(o);
            if (lines.empty() && !framed) {
                continue;  // nothing still to come, and no frame to keep
            }
            if (!lines.empty()) {
                auto own = o;
                own.text.clear();
                auto box = freeform::text_box_from_object(own, {});
                for (const auto& line : lines) {
                    box.lines.push_back(layout::styled_line(model::parse_inline_markup(line),
                                                            o.bold, o.italic, o.underline));
                }
                box.id = o.id;
                so.text = std::move(box);
            }
            if (framed) {
                so.object = freeform::painted_object(o);
            }
            // Its lines change with the slide's words, unless it says otherwise.
            if (!o.transition.plays()) {
                so.transition = upcoming.transition;
            }
            out.push_back(std::move(so));
            continue;
        }
        case theme::ElementBinding::Countdown:
        case theme::ElementBinding::Indicator:
        case theme::ElementBinding::Static:
            break;
        }
        switch (o.type) {
        case freeform::ObjectType::Text: {
            auto box = freeform::text_box_from_object(o, {});
            if (!tokens.empty()) {
                box.lines = split_at_line_breaks(layout::fill_tokens(box.lines, tokens));
            }
            box.id = o.id;
            const bool has_text = std::ranges::any_of(
                box.lines, [](const auto& ln) { return !model::plain_text(ln).empty(); });
            if (!has_text) {
                continue;  // template resolved to nothing (song opted out, ...)
            }
            so.text = std::move(box);
            if (canvas::paints_frame(o)) {
                so.object = freeform::painted_object(o);
            }
            break;
        }
        case freeform::ObjectType::Indicator: {
            if (!indicators) {
                continue;
            }
            auto box = indicator_overlay(freeform::indicator_box(o),
                                         indicators(canvas::indicator_look(o)), o.indicator_gap);
            box.id = o.id;
            if (box.lines.empty()) {
                continue;
            }
            so.text = std::move(box);
            if (canvas::paints_frame(o)) {
                so.object = freeform::painted_object(o);
            }
            break;
        }
        case freeform::ObjectType::Clock:
            so.object = freeform::painted_object(o);
            // A theme's video countdown is told by its binding alone.
            if (el.binding == theme::ElementBinding::Countdown) {
                so.object->clock_mode = ClockMode::Countdown;
            } else if (so.object->clock_mode == ClockMode::Countdown) {
                so.object->clock_mode = ClockMode::WallClock;
            }
            break;
        case freeform::ObjectType::Image:
        case freeform::ObjectType::Video: {
            auto painted = freeform::painted_object(o);
            if (canvas::object_media_url(painted)) {
                so.object = std::move(painted);
            } else if (o.type == freeform::ObjectType::Image && picture_stand_in) {
                so.text = stand_in_label(picture_stand_in->text, o, picture_stand_in->canvas);
                so.text->rotation = o.rotation;
                so.text->id = o.id;
            } else {
                continue;
            }
            break;
        }
        case freeform::ObjectType::Shape:
            so.object = freeform::painted_object(o);
            break;
        case freeform::ObjectType::Table:
            continue;  // painted once tables land
        }
        out.push_back(std::move(so));
    }
    return out;
}

SceneTextContent build_bible_text_content(std::string_view slide_text,
                                          const std::vector<std::string>& citations,
                                          const theme::ResolvedTheme& theme,
                                          layout::ITextMeasurer* measurer)
{
    SceneTextContent content;
    content.box = painted_box(theme.bible);
    content.z = theme.bible.z;
    const auto citation_look = build::bible_citation_look(theme);
    const layout::WidthMeasurer measure = measurer != nullptr
        ? build::bible_text_measurer(layout::make_font_style(content.box, {}), citation_look,
                                     citations, *measurer,
                                     static_cast<double>(text_avail_w(content.box)))
        : layout::WidthMeasurer{};

    for (const auto piece : util::split(slide_text, "\n")) {
        if (measure && !piece.empty()) {
            // Verse text is plain, measured with its citations.
            auto rows = layout::wrap_plain_text_to_width(
                piece, measure, static_cast<double>(text_avail_w(content.box)));
            if (rows.size() <= 1) {
                rows = {std::string(piece)};
            }
            append_visual_fragments(content, rows, piece, SceneLineRole::Normal, {}, 0);
        } else {
            append_runs_line(content, piece, SceneLineRole::Normal, {}, 0);
        }
    }

    apply_bible_citation_spans(content, citation_look, citations);
    return content;
}

SceneMode scene_mode_from_build_kind(build::BuildKind kind) noexcept
{
    switch (kind) {
    case build::BuildKind::Song:
        return SceneMode::Song;
    case build::BuildKind::Bible:
        return SceneMode::Bible;
    case build::BuildKind::Freeform:
        return SceneMode::Freeform;
    case build::BuildKind::Empty:
        return SceneMode::Empty;
    }
    return SceneMode::Empty;
}

std::vector<SceneObjectVideo> object_videos_at(const build::OutputRuntime& rt, int slide_index, int step)
{
    std::vector<SceneObjectVideo> out;
    const auto* slide = util::at(rt.compiled_slides, slide_index);
    if (slide == nullptr) {
        return out;
    }
    const int last = static_cast<int>(slide->steps.size()) - 1;
    const auto& plan = slide->steps[static_cast<std::size_t>(std::clamp(step, 0, last))];
    for (const auto& obj : slide->objects) {
        if (!obj.object || obj.object->type != canvas::ObjectType::Video
            || !plan.shown_after.contains(obj.id)) {
            continue;
        }
        const auto url = canvas::object_media_url(*obj.object);
        if (!url || obj.object->filename.empty()) {
            continue;
        }
        out.push_back({.key = video_object_key(*url),
                       .filename = obj.object->filename,
                       .loop = obj.object->video.loop,
                       .mute = obj.object->video.mute,
                       .plays = video_plays(*obj.object, obj.id, plan)});
    }
    return out;
}

FrameTiming frame_timing(const SceneFrameRequest& req)
{
    const auto& rt = req.runtime;
    const int slide_index = req.slide_index >= 0 ? req.slide_index : rt.index;
    const theme::ResolvedTheme& theme = rt.theme_for_slide(slide_index);
    FrameTiming timing;
    // Each content type changes by its own context's transition; an
    // empty output (cleared) cuts.
    if (const auto ctx = content_context_of(req.mode)) {
        timing.content = theme.behavior.transition(*ctx);
    }
    timing.background =
        model::transition_from_fade(theme.background.enable_fade, theme.background.fade_duration);
    // A Freeform slide carries its own transitions, nothing of a theme's:
    // a background transition it leaves unset is a cut.
    const bool freeform_slide = slide_index >= 0
        && slide_index < static_cast<int>(rt.compiled_slides.size());
    if (freeform_slide) {
        const auto& cs = rt.compiled_slides[static_cast<std::size_t>(slide_index)];
        timing.content = cs.transition;
        timing.background = cs.background_transition.value_or(model::Transition{});
    }
    // The black that media shows is part of what it shows, so it comes and
    // goes with it: media takes no background theme to fade it any other way.
    if (owns_canvas(req.mode)) {
        timing.background = timing.content;
    }
    // A slide's builds: a step within the slide plays only its builds;
    // coming in, the slide's transition plays first, then what it comes in
    // with.
    if (freeform_slide && req.within_slide) {
        timing.content = {};
        timing.background = {};
    }
    if (req.transition) {
        timing.content = *req.transition;
        timing.background = *req.transition;
    }
    timing.builds_end_ms = builds_end_at(rt, slide_index, req.step, req.animate_step,
                                         builds_after_ms(req, timing.content));
    return timing;
}

theme::ElementContext song_slide_context(const build::OutputRuntime& rt, int slide_index)
{
    const auto* group = util::at(rt.layout.groups, slide_index);
    const bool title_slide = group != nullptr && group->is_title;
    // Whether this output paints that design is its theme's own call. With
    // ``show_title_slides`` off the slide is still there - the cue belongs to
    // the song and every output walks one line cursor - so this output simply
    // stays in its song design: the same chrome as any other slide, with an
    // empty lyrics box (or the opening lines, under follow-lines).
    return title_slide && rt.theme_for_slide(slide_index).behavior.show_title_slides
               ? theme::ElementContext::Titles
               : theme::ElementContext::Song;
}

namespace {

[[nodiscard]] bool holds_message(const SceneObject& so)
{
    if (so.text && layout::holds_message(*so.text)) {
        return true;
    }
    return so.object && so.object->type == canvas::ObjectType::Table
           && std::ranges::any_of(so.object->table.cells, [](const std::string& cell) {
                  return layout::holds_message(cell);
              });
}

/// Fill the stage message's token in ``frame``'s title text and objects. A box
/// with the token that is left with no words goes, its fill and outline too.
void show_message(SceneFrame& frame, const std::string& message)
{
    if (std::ranges::none_of(frame.objects, [](const auto& so) { return holds_message(so); })
        && std::ranges::none_of(frame.overlay.boxes,
                                [](const auto& box) { return layout::holds_message(box); })) {
        return;
    }
    const auto& before = frame.unfilled.emplace(
        SceneUnfilled{std::exchange(frame.overlay, {}), std::exchange(frame.objects, {})});
    const auto fill = [&](layout::OverlayBox& box) {
        if (!layout::holds_message(box)) {
            return true;
        }
        layout::fill_message(box, message);
        return layout::has_words(box);
    };
    for (auto box : before.overlay.boxes) {
        if (fill(box)) {
            frame.overlay.boxes.push_back(std::move(box));
        }
    }
    for (auto so : before.objects) {
        if (so.text && !fill(*so.text)) {
            continue;
        }
        if (so.object && so.object->type == canvas::ObjectType::Table) {
            for (auto& cell : so.object->table.cells) {
                if (layout::holds_message(cell)) {
                    layout::OverlayBox words;
                    words.lines = model::parse_markup_lines(cell);
                    layout::fill_message(words, message);
                    cell = model::format_markup_lines(words.lines);
                }
            }
        }
        frame.objects.push_back(std::move(so));
    }
}

}  // namespace

SceneFrame build_scene_frame(const SceneFrameRequest& req)
{
    const auto& rt = req.runtime;
    const int slide_index = req.slide_index >= 0 ? req.slide_index : rt.index;

    SceneFrame frame;
    frame.output_id = rt.output_id;
    frame.output_name = rt.name;
    const auto canvas = geom::canvas_or_reference(req.canvas_width, req.canvas_height);
    frame.canvas_width = canvas.width;
    frame.canvas_height = canvas.height;
    frame.mode = req.mode;
    frame.slide_index = std::max(0, slide_index);
    frame.transition_key = req.extras.transition_key;

    const theme::ResolvedTheme& theme = rt.theme_for_slide(slide_index);
    const auto* own_background = util::at(rt.slide_bg_overrides, slide_index);
    frame.background = background_of(theme, own_background ? *own_background : std::nullopt);
    frame.background_blanks = theme.background.blanks && shows_background_theme(req.mode);
    const auto timing = frame_timing(req);
    frame.content_transition = timing.content;
    frame.background_transition = timing.background;
    frame.builds_end_ms = timing.builds_end_ms;

    // Image, video and a web page own the canvas: the background is plain
    // black, so letterboxing never reveals a theme background behind them.
    if (owns_canvas(req.mode)) {
        frame.background.type = layout::BackgroundType::Color;
        frame.background.color = "#000000";
        frame.background.image.clear();
        frame.background.video.clear();
    }
    // Audio paints nothing, background included, so the stacks behind it show.
    if (req.mode == SceneMode::Audio) {
        frame.background = SceneBackground{};
    }

    // A title slide is designed in its own element context; the flag below picks
    // it, and the elements themselves carry placement, font and format.
    const bool title_design =
        req.mode == SceneMode::Song
        && song_slide_context(rt, slide_index) == theme::ElementContext::Titles;

    frame.image = req.extras.image;
    frame.video = req.extras.video;
    frame.web = req.extras.web;
    frame.live = req.extras.live;
    place_frame_media(frame, theme);
    frame.objects = objects_at(rt, slide_index, req.step, req.animate_step,
                               builds_after_ms(req, timing.content), req.line_index);

    // What the slide's theme has for it: the values its text shows and its
    // elements' conditions test, and the elements that show there.
    const auto element_ctx =
        title_design ? std::optional(theme::ElementContext::Titles) : content_context_of(req.mode);
    auto values = theme::value_pool(req.extras.values);
    const bool has_sections = req.mode == SceneMode::Song || req.mode == SceneMode::Bible;
    if (has_sections) {
        for (auto& [name, value] :
             slide_section_tokens(rt, req.mode, frame.slide_index, req.line_index)) {
            values.insert_or_assign(name, std::move(value));
        }
    }
    // An image folder's slides are its pictures.
    const auto picture = req.mode == SceneMode::Image && req.extras.image
                             ? std::optional(ContextSlidePos{req.extras.image->index,
                                                             std::max(1, req.extras.image->count)})
                             : std::nullopt;
    const auto pos = picture.value_or(context_slide_pos(
        rt, frame.slide_index, req.mode == SceneMode::Song, title_design));
    const auto numbered =
        picture.value_or(numbered_slide_pos(rt, frame.slide_index, title_design));
    values["output-name"] = rt.name;
    if (numbered.count > 0) {
        values["slide-num"] = std::to_string(numbered.index + 1);
        values["slide-count"] = std::to_string(numbered.count);
        values["last-slide"] = numbered.index + 1 == numbered.count ? "yes" : "";
    }
    if (req.mode == SceneMode::Song) {
        if (const auto plays = section_plays(rt, frame.slide_index); plays > 0) {
            values["current-verse-plays"] = std::to_string(plays);
        }
    }
    const auto shown = element_ctx ? theme::visible_elements(theme.elements.at(*element_ctx),
                                                             pos.index, pos.count, values)
                                   : std::vector<theme::Element>{};
    // Of several with one binding, the last is what the slide was laid out by
    // (``theme::resolve_styles``).
    const auto shows = [&](theme::ElementContext ctx, theme::ElementBinding binding,
                           ContextSlidePos at) {
        const auto& all = theme.elements.at(ctx);
        const auto last =
            std::ranges::find(all.rbegin(), all.rend(), binding, &theme::Element::binding);
        return last != all.rend() && theme::element_shows(*last, at.index, at.count, values);
    };
    auto tokens = values;
    if (has_sections && req.keep_live_tokens) {
        for (const auto& token : parse::k_section_tokens) {
            tokens.erase(std::string(token.name));
        }
    }

    switch (req.mode) {
    case SceneMode::Song: {
        // Title text shows alone. Without any, a title slide may show the
        // song's opening lines, in the song design's lyrics box: a slide of
        // the title design's, so that box's slide rule does not count it.
        if (title_design && theme.text_theme) {
            frame.overlay = layout::build_overlay_scene(theme::title_boxes(shown), values);
        }
        const bool lyrics_show =
            (!title_design || !layout::has_title_text(frame.overlay))
            && shows(theme::ElementContext::Song, theme::ElementBinding::Lyrics,
                     title_design ? ContextSlidePos{-1, 0} : pos);
        if (lyrics_show) {
            // A follow-lines active line may be larger than the box's type.
            const int largest = std::max({theme.song.font_size, theme.song.active_line.size,
                                          theme.song.other_lines.size});
            frame.text = fitted_body_text(
                rt, slide_index, theme, req.measurer, largest,
                [&](const theme::ResolvedTheme& look, bool rewrap) {
                    return build_song_text(rt, look, slide_index, req.measurer, rewrap);
                });
        }
        lift_boxes_that_ignore_blank(frame);
        break;
    }
    case SceneMode::Bible:
        if (shows(theme::ElementContext::Bible, theme::ElementBinding::BibleText, pos)) {
            // Passage rows are always wrapped at the box.
            frame.text = fitted_body_text(
                rt, slide_index, theme, req.measurer,
                std::max(theme.bible.font_size, theme.bible.verse_font_size),
                [&](const theme::ResolvedTheme& look, bool /*rewrap*/) {
                    return build_bible_text(rt, look, slide_index, req.measurer);
                });
        }
        break;
    case SceneMode::Freeform:
        append_resolved_indicators(frame, rt, req.line_index);
        break;
    // A media area that does not show leaves the black the media plays on.
    case SceneMode::Image:
        if (frame.image
            && !shows(theme::ElementContext::Image, theme::ElementBinding::ImageArea, pos)) {
            frame.image->area.enabled = false;
        }
        break;
    case SceneMode::Video:
        if (frame.video
            && !shows(theme::ElementContext::Video, theme::ElementBinding::VideoArea, pos)) {
            frame.video->area.enabled = false;
        }
        break;
    case SceneMode::Web:
        if (frame.web
            && !shows(theme::ElementContext::Web, theme::ElementBinding::WebArea, pos)) {
            frame.web->area.enabled = false;
        }
        break;
    case SceneMode::Live:
        if (frame.live
            && !shows(theme::ElementContext::Live, theme::ElementBinding::VideoArea, pos)) {
            frame.live->area.enabled = false;
        }
        break;
    case SceneMode::Audio:
    case SceneMode::Empty:
        break;
    }

    if (element_ctx) {
        // Upcoming boxes show the lines (verses) after this slide.
        UpcomingSource upcoming;
        upcoming.transition = timing.content;
        if (req.mode == SceneMode::Song) {
            upcoming.lines = [&rt, slide_index](const theme::BodyOptions& options) {
                return build::upcoming_lines(rt.layout, slide_index, options.upcoming_shows,
                                             options.upcoming_count);
            };
        } else if (req.mode == SceneMode::Bible) {
            upcoming.lines = [&rt, slide_index,
                              cited = theme.bible.show_verse_numbers](
                                 const theme::BodyOptions& options) {
                return build::bible_upcoming_lines(rt.bible_plan, rt.line_to_slide, slide_index,
                                                   options.upcoming_shows,
                                                   options.upcoming_count, cited);
            };
        }
        IndicatorSource indicators;
        if (req.mode == SceneMode::Song) {
            indicators = [&rt, numbered,
                          slide = frame.slide_index](const freeform::IndicatorLook& look) {
                // The song's whole order shows on every slide, with a verse or not.
                if (look.shows == freeform::IndicatorShows::All) {
                    return build_indicator_items(rt, slide, look.label);
                }
                return indicator_items(rt.verse_codes, section_on_slide(sections_of(rt), slide),
                                       look, numbered.index, numbered.count);
            };
        }
        auto themed = build_theme_element_objects(
            shown, tokens, indicators, title_design, {}, std::nullopt, upcoming);
        frame.objects.insert(frame.objects.end(), std::make_move_iterator(themed.begin()),
                             std::make_move_iterator(themed.end()));
        std::ranges::stable_sort(frame.objects, {}, &SceneObject::z);
    }

    if (!req.keep_live_tokens) {
        show_message(frame, req.extras.message);
    }

    // Measured once here, so every paint of this frame only draws.
    if (req.measurer != nullptr) {
        lay_out_frame_text(frame, *req.measurer);
    }
    return frame;
}

void apply_scene_blank(SceneFrame& frame, bool blank_backgrounds)
{
    frame.is_blank = true;
    if (frame.background_blanks || (blank_backgrounds && shows_background_theme(frame.mode))) {
        frame.background.type = layout::BackgroundType::Transparent;
        frame.background_blanks = true;
    }
    frame.text = std::nullopt;
    frame.overlay = {};
    const auto goes = [](const SceneObject& obj) { return !obj.ignores_blank; };
    std::erase_if(frame.objects, goes);
    if (frame.unfilled) {
        frame.unfilled->overlay = {};
        std::erase_if(frame.unfilled->objects, goes);
    }
    // Nothing is left to build: a blank goes in by the slide's transition
    // alone, not for as long as its builds took.
    frame.builds_end_ms = 0;
    frame.image = std::nullopt;
    if (std::ranges::none_of(frame.objects, [](const SceneObject& obj) {
            return obj.object && obj.object->clock_mode == ClockMode::Countdown;
        })) {
        frame.video = std::nullopt;
    }
    frame.web = std::nullopt;
    frame.live = std::nullopt;
}

}  // namespace seventhslide::scene
