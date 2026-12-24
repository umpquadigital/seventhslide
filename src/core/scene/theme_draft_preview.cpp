#include "seventhslide/scene/theme_draft_preview.hpp"

#include "seventhslide/build/bible_layout.hpp"
#include "seventhslide/build/song_layout.hpp"
#include "seventhslide/canvas/layout.hpp"
#include "seventhslide/canvas/object_list.hpp"
#include "seventhslide/layout/chords.hpp"
#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/layout/song_key.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/output_config.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/parse/section_labels.hpp"
#include "seventhslide/scene/chrome_text.hpp"
#include "seventhslide/scene/paint_order.hpp"
#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/scene/scene_builder.hpp"
#include "seventhslide/scene/text_metrics.hpp"
#include "seventhslide/theme/resolved_theme.hpp"
#include "seventhslide/theme/show_values.hpp"
#include "seventhslide/theme/theme_elements.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::scene {
namespace {


// Ending of We Have This Hope - enough lines that small boxes naturally clip.
constexpr std::string_view k_sample_song_lyrics =
    "---[Verse:1]---\n"
    "[G]Soon the heavens will [C]open [G]wide,\n"
    "Christ will [D]come to claim His [G]bride.\n"
    "All the [C]universe will [G]sing,\n"
    "Halle[Em]lujah! [D]Christ is [G]King!\n"
    "We have this hope, this faith and God's great love.\n"
    "We are united in Christ.\n";

/// The sample song is in G, with a capo on 5: a theme that shows capo shapes
/// previews them, D shapes.
constexpr std::string_view k_sample_song_key = "G";
constexpr int k_sample_song_capo = 5;

// Revelation 14:6-7, New King James Version. Two verses, so a theme that runs
// verses on together previews that way.
constexpr int k_sample_bible_chapter = 14;
constexpr int k_sample_bible_first_verse = 6;
constexpr std::string_view k_sample_bible_verses[] = {
    "Then I saw another angel flying in the midst of heaven, having the "
    "everlasting gospel to preach to those who dwell on the earth— to every "
    "nation, tribe, tongue, and people—",
    "saying with a loud voice, “Fear God and give glory to Him, for the hour of "
    "His judgment has come; and worship Him who made heaven and earth, the sea "
    "and springs of water.”",
};

constexpr std::string_view k_sample_bible_ref = "Revelation 14:6-7";

/// The sample song's play order and the slide's place in it, for the indicator
/// and the section tokens. A title slide's comes before the verse.
const std::vector<std::string> k_sample_sections{"v1", "c1"};
const std::vector<std::string> k_sample_title_sections{"t1", "v1", "c1"};
constexpr SectionCursor k_sample_section{.current = 0, .next = 1};

[[nodiscard]] const std::vector<std::string>& sample_sections(theme::ElementContext context)
{
    return context == theme::ElementContext::Titles ? k_sample_title_sections : k_sample_sections;
}

/// What a picture element with no picture yet says on the designer stage.
constexpr std::string_view k_picture_stand_in = "Pick an image";

/// The style keys that belong to a theme's surface rather than its text.
constexpr const char* k_surface_keys[] = {
    "background_type",
    "background_color",
    "background_image",
    "background_video",
};

void append_plain_line(SceneTextContent& content,
                       std::string_view text,
                       SceneLineRole role = SceneLineRole::Normal,
                       const canvas::LineType& type = {})
{
    SceneTextLine line;
    line.runs = model::parse_inline_markup(text);
    line.role = role;
    line.type = type;
    content.lines.push_back(std::move(line));
}

/// The lyric lines of the sample song, without its section header or chords.
[[nodiscard]] std::vector<std::string> sample_song_lines()
{
    std::vector<std::string> lines;
    for (const auto line : util::split(k_sample_song_lyrics, "\n")) {
        if (!line.empty() && !parse::is_verse_header(line)) {
            lines.push_back(layout::lyric_without_chords(line));
        }
    }
    return lines;
}

/// What an Upcoming box previews: the sample song as if each slide showed two
/// lines, or ``follow_lines`` when lines follow - the next slide's, or the next
/// ``count``. A title slide shows none, so its next lines are the song's
/// first. Not laid out: the sample fits one slide in most boxes, which would
/// leave the box with nothing to show while it is styled.
[[nodiscard]] std::vector<std::string> sample_upcoming_lines(const theme::BodyOptions& options,
                                                             int follow_lines,
                                                             bool title_slide)
{
    const std::size_t a_slide = follow_lines > 0 ? static_cast<std::size_t>(follow_lines) : 2;
    const auto lines = sample_song_lines();
    const std::size_t want = options.upcoming_shows == theme::UpcomingShows::NextSlide
                                 ? a_slide
                                 : static_cast<std::size_t>(std::max(0, options.upcoming_count));
    const auto from = title_slide ? 0 : std::min(a_slide, lines.size() - 1);
    const auto to = std::min(lines.size(), from + want);
    return {lines.begin() + static_cast<std::ptrdiff_t>(from),
            lines.begin() + static_cast<std::ptrdiff_t>(to)};
}

/// Without a measurer there is no layout: the sample lines, one row each.
/// Following shows the first line live and, unless the theme shows the active
/// lines only, the next two following it.
[[nodiscard]] SceneTextContent sample_song_text_unwrapped(const theme::ResolvedTheme& theme,
                                                          bool follow_demo)
{
    SceneTextContent content;
    content.box = painted_box(theme.song);
    content.z = theme.song.z;
    content.chords = theme.song.chords;
    const auto lines = sample_song_lines();
    if (!(follow_demo || theme.behavior.follow_lines > 0)) {
        for (const auto& line : lines) {
            append_plain_line(content, line);
        }
        return content;
    }
    const std::size_t follow_demo_lines = theme.behavior.active_lines_only ? 1 : 3;
    for (std::size_t i = 0; i < std::min(follow_demo_lines, lines.size()); ++i) {
        if (i == 0) {
            append_plain_line(content, lines[i], SceneLineRole::Active, theme.song.active_line);
        } else {
            append_plain_line(content, lines[i], SceneLineRole::Follow, theme.song.other_lines);
        }
    }
    return content;
}

/// The sample song's first content slide, laid out and painted the way the
/// audience frame would be.
[[nodiscard]] SceneTextContent sample_song_text_laid_out(theme::ResolvedTheme theme,
                                                         bool follow_demo,
                                                         layout::ITextMeasurer& measurer)
{
    // The behavior demo shows follow lines even when the theme has none.
    if (follow_demo && theme.behavior.follow_lines <= 0) {
        theme.behavior.follow_lines = 1;
    }

    model::Song sample;
    sample.key = std::string(k_sample_song_key);
    sample.capo = k_sample_song_capo;
    sample.lyrics = std::string(k_sample_song_lyrics);
    const build::SongChords chords{layout::song_transposition(sample),
                                   layout::capo_shapes_transposition(sample)};
    const auto layout = build::compute_song_layout(theme, measurer, k_sample_song_lyrics, "v1", false, chords);

    // First content slide (skip a title slide if present).
    std::size_t group_i = 0;
    while (group_i < layout.groups.size() && layout.groups[group_i].is_title) {
        ++group_i;
    }
    if (group_i >= layout.groups.size()) {
        group_i = 0;
    }
    return build_song_slide_text(layout, theme, static_cast<int>(group_i), &measurer);
}

/// What an Upcoming box in a Bible design previews, whatever it is set to
/// show: the sample's second verse, as if the slide showed the first, with its
/// number when the theme shows them.
[[nodiscard]] std::vector<std::string> sample_bible_upcoming_lines(bool citations_shown)
{
    std::string verse(k_sample_bible_verses[1]);
    if (citations_shown) {
        verse = std::to_string(k_sample_bible_chapter) + ':'
                + std::to_string(k_sample_bible_first_verse + 1) + ' ' + verse;
    }
    return {verse};
}

[[nodiscard]] SceneTextContent sample_bible_text_unwrapped(const theme::ResolvedTheme& theme)
{
    SceneTextContent content;
    content.box = painted_box(theme.bible);
    content.z = theme.bible.z;
    append_plain_line(content, k_sample_bible_verses[0]);
    return content;
}

[[nodiscard]] SceneTextContent sample_bible_text_laid_out(const theme::ResolvedTheme& theme,
                                                          layout::ITextMeasurer& measurer)
{
    const std::vector<const theme::ResolvedTheme*> outs{&theme};
    std::vector<build::BibleVerseInput> verses;
    for (const auto verse : k_sample_bible_verses) {
        verses.push_back(build::BibleVerseInput{
            .verse_num = k_sample_bible_first_verse + static_cast<int>(verses.size()),
            .text = std::string(verse)});
    }
    const auto plan = build::plan_bible_chunks(k_sample_bible_chapter, verses, outs, measurer);
    const auto slides = build::build_bible_slides_for_output(theme, plan, measurer);
    // Same rows the audience frame gets - the editor must not show a fit the
    // output does not have.
    const auto& first = slides.slides.front();
    return build_bible_text_content(first.text, first.citations, theme, &measurer);
}

}  // namespace

