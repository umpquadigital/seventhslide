#pragma once

// Text-theme elements: a text theme's design is a list of canvas objects per
// design context, exactly like a Freeform slide.
//
// Two things a Freeform object does not need and a theme element does:
//   - ``binding`` - what fills it at showtime (its own text, the song body,
//                      the passage body, the live video rectangle, ...)
//   - ``visibility`` and ``conditions`` - which slides of the current item it
//                      appears on

#include "seventhslide/canvas/property_value.hpp"
#include "seventhslide/freeform/document.hpp"
#include "seventhslide/freeform/limits.hpp"
#include "seventhslide/geom/canvas.hpp"
#include "seventhslide/layout/chord_style.hpp"
#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/theme/conditions.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::theme {

/// Style key holding the whole element model (one object, one list per context).
inline constexpr std::string_view k_elements_key = "elements";

/// The stock copyright element's text. ``{-token}`` drops the whole line when
/// that field is blank (same rules as title overlays).
inline constexpr std::string_view k_default_copyright_template =
    "{-authors}\n{-copyright}\nCCLI License #{-ccli-license}";

/// The stock Bible reference element's text.
inline constexpr std::string_view k_default_bible_ref_template =
    "{-reference}\n{-version}";

/// Each content type is designed in a context of its own, with its own
/// elements and settings, and nothing set in one reaches another. Each
/// context belongs to one kind of text theme (theme_kind.hpp): Song and
/// Titles to song themes, Bible to Bible themes, the rest to media themes.
/// Titles is the design of a song's title slides, which are Song slides for
/// everything but their elements. Audio is not a context: it paints nothing,
/// and its fades are each output's own (``model::AudioFades``).
enum class ElementContext {
    Song,
    Bible,
    Image,
    Video,
    Web,
    Live,
    Titles,
};

inline constexpr util::Named<ElementContext> k_element_context_names[] = {
    {ElementContext::Song, "song"},
    {ElementContext::Bible, "bible"},
    {ElementContext::Image, "image"},
    {ElementContext::Video, "video"},
    {ElementContext::Web, "web"},
    {ElementContext::Live, "live"},
    {ElementContext::Titles, "titles"},
};
static_assert(std::size(k_element_context_names)
              == static_cast<std::size_t>(ElementContext::Titles) + 1);
[[nodiscard]] constexpr const auto& enum_names(ElementContext) noexcept
{
    return k_element_context_names;
}

inline constexpr ElementContext k_element_contexts[] = {
    ElementContext::Song,
    ElementContext::Bible,
    ElementContext::Image,
    ElementContext::Video,
    ElementContext::Web,
    ElementContext::Live,
    ElementContext::Titles,
};

/// The contexts that are a content type: Titles is the Song's.
inline constexpr ElementContext k_content_contexts[] = {
    ElementContext::Song,
    ElementContext::Bible,
    ElementContext::Image,
    ElementContext::Video,
    ElementContext::Web,
    ElementContext::Live,
};

/// The context whose settings a context uses: Titles uses the Song's, the
/// rest their own.
[[nodiscard]] constexpr ElementContext settings_context(ElementContext ctx) noexcept
{
    return ctx == ElementContext::Titles ? ElementContext::Song : ctx;
}
/**
 * What fills this element at showtime. ``Static`` paints the object's own
 * content with ``{token}``s substituted from the live song / passage; the rest
 * are what only the running service knows.
 *
 * A context may hold at most one ``Lyrics`` and one ``BibleText`` element:
 * they own the laid-out body, which the layout engine packs one box at a time.
 * ``Upcoming`` boxes only show lines of that body and never change where its
 * slides break, so a context may hold any number of them.
 */
enum class ElementBinding {
    Static,
    Lyrics,      // song body (Text objects)
    BibleText,   // passage body (Text objects)
    Indicator,   // verse indicator (Indicator objects; here for symmetry)
    Countdown,   // remaining time of the playing video (Clock objects)
    VideoArea,   // rectangle the live video is fitted into (Image objects)
    ImageArea,   // rectangle a still image is fitted into (Image objects)
    WebArea,     // rectangle a web page is fitted into (Image objects)
    Upcoming,    // the song's lines or passage's verses still to come (Text objects)
};

