#include "seventhslide/theme/resolved_theme.hpp"

#include "seventhslide/geom/canvas.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/layout/background_fill.hpp"
#include "seventhslide/model/output_library.hpp"
#include "seventhslide/theme/theme_library.hpp"
#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/util/find.hpp"

#include <cmath>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <utility>

namespace seventhslide::theme {
namespace {

[[nodiscard]] int px(double v) noexcept
{
    return static_cast<int>(std::lround(v));
}

void fit_element_set(ElementSet& set, int& verse_gap, geom::CanvasSize canvas)
{
    if (!canvas.valid() || set.canvas == canvas) {
        return;
    }
    const auto mapping = geom::CanvasMapping::stretch(set.canvas, canvas);
    for (const auto ctx : k_element_contexts) {
        for (auto& el : set.at(ctx)) {
            map_element(el, mapping);
        }
    }
    verse_gap = mapping.pixels(verse_gap);
    set.canvas = canvas;
}

/// ``o`` as a body box: its words' rectangle in whole pixels (the element's
/// less its margins), its type, its opacity, its frame and its effects.
[[nodiscard]] canvas::TextBox text_box_of(const freeform::Object& o)
{
    canvas::TextBox box;
    // The words' rectangle: the element's, less its margins; the frame is
    // painted back out to the element's.
    const auto& m = o.paragraph.margins;
    box.x = px(o.x + std::max(0.0, m.left));
    box.y = px(o.y + std::max(0.0, m.top));
    box.width = std::max(1, px(o.w - std::max(0.0, m.left) - std::max(0.0, m.right)));
    box.height = std::max(1, px(o.h - std::max(0.0, m.top) - std::max(0.0, m.bottom)));
    box.margins = m;
    box.font_family = o.font_family;
    box.font_size = o.font_size;
    box.bold = o.bold;
    box.italic = o.italic;
    box.underline = o.underline;
    box.color = o.font_color;
    box.align = o.text_align;
    box.valign = o.vertical_align;
    box.line_height = o.line_height;
    box.letter_spacing = o.letter_spacing;
    box.text_case = o.text_case;
    box.opacity = o.opacity;
    box.fill = o.fill;
    box.line = o.line;
    box.effects = o.effects;
    return box;
}

/// ``o`` as a media area: shown, its rectangle in whole pixels and its place
/// in the stack. The fit stays the default; an image area takes the element's
/// own, and video fit is the painter's.
[[nodiscard]] MediaRect media_area_of(const freeform::Object& o)
{
    MediaRect area;
    area.enabled = true;
    area.x = px(o.x);
    area.y = px(o.y);
    area.width = px(o.w);
    area.height = px(o.h);
    area.z = o.z;
    return area;
}

void project_body(BodyBox& box, const Element& el)
{
    static_cast<canvas::TextBox&>(box) = text_box_of(el.object);
    box.shown = true;
    box.z = el.object.z;
    static_cast<BodyOptions&>(box) = el.body;
}

/// Lands ``theme``'s boxes in a theme new but for its elements and behavior.
void project_boxes(ResolvedTheme& theme)
{
    // The last one, should a stored design hold two.
    const auto find = [](const std::vector<Element>& elements, ElementBinding binding) {
        return util::find_by(std::views::reverse(elements), binding, &Element::binding);
    };
    if (const auto* el = find(theme.elements.song, ElementBinding::Lyrics)) {
        project_body(theme.song, *el);
    }
    // With ``active_lines_only``, the lines a title slide shows ahead use the
    // active line's type.
    if (theme.behavior.active_lines_only) {
        theme.song.other_lines = theme.song.active_line;
    }
    if (const auto* el = find(theme.elements.bible, ElementBinding::BibleText)) {
        project_body(theme.bible, *el);
    }
    // Each media type's area is in its own context.
    if (const auto* el = find(theme.elements.image, ElementBinding::ImageArea)) {
        theme.image = media_area_of(el->object);
        theme.image.fit = el->object.object_fit;
    }
    if (const auto* el = find(theme.elements.video, ElementBinding::VideoArea)) {
        theme.video = media_area_of(el->object);
    }
    if (const auto* el = find(theme.elements.web, ElementBinding::WebArea)) {
        theme.web = media_area_of(el->object);
        theme.web.fit = el->object.object_fit;
    }
    if (const auto* el = find(theme.elements.live, ElementBinding::VideoArea)) {
        theme.live = media_area_of(el->object);
    }

    if (theme.bible.font_family.empty()) {
        theme.bible.font_family = theme.song.font_family;
    }
    if (theme.bible.font_size <= 0) {
        theme.bible.font_size = theme.song.font_size;
    }
}

/// The first row is what an unknown name reads as.
constexpr util::Named<LiveSignalLoss> k_live_signal_loss_names[] = {
    {LiveSignalLoss::Hold, "hold"},
    {LiveSignalLoss::Clear, "clear"},
};
static_assert(std::size(k_live_signal_loss_names)
              == static_cast<std::size_t>(LiveSignalLoss::Clear) + 1);

constexpr util::Named<SlideBreaks> k_slide_breaks_names[] = {
    {SlideBreaks::Fit, "fit"},
    {SlideBreaks::Fixed, "fixed"},
    {SlideBreaks::Output, "output"},
};
static_assert(std::size(k_slide_breaks_names) == static_cast<std::size_t>(SlideBreaks::Output) + 1);

// Transitions are kept in the order of the content contexts, so a context's
// value finds its own.
static_assert(static_cast<std::size_t>(ElementContext::Titles) == std::size(k_content_contexts));

}  // namespace

const model::Transition& ThemeBehavior::transition(ElementContext ctx) const noexcept
{
    return transitions[static_cast<std::size_t>(settings_context(ctx))];
}

model::Transition& ThemeBehavior::transition(ElementContext ctx) noexcept
{
    return transitions[static_cast<std::size_t>(settings_context(ctx))];
}

std::string_view to_string(LiveSignalLoss loss) noexcept
{
    return util::name_of(k_live_signal_loss_names, loss);
}

LiveSignalLoss live_signal_loss_from_string(std::string_view key) noexcept
{
    return util::value_of(k_live_signal_loss_names, key);
}

std::string_view to_string(SlideBreaks breaks) noexcept
{
    return util::name_of(k_slide_breaks_names, breaks);
}

SlideBreaks slide_breaks_from_string(std::string_view key) noexcept
{
    return util::value_of(k_slide_breaks_names, key);
}

SlideBreaks ThemeBehavior::slide_breaks() const noexcept
{
    if (!slide_breaks_from.empty()) {
        return SlideBreaks::Output;
    }
    return follow_lines > 0 ? SlideBreaks::Fixed : SlideBreaks::Fit;
}

ThemeBehavior read_theme_behavior(const nlohmann::json& style)
{
    ThemeBehavior behavior;
    // Each setting left out keeps the default it has.
    const auto flag = [&style](const char* key, bool& to) { to = json::bool_or(style, key, to); };
    const auto number = [&style](const char* key, int& to, const canvas::Range& range) {
        to = range.clamp(json::style_int(style, key, to));
    };
    if (const auto* stored = json::find(style, k_transitions_key.data());
        stored != nullptr && stored->is_object()) {
        for (const auto ctx : k_content_contexts) {
            if (const auto* one = json::find(*stored, std::string(to_string(ctx)).c_str());
                one != nullptr && one->is_object()) {
                behavior.transition(ctx) = one->get<model::Transition>();
            }
        }
    }
    flag("active_lines_only", behavior.active_lines_only);
    flag("balance_wrapped_lines", behavior.balance_wrapped_lines);
    number("balance_wrapped_strength", behavior.balance_wrapped_strength, k_balance_strength_range);
    flag("bible_fluid_verses", behavior.bible_fluid_verses);
    flag("fluid_slides", behavior.fluid_slides);
    number("follow_lines", behavior.follow_lines, k_follow_lines_range);
    behavior.live_signal_loss =
        live_signal_loss_from_string(json::str_or(style, "live_signal_loss"));
    flag("prevent_mixed_active", behavior.prevent_mixed_active);
    flag("show_title_slides", behavior.show_title_slides);
    behavior.slide_breaks_from = json::str_or(style, "slide_breaks_from");
    if (!behavior.slide_breaks_from.empty()) {
        behavior.follow_lines = 0;
    }
    flag("title_slide_show_lines", behavior.title_slide_show_lines);
    number("verse_gap", behavior.verse_gap, k_verse_gap_range);
    return behavior;
}

nlohmann::json theme_behavior_ranges()
{
    return {{"balance_wrapped_strength", k_balance_strength_range},
            {"follow_lines", k_follow_lines_range},
            {"verse_gap", k_verse_gap_range}};
}

void set_context_transition(nlohmann::json& style,
                            ElementContext ctx,
                            const model::Transition& spec)
{
    if (!style.is_object()) {
        style = nlohmann::json::object();
    }
    auto behavior = read_theme_behavior(style);
    behavior.transition(ctx) = spec;
    nlohmann::json all = nlohmann::json::object();
    for (const auto c : k_content_contexts) {
        all[std::string(to_string(c))] = behavior.transition(c);
    }
    style[std::string(k_transitions_key)] = std::move(all);
}

void set_slide_breaks(nlohmann::json& style, SlideBreaks breaks, std::string_view output_id)
{
    if (!style.is_object()) {
        style = nlohmann::json::object();
    }
    if (breaks == SlideBreaks::Output) {
        style["slide_breaks_from"] = output_id;
        return;
    }
    style.erase("slide_breaks_from");
    if (breaks == SlideBreaks::Fit) {
        style.erase("follow_lines");
    } else if (read_theme_behavior(style).follow_lines == 0) {
        style["follow_lines"] = k_default_follow_lines;
    }
}

ThemeBackground read_theme_background(const nlohmann::json& style)
{
    // One reading of the fill keys and one of the fade's, the ones a Freeform
    // slide copying a theme uses. A style that is not an object keeps the
    // defaults.
    const auto fade = layout::background_fade_from_style(style);
    return {layout::background_fill_from_style(style).value_or(layout::BackgroundFill{}),
            fade.enabled, fade.duration_ms,
            json::bool_or(style, "background_blanks", false)};
}

ResolvedTheme resolve_styles(const nlohmann::json& text_style,
                             const nlohmann::json& bg_style,
                             geom::CanvasSize canvas)
{
    ResolvedTheme theme;
    theme.behavior = read_theme_behavior(text_style);
    theme.background = read_theme_background(bg_style);
    // A theme with no element model (an empty one) paints the stock design.
    theme.elements = has_elements(text_style) ? ElementSet::from_json(element_model(text_style))
                                              : default_elements(canvas);
    fit_element_set(theme.elements, theme.behavior.verse_gap, canvas);
    project_boxes(theme);
    return theme;
}

ResolvedTheme resolve_theme(const model::OutputConfig& oc,
                            const ThemeSelection& sel,
                            const ThemeIds& ids)
{
    const auto* bg = find_theme(oc.bg_themes, ids.bg_id);
    const nlohmann::json empty = nlohmann::json::object();
    const auto& bg_style = bg != nullptr && bg->style.is_object() ? bg->style : empty;
    const auto canvas = model::output_canvas(oc);
    const auto needs = theme_needs(sel.kind);
    if (!needs.theme) {
        // Content that takes no text theme (a divider, a Freeform slide)
        // paints nothing of one: not the stock design either.
        ResolvedTheme theme;
        theme.background = read_theme_background(bg_style);
        theme.elements.canvas = canvas;
        return theme;
    }
    const auto* text = find_theme(theme_list(oc, text_kind_of(*needs.theme)), ids.theme_id);
    const auto& text_style = text != nullptr && text->style.is_object() ? text->style : empty;
    auto theme = resolve_styles(text_style, bg_style, canvas);
    theme.text_theme = text != nullptr;
    return theme;
}

}  // namespace seventhslide::theme