std::optional<DraftContext> draft_context_from_string(std::string_view context) noexcept
{
    static constexpr util::Named<DraftContext> k_names[] = {
        {DraftContext::Song, "song"},         {DraftContext::Bible, "bible"},
        {DraftContext::Image, "image"},       {DraftContext::Video, "video"},
        {DraftContext::Web, "web"},           {DraftContext::Live, "live"},
        {DraftContext::Behavior, "behavior"}, {DraftContext::Titles, "titles"},
        {DraftContext::Background, "bg"},
    };
    static_assert(std::size(k_names) == static_cast<std::size_t>(DraftContext::Background) + 1);
    return util::find_value(k_names, context);
}

nlohmann::json isolate_text_preview_style(nlohmann::json text_style)
{
    if (!text_style.is_object()) {
        text_style = nlohmann::json::object();
    }
    for (const char* key : k_surface_keys) {
        text_style.erase(key);
    }
    text_style["background_type"] = "transparent";
    return text_style;
}

nlohmann::json text_over_background_style(nlohmann::json text_style,
                                          const nlohmann::json& bg_style)
{
    if (!text_style.is_object()) {
        text_style = nlohmann::json::object();
    }
    for (const char* key : k_surface_keys) {
        text_style.erase(key);
        if (bg_style.is_object()) {
            if (const auto it = bg_style.find(key); it != bg_style.end()) {
                text_style[key] = *it;
            }
        }
    }
    return text_style;
}