inline constexpr util::Named<ElementBinding> k_element_binding_names[] = {
    {ElementBinding::Static, "static"},
    {ElementBinding::Lyrics, "lyrics"},
    {ElementBinding::BibleText, "bible_text"},
    {ElementBinding::Indicator, "indicator"},
    {ElementBinding::Countdown, "countdown"},
    {ElementBinding::VideoArea, "video_area"},
    {ElementBinding::ImageArea, "image_area"},
    {ElementBinding::WebArea, "web_area"},
    {ElementBinding::Upcoming, "upcoming"},
};
static_assert(std::size(k_element_binding_names)
              == static_cast<std::size_t>(ElementBinding::Upcoming) + 1);
[[nodiscard]] constexpr const auto& enum_names(ElementBinding) noexcept
{
    return k_element_binding_names;
}

/// Lyrics / BibleText / VideoArea / ImageArea / WebArea: one per context.
[[nodiscard]] bool binding_is_exclusive(ElementBinding binding) noexcept;
/// Insert menu rules: lyrics on song, indicators on song and its title slides,
/// upcoming lines on those and bible, passage on bible, the picture area on
/// image, the video area and countdown on video, the web area on web, the video
/// area on live. ``Static`` goes anywhere.
[[nodiscard]] bool binding_fits_context(ElementContext ctx, ElementBinding binding) noexcept;

/// Which of the slide editor's controls change how an object paints, by its
/// kind and what fills it at showtime. A control that would change nothing is
/// not offered. A Freeform object's binding is ``Static``.
struct ObjectControls {
    /// Bold, italic, underline and superscript per run, and line spacing:
    /// text bodies only.
    bool runs = false;
    /// Bold, italic and underline on the whole object: a clock and a table
    /// have no runs to split.
    bool weight = false;
    bool font = false;
    bool color = false;
    bool align = false;
    /// How a picture or video fills its frame.
    bool fit = false;
    bool shape = false;
    /// A clock's 24-hour time and seconds.
    bool clock = false;
    bool indicator = false;
    /// Type shrunk or grown to fit its box: not a body's, whose size decides
    /// where its slides break, nor a clock's, whose width changes as it runs.
    bool fit_type = false;
    /// A shadow, a glow, a soft edge.
    bool effects = false;
    /// A fill and a line: a shape's, or the frame behind a box's words.
    bool fill = false;
    /// Staying up on a blank: any theme element but the lyrics, the passage
    /// and the media areas.
    bool ignore_blank = false;

    [[nodiscard]] bool operator==(const ObjectControls&) const noexcept = default;
};

[[nodiscard]] ObjectControls object_controls(freeform::ObjectType type,
                                             ElementBinding binding) noexcept;

/// Which slides of the current item show the element.
enum class SlideRule {
    All,
    First,        // first ``count`` slides
    Last,         // last ``count`` slides
    ExceptFirst,
    ExceptLast,
};

inline constexpr util::Named<SlideRule> k_slide_rule_names[] = {
    {SlideRule::All, "all"},
    {SlideRule::First, "first"},
    {SlideRule::Last, "last"},
    {SlideRule::ExceptFirst, "except_first"},
    {SlideRule::ExceptLast, "except_last"},
};
static_assert(std::size(k_slide_rule_names) == static_cast<std::size_t>(SlideRule::ExceptLast) + 1);
[[nodiscard]] constexpr const auto& enum_names(SlideRule) noexcept { return k_slide_rule_names; }

/// The span a rule's count of slides is held to.
inline constexpr canvas::Range k_slide_count_range{1, 99};

struct ElementVisibility {
    SlideRule rule = SlideRule::All;
    /// Slides the rule counts. Held to ``k_slide_count_range`` when read and
    /// when set.
    int count = 1;

    [[nodiscard]] bool operator==(const ElementVisibility&) const noexcept = default;
};

/// True when ``slide_index`` (0-based, of ``slide_count``) is inside the rule.
[[nodiscard]] bool rule_covers_slide(const ElementVisibility& vis,
                                     int slide_index,
                                     int slide_count) noexcept;

/// Which chords a Lyrics box shows: those the song sounds in, or the shapes
/// a guitarist plays with the song's capo (G shapes for a song in A with a
/// capo on 2), for a musicians' screen.
enum class ChordShapes {
    Sounding,
    Capo,
};