namespace {

/// Token values a card fills themed text elements with, and tests their
/// conditions on: the same fixture song / passage the sample body comes from,
/// so the copyright and reference boxes preview with real-looking content. The
/// section tokens are ``context``'s: a title slide's, a passage's or a song's.
[[nodiscard]] std::map<std::string, std::string> sample_token_pool(theme::ElementContext context,
                                                                   std::string_view output_name)
{
    model::Song song;
    song.title = "We Have This Hope";
    song.show_copyright = true;
    song.authors = {{"Wayne Hooper",
                     {{std::string(model::k_author_role_words), {}},
                      {std::string(model::k_author_role_music), {}}}}};
    song.copyright = "© 1962";
    song.ccli_song_number = "7201044";

    model::BiblePassage passage;
    passage.ref = std::string(k_sample_bible_ref);
    passage.book = "Revelation";
    passage.chapter = k_sample_bible_chapter;
    passage.verse_start = k_sample_bible_first_verse;
    passage.verse_end =
        k_sample_bible_first_verse + static_cast<int>(std::size(k_sample_bible_verses)) - 1;
    passage.version = "NKJV";

    auto values = layout::song_template_vars(song, "123456");
    values.merge(bible_ref_token_values(passage));
    // The only slide, as the elements' slide rules have it.
    values.insert({{"media-title", "Title"},
                   {"output-name", std::string(output_name)},
                   {"slide-num", "1"},
                   {"slide-count", "1"},
                   {"last-slide", "yes"},
                   {"current-verse-plays", "1"}});
    auto pool = theme::value_pool(values);
    auto sections =
        context == theme::ElementContext::Song || context == theme::ElementContext::Titles
            ? parse::section_token_values(sample_sections(context), k_sample_section.current,
                                          k_sample_section.next)
        : context == theme::ElementContext::Bible
            ? parse::section_token_values(
                  parse::format_verse_ref({k_sample_bible_chapter, passage.verse_start}),
                  parse::format_verse_ref({k_sample_bible_chapter, passage.verse_end + 1}))
            : std::map<std::string, std::string>{};
    for (auto& [name, value] : sections) {
        pool.insert_or_assign(name, std::move(value));
    }
    pool.emplace(layout::k_message_token, k_sample_message);
    return pool;
}

}  // namespace

std::optional<theme::ElementContext> element_context_of(DraftContext context) noexcept
{
    switch (context) {
    case DraftContext::Song:
    case DraftContext::Behavior:
        return theme::ElementContext::Song;
    case DraftContext::Bible:
        return theme::ElementContext::Bible;
    case DraftContext::Image:
        return theme::ElementContext::Image;
    case DraftContext::Video:
        return theme::ElementContext::Video;
    case DraftContext::Web:
        return theme::ElementContext::Web;
    case DraftContext::Live:
        return theme::ElementContext::Live;
    case DraftContext::Titles:
        return theme::ElementContext::Titles;
    case DraftContext::Background:
        break;
    }
    return std::nullopt;
}

namespace {

/// The draft frame, its text not yet measured (see build_theme_draft_frame).
[[nodiscard]] SceneFrame assemble_draft_frame(const nlohmann::json& style,
                                              DraftContext context,
                                              int canvas_width,
                                              int canvas_height,
                                              std::string_view output_name,
                                              layout::ITextMeasurer* measurer,
                                              bool designer_stage,
                                              std::string_view suppress_id)
{
    SceneFrame frame;
    frame.output_name = std::string(output_name);
    const auto canvas = geom::canvas_or_reference(canvas_width, canvas_height);
    frame.canvas_width = canvas.width;
    frame.canvas_height = canvas.height;
    frame.slide_index = 0;
    frame.is_blank = false;
    frame.is_frozen = false;

    // ``Behavior`` is the song design with the wrap / follow controls in front
    // of it, so it previews the song elements.
    const auto elements_ctx = element_context_of(context);
    // The draft, resolved the way a live build resolves a theme: elements fitted
    // to this canvas, body boxes and behaviour flags read once.
    nlohmann::json draft = style.is_object() ? style : nlohmann::json::object();
    const theme::ResolvedTheme resolved = context == DraftContext::Background
                                              ? theme::resolve_styles({}, draft, canvas)
                                              : theme::resolve_styles(draft, draft, canvas);
    frame.background = background_of(resolved);

    // The raster is the real painter, so the designer sees what the audience
    // will, every element at its own place in the stack: the sample body and
    // the stand-ins too. QML adds only selection outlines, handles, and the
    // caret - plus the one box it is typing into, which is left out of the
    // raster here.
    //
    // Tokens are the exception, and only on the designer stage: there a box
    // paints the ``{token}`` text it was authored with, because the box is
    // being edited and its source is what the designer needs to see. Filling
    // them would make the box say one thing while you look at it and another
    // the moment you click into it. A gallery thumbnail is not being edited, so
    // it keeps the sample fill and previews the finished result.
    //
    // Every element shows on the stage, whatever slides and values it is for,
    // to be edited. A card has those that show for its sample. The body is on
    // both.
    const auto append_elements = [&]() {
        if (!elements_ctx) {
            return;
        }
        // A picture not chosen yet shows where it is on the stage, the one
        // place it can be picked; a card shows what will paint, which is none.
        const auto picture_stand_in =
            designer_stage ? std::optional(PictureStandIn{k_picture_stand_in, canvas})
                           : std::nullopt;
        // A song's and a passage's designs hold Upcoming boxes.
        UpcomingSource upcoming;
        if (*elements_ctx == theme::ElementContext::Song
            || *elements_ctx == theme::ElementContext::Titles) {
            upcoming.lines = [follow_lines = resolved.behavior.follow_lines,
                              title_slide = *elements_ctx == theme::ElementContext::Titles](
                                 const theme::BodyOptions& options) {
                return sample_upcoming_lines(options, follow_lines, title_slide);
            };
        } else if (*elements_ctx == theme::ElementContext::Bible) {
            upcoming.lines = [cited = resolved.bible.show_verse_numbers](
                                 const theme::BodyOptions&) {
                return sample_bible_upcoming_lines(cited);
            };
        }
        const IndicatorSource indicators = [&sections = sample_sections(*elements_ctx)](
                                               const freeform::IndicatorLook& look) {
            return indicator_items(sections, k_sample_section, look, 0, 2);
        };
        const auto& all = resolved.elements.at(*elements_ctx);
        const auto sample = designer_stage ? std::map<std::string, std::string>{}
                                           : sample_token_pool(*elements_ctx, output_name);
        auto objects = build_theme_element_objects(
            designer_stage ? all : theme::visible_elements(all, 0, 1, sample), sample, indicators,
            false, suppress_id, picture_stand_in, upcoming);
        frame.objects.insert(frame.objects.end(), std::make_move_iterator(objects.begin()),
                             std::make_move_iterator(objects.end()));
    };

    switch (context) {
    case DraftContext::Titles:
        // Playback routes title boxes through the overlay, in place of the
        // song's opening lines; here they paint as objects like everything
        // else, so the designer can select them the same way.
        frame.mode = SceneMode::Empty;
        break;
    case DraftContext::Background:
        // Surface only. The clock is a text-theme element, so a bg preview never
        // paints one - the Freeform editor uses this image as its backdrop under
        // the document's own Clock objects.
        frame.mode = SceneMode::Empty;
        break;
    case DraftContext::Bible:
        frame.mode = SceneMode::Bible;
        if (resolved.bible.shown) {
            frame.text = measurer != nullptr ? sample_bible_text_laid_out(resolved, *measurer)
                                             : sample_bible_text_unwrapped(resolved);
        }
        break;
    case DraftContext::Image:
    case DraftContext::Video:
    case DraftContext::Web:
    case DraftContext::Live: {
        // A media frame like the one that plays, placed by the same code, so
        // its area paints at its own place among the elements. What plays
        // there is only known at showtime: a labelled stand-in takes its
        // place, on the plate the output paints.
        std::string_view label;
        if (context == DraftContext::Image) {
            frame.mode = SceneMode::Image;
            frame.image.emplace();
            label = "Picture";
        } else if (context == DraftContext::Video) {
            frame.mode = SceneMode::Video;
            frame.video.emplace();
            label = "Video";
        } else if (context == DraftContext::Web) {
            frame.mode = SceneMode::Web;
            frame.web.emplace();
            label = "Web page";
        } else {
            frame.mode = SceneMode::Live;
            frame.live.emplace();
            label = "Live video";
        }
        place_frame_media(frame, resolved);
        const auto& area = frame.image   ? frame.image->area
                           : frame.video ? frame.video->area
                           : frame.web   ? frame.web->area
                                         : frame.live->area;
        if (area.enabled) {
            const auto placed = area.on_canvas(canvas.width, canvas.height);
            SceneMediaStandIn stand_in;
            // A picture or video shows as colour bars, the area's size and
            // shape at a glance; a page or live source as the plain plate.
            stand_in.bars = frame.image.has_value() || frame.video.has_value();
            stand_in.label = stand_in_label(
                label, {.x = static_cast<double>(placed.x), .y = static_cast<double>(placed.y),
                        .w = static_cast<double>(placed.width),
                        .h = static_cast<double>(placed.height)},
                canvas);
            if (stand_in.bars) {
                // White, outlined in black, to read on every bar.
                stand_in.label.font_color = "#ffffff";
                stand_in.label.effects.text_outline = {
                    .color = "#000000",
                    .width = std::max(1.0, stand_in.label.font_size / 12.0)};
            }
            frame.media_stand_in = std::move(stand_in);
        }
        break;
    }
    case DraftContext::Song:
    case DraftContext::Behavior: {
        frame.mode = SceneMode::Song;
        const bool follow_demo = context == DraftContext::Behavior;
        // ``Behavior`` is a settings demo, not a proxy for a live slide: its wrap /
        // follow controls need the sample body even when the song context hides it.
        if (follow_demo || resolved.song.shown) {
            frame.text = measurer != nullptr
                             ? sample_song_text_laid_out(resolved, follow_demo, *measurer)
                             : sample_song_text_unwrapped(resolved, follow_demo);
        }
        break;
    }
    }
    append_elements();
    return frame;
}

}  // namespace