inline constexpr util::Named<ChordShapes> k_chord_shapes_names[] = {
    {ChordShapes::Sounding, "sounding"},
    {ChordShapes::Capo, "capo"},
};
static_assert(std::size(k_chord_shapes_names) == static_cast<std::size_t>(ChordShapes::Capo) + 1);
[[nodiscard]] constexpr const auto& enum_names(ChordShapes) noexcept
{
    return k_chord_shapes_names;
}

/// What follow-lines paints the lines other than the active one in.
inline constexpr std::string_view k_default_dim_color = "#888888";

/// What an Upcoming box shows of the lines (a passage's verses) still to come.
enum class UpcomingShows {
    /// The next lyric slide's own lines: what is current after the next
    /// click, title slides passed over. In a passage, the next slide's verses.
    NextSlide,
    /// The next lines after the slide's own, as many as the box's count,
    /// whatever slide or section they are on. In a passage, verses.
    NextLines,
};

inline constexpr util::Named<UpcomingShows> k_upcoming_shows_names[] = {
    {UpcomingShows::NextSlide, "next_slide"},
    {UpcomingShows::NextLines, "next_lines"},
};
static_assert(std::size(k_upcoming_shows_names)
              == static_cast<std::size_t>(UpcomingShows::NextLines) + 1);
[[nodiscard]] constexpr const auto& enum_names(UpcomingShows) noexcept
{
    return k_upcoming_shows_names;
}

/// The most lines (verses) an Upcoming box counts out.
inline constexpr int k_max_upcoming_count = 20;

/**
 * Paint settings that exist only for the dynamic body bindings: the
 * follow-lines highlight/dim pair (Lyrics), the inline verse-number run
 * (BibleText) and which lines still to come are shown (Upcoming). Each option
 * is one row of ``body_fields()`` (body_fields.hpp).
 */
struct BodyOptions {
    // Lyrics. Follow-lines sets the active line and the other lines each in a
    // type of its own over the box's (``object``'s); a field a type leaves
    // empty is the box's. The other lines start in ``k_default_dim_color``.
    canvas::LineType active_line;
    canvas::LineType other_lines{.color = std::string(k_default_dim_color)};
    bool show_chords = false;
    /// How chords look when they are shown.
    layout::ChordStyle chords;
    ChordShapes chord_shapes = ChordShapes::Sounding;

    // BibleText
    bool show_verse_numbers = false;
    std::string verse_font_family{canvas::k_default_font_family};
    int verse_font_size = 24;
    bool verse_font_bold = false;
    bool verse_font_italic = false;
    std::string verse_color = "#ffffff";
    /// ``super`` | ``middle`` | ``baseline``.
    std::string verse_valign = "super";
    int verse_margin_right_pct = 40;

    // Upcoming
    UpcomingShows upcoming_shows = UpcomingShows::NextSlide;
    /// How many lines (verses) ``UpcomingShows::NextLines`` shows.
    int upcoming_count = 2;

    [[nodiscard]] bool operator==(const BodyOptions&) const noexcept = default;
};

struct Element {
    freeform::Object object;
    ElementBinding binding = ElementBinding::Static;
    ElementVisibility visibility;
    /// On top of ``visibility``: the values it shows for.
    ShowConditions conditions;
    /// It stays up when a blank applies (``object_controls`` says which can).
    bool ignore_blank = false;
    BodyOptions body;

    [[nodiscard]] bool operator==(const Element&) const noexcept = default;
};

/// Lets the shared canvas list operations (``canvas/object_list.hpp``) work
/// on a design context.
[[nodiscard]] constexpr freeform::Object& object_of(Element& el) noexcept
{
    return el.object;
}

[[nodiscard]] constexpr const freeform::Object& object_of(const Element& el) noexcept
{
    return el.object;
}

/// The widest gap after a verse number, in percent of its size.
inline constexpr int k_max_verse_margin_pct = 400;

/// The most elements one context holds, as a Freeform slide holds objects.
/// A stored theme's elements past it are not read.
inline constexpr std::size_t k_max_elements = freeform::k_max_objects_per_slide;

/// The element model of a text theme: as stored, only its kind's contexts
/// hold elements (``filter_theme_style``); the rest are empty.
struct ElementSet {
    /// The canvas every element below is laid out on: the output's own, the
    /// set carried over once when that changes (``resize_elements``). An
    /// output paints a set on another canvas mapped onto its own all the same
    /// (``fit_element_set``).
    geom::CanvasSize canvas = geom::k_reference_canvas;
    std::vector<Element> song;
    std::vector<Element> bible;
    std::vector<Element> image;
    std::vector<Element> video;
    std::vector<Element> web;
    std::vector<Element> live;
    std::vector<Element> titles;
    /// Monotonic source for ``te<n>`` ids; never reused within a theme.
    int next_id = 1;

    [[nodiscard]] std::vector<Element>& at(ElementContext ctx) noexcept;
    [[nodiscard]] const std::vector<Element>& at(ElementContext ctx) const noexcept;

    [[nodiscard]] std::string mint_id();

    [[nodiscard]] nlohmann::json to_json() const;
    static ElementSet from_json(const nlohmann::json& j);

    [[nodiscard]] bool operator==(const ElementSet&) const noexcept = default;
};

void to_json(nlohmann::json& j, const Element& v);
void from_json(const nlohmann::json& j, Element& v);

/// ``style``'s element model (``style["elements"]``: one list per context), or
/// an empty object when it has none.
[[nodiscard]] const nlohmann::json& element_model(const nlohmann::json& style) noexcept;

/// Whether ``el`` shows on ``slide_index`` of ``slide_count``, whose values are
/// ``values`` (``value_pool``). Without them, one with a condition does not.
[[nodiscard]] bool element_shows(const Element& el,
                                 int slide_index,
                                 int slide_count,
                                 const std::map<std::string, std::string>& values);

/// Those of ``all`` that show there (``element_shows``), z-sorted.
[[nodiscard]] std::vector<Element> visible_elements(
    const std::vector<Element>& all,
    int slide_index,
    int slide_count,
    const std::map<std::string, std::string>& values);

/// True when the style carries a non-empty element model.
[[nodiscard]] bool has_elements(const nlohmann::json& style) noexcept;

/**
 * Lay ``set`` out on ``canvas`` as paint does: a model on another canvas is
 * mapped onto it (``geom::CanvasMapping::stretch``), together with the theme's
 * ``verse_gap``, and restamped. False, and nothing moved, when it is on
 * ``canvas`` already or that is not a usable size.
 */
bool fit_element_set(ElementSet& set, int& verse_gap, geom::CanvasSize canvas);

/**
 * Declare that ``style``'s elements are laid out on ``canvas`` without moving
 * them: for a design that arrives already in that canvas's pixels (from the
 * theme designer, which edits what is stored, on the output's canvas). No-op
 * without a model.
 */
void set_elements_canvas(nlohmann::json& style, geom::CanvasSize canvas);

/**
 * The stock design a brand-new text theme starts from, laid out on ``canvas``.
 * A canvas taller than it is wide gets the portrait design, authored on
 * 1080x1920; any other the landscape design, authored on
 * ``geom::k_reference_canvas``. Each is carried onto ``canvas`` as a resize is
 * (``resize_element``).
 */
[[nodiscard]] ElementSet default_elements(geom::CanvasSize canvas = geom::k_reference_canvas);

/// Element the insert menu creates: a ``type`` object with id ``id`` bound to
/// ``binding``, placed and sized for that binding on ``canvas``.
[[nodiscard]] Element make_element(freeform::ObjectType type,
                                   ElementBinding binding,
                                   std::string id,
                                   geom::CanvasSize canvas);

/// Carry ``el`` from ``from`` onto ``to`` as an output resize does
/// (``freeform::resize_object``, with the body's sizes).
void resize_element(Element& el, geom::CanvasSize from, geom::CanvasSize to);

/**
 * Carry ``style``'s element model onto ``canvas`` the way an output resize
 * does: every element by ``resize_element`` from the canvas the model is
 * stamped with, the theme's ``verse_gap`` with them, and the model restamped.
 * The contexts it holds are written as they are read, so what this version
 * does not know of an element is dropped. False, and nothing moved, when there
 * is no model or it is on ``canvas`` already.
 */
bool resize_elements(nlohmann::json& style, geom::CanvasSize canvas);

/// The text boxes of ``titles`` (a title slide's elements), as overlay boxes
/// with their ``{token}``s unfilled (``layout::build_overlay_scene``).
[[nodiscard]] std::vector<layout::OverlayBox> title_boxes(const std::vector<Element>& titles);

}  // namespace seventhslide::theme