std::optional<DraftLayers> split_draft_layers(const SceneFrame& frame,
                                              const std::vector<theme::Element>& elements,
                                              const std::set<std::string>& lifted_ids)
{
    std::set<int> lifted_z;
    for (const auto& el : elements) {
        if (!lifted_ids.contains(el.object.id)) {
            continue;
        }
        const auto box = canvas::aabb(canvas::rect_of(el.object));
        if (box.x < 0 || box.y < 0 || box.x + box.w > frame.canvas_width
            || box.y + box.h > frame.canvas_height) {
            return std::nullopt;
        }
        lifted_z.insert(el.object.z);
    }
    // Each layer starts as the frame with nothing in its stack; the steps
    // below each go back into one of them.
    SceneFrame empty = frame;
    empty.text.reset();
    empty.overlay.boxes.clear();
    empty.objects.clear();
    empty.image.reset();
    empty.video.reset();
    empty.web.reset();
    empty.live.reset();
    empty.media_stand_in.reset();
    DraftLayers out{.under = empty, .lifted = empty, .over = empty};
    out.lifted.background = SceneBackground{};
    out.over.background = SceneBackground{};

    enum class Stage { Under, Lifted, Over };
    Stage at = Stage::Under;
    for (const auto& step : paint_order(frame)) {
        const bool lifted = step.part == PaintPart::Object
                                ? lifted_ids.contains(frame.objects[step.index].id)
                                : lifted_z.contains(step.z);
        if (lifted && at == Stage::Over) {
            return std::nullopt;
        }
        at = lifted ? Stage::Lifted : at == Stage::Under ? Stage::Under : Stage::Over;
        SceneFrame& to = at == Stage::Lifted ? out.lifted : at == Stage::Over ? out.over : out.under;
        switch (step.part) {
        case PaintPart::Body:
            to.text = frame.text;
            break;
        case PaintPart::TitleBox:
            to.overlay.boxes.push_back(frame.overlay.boxes[step.index]);
            break;
        case PaintPart::Media:
            to.image = frame.image;
            to.video = frame.video;
            to.web = frame.web;
            to.live = frame.live;
            to.media_stand_in = frame.media_stand_in;
            break;
        case PaintPart::Object:
            to.objects.push_back(frame.objects[step.index]);
            break;
        }
    }
    if (at == Stage::Under) {
        return std::nullopt;
    }
    return out;
}

SceneFrame build_theme_draft_frame(const nlohmann::json& style,
                                   DraftContext context,
                                   int canvas_width,
                                   int canvas_height,
                                   std::string_view output_name,
                                   layout::ITextMeasurer* measurer,
                                   bool designer_stage,
                                   std::string_view suppress_id)
{
    auto frame = assemble_draft_frame(style, context, canvas_width, canvas_height, output_name,
                                      measurer, designer_stage, suppress_id);
    // Measured once, like a live frame: the designer repaints this raster on
    // every drag tick.
    if (measurer != nullptr) {
        lay_out_frame_text(frame, *measurer);
    }
    return frame;
}

}  // namespace seventhslide::scene
