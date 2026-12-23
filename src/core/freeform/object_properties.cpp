#include "seventhslide/freeform/object_properties.hpp"

#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/freeform/paint.hpp"
#include "seventhslide/geom/shape_path.hpp"
#include "seventhslide/layout/overlay_layout.hpp"
#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/layout/text_measurer.hpp"
#include "seventhslide/model/rich_text.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace seventhslide::freeform {
namespace {

namespace pv = property_value;
using json = nlohmann::json;

using canvas::Range;

struct Property;

/// What a property's reader is given: the object, what it paints with, and
/// its shape's adjustments held in its kind's window.
struct Seen {
    const Object& obj;
    const canvas::BoxType& type;
    const geom::ShapeAdjust& adjust;
};

using Apply = EditResult (*)(const Property& row, Object&, const json&);
using Read = json (*)(const Seen&);

/// One property: its name, its writer, its reader and, for a number held to a
/// span, the span its writer clamps to and gives the editors. ``message`` is
/// what a refused value is told, for the rows the makers below build.
struct Property {
    std::string_view name;
    Apply apply;
    Read read;
    std::optional<Range> range = std::nullopt;
    std::string_view message = {};
};

// The spans the writers below clamp to, by what they hold; a stored object
// is read within canvas's own (canvas::k_share_range and the like).
using canvas::k_crop_range;
using canvas::k_indicator_gap_range;
using canvas::k_share_range;
constexpr Range k_size_range = canvas::k_line_width_range;
constexpr Range k_font_size_range{8, k_max_font_size};
constexpr Range k_line_height_range{layout::k_min_line_height, layout::k_max_line_height};
constexpr Range k_line_gap_range{0, layout::k_max_line_gap};
constexpr Range k_letter_spacing_range{layout::k_min_letter_spacing_px, layout::k_max_letter_spacing_px};
constexpr Range k_columns_range{1, layout::k_max_columns};
constexpr Range k_table_side_range{1, canvas::k_max_table_side};
constexpr Range k_table_border_range{0.0, 40.0};
constexpr Range k_corner_range{geom::k_corner_min, geom::k_corner_max};
constexpr Range k_points_range{geom::k_points_min, geom::k_points_max};
constexpr Range k_inner_range{geom::k_inner_min, geom::k_inner_max};
/// The widest head any kind takes; a double arrow's is narrower
/// (geom::head_max), which object_property_ranges gives for one.
constexpr Range k_head_range{geom::k_head_min, 1.0};
constexpr Range k_thickness_range{geom::k_thickness_min, geom::k_thickness_max};
constexpr Range k_chord_size_range{layout::k_min_chord_size_pct, layout::k_max_chord_size_pct};
constexpr Range k_chord_gap_range{0, layout::k_max_chord_gap_pct};

/// Bold, italic or underline on a whole box: the box's own, and in a linked box
/// the same on every word it has styled.
[[nodiscard]] EditResult set_box_flag(Object& o, bool& field, bool model::TextStyle::*style,
                                      const json& v)
{
    if (auto result = set_flag_field(field, v); !result) {
        return result;
    }
    for (auto& [id, overlay] : o.cue_overlays) {
        auto lines = model::parse_markup_lines(overlay);
        for (auto& line : lines) {
            for (auto& run : line) {
                run.style.*style = field;
            }
        }
        overlay = model::format_markup_lines(lines);
    }
    return EditResult::success();
}

/// A follow cue's flag from a bool; the box's own (``box``), or null, has it
/// follow the box.
[[nodiscard]] EditResult set_upcoming_flag(std::optional<bool>& field, bool box, const json& v)
{
    bool on = box;
    if (!v.is_null()) {
        if (auto result = set_flag_field(on, v); !result) {
            return result;
        }
    }
    field = on == box ? std::nullopt : std::optional<bool>(on);
    return EditResult::success();
}

/// A string from a fixed set of values.
[[nodiscard]] bool one_of(const std::string& s, std::initializer_list<std::string_view> values)
{
    return std::find(values.begin(), values.end(), s) != values.end();
}

/// A colour field where empty means none (a shape's fill or outline).
[[nodiscard]] EditResult set_optional_color(std::string& field, const json& v)
{
    auto s = pv::text(v);
    if (!s) {
        return EditResult::fail("expected a color");
    }
    field = std::move(*s);
    return EditResult::success();
}

/// A size in canvas pixels (a blur, a distance, a width): 0 or more, and no
/// wider than an outline can be.
[[nodiscard]] EditResult set_size_field(double& field, const json& v)
{
    const auto n = pv::number(v);
    if (!n) {
        return EditResult::fail("expected a size");
    }
    field = k_size_range.clamp(*n);
    return EditResult::success();
}

/// A setting made on the whole box: ``clear`` takes it off each paragraph
/// that had its own, so the box's holds for all of them.
template <class Clear>
void clear_line_formats(Object& o, Clear clear)
{
    if (o.type != ObjectType::Text || o.text.find("<p=") == std::string::npos) {
        return;
    }
    auto lines = model::parse_markup_lines(o.text);
    for (auto& line : lines) {
        for (auto& span : line) {
            clear(span.style.line);
        }
    }
    o.text = model::format_markup_lines(lines);
}

/// An angle in degrees, brought into one turn.
[[nodiscard]] EditResult set_angle_field(double& field, const json& v)
{
    const auto n = pv::number(v);
    if (!n) {
        return EditResult::fail("expected an angle");
    }
    field = normalized_rotation(*n);
    return EditResult::success();
}

/// A table's rows (``rows``) or columns, its cells kept where they were and
/// any new ones empty.
[[nodiscard]] EditResult set_table_size(canvas::Table& table, bool rows, const json& v)
{
    const auto n = pv::whole(v);
    if (!n) {
        return EditResult::fail("expected a number of cells");
    }
    if (*n == (rows ? table.rows : table.columns)) {
        return EditResult::success();
    }
    const int want = k_table_side_range.clamp(*n);
    const int new_rows = rows ? want : table.rows;
    const int new_cols = rows ? table.columns : want;
    std::vector<std::string> cells(static_cast<std::size_t>(new_rows) * static_cast<std::size_t>(new_cols));
    for (int r = 0; r < std::min(new_rows, table.rows); ++r) {
        for (int c = 0; c < std::min(new_cols, table.columns); ++c) {
            const auto from = static_cast<std::size_t>(r * table.columns + c);
            if (from < table.cells.size()) {
                cells[static_cast<std::size_t>(r * new_cols + c)] = table.cells[from];
            }
        }
    }
    table.rows = new_rows;
    table.columns = new_cols;
    table.cells = std::move(cells);
    return EditResult::success();
}

/// A gradient's first colour (``from``) or its last: its first stop, or its
/// last, made when it has none.
[[nodiscard]] EditResult set_gradient_end(canvas::Gradient& gradient, bool from, const json& v)
{
    // What a box with no gradient reads: nothing to change.
    if (v.is_string() && v.get_ref<const std::string&>().empty()) {
        return EditResult::success();
    }
    std::string color;
    if (auto result = set_color_field(color, v); !result) {
        return result;
    }
    if (gradient.stops.size() < 2) {
        gradient.stops = {{0.0, "#ffffff"}, {1.0, "#000000"}};
    }
    (from ? gradient.stops.front() : gradient.stops.back()).color = std::move(color);
    return EditResult::success();
}

/// One of the shape's adjustment knobs, kept in the kind's legal window.
template <class Write>
[[nodiscard]] EditResult set_adjust(Object& o, const json& v, Write write)
{
    const auto n = pv::number(v);
    if (!n) {
        return EditResult::fail("expected a number");
    }
    auto adjust = o.shape_adjust;
    write(adjust, *n);
    o.shape_adjust = geom::clamp_adjust(o.shape_kind, adjust);
    return EditResult::success();
}

/// A drawn shape's points as the sidebar and the stage read them: each
/// [x, y, smooth], shares of the box.
[[nodiscard]] json drawn_points(const geom::ShapeAdjust& adjust)
{
    auto out = json::array();
    for (const auto& pt : adjust.path) {
        out.push_back(json::array({pt.x, pt.y, pt.smooth ? 1 : 0}));
    }
    return out;
}

/// The field ``Path`` names in ``o``: each member of the one before
/// (``&Object::fill, &canvas::Fill::color``).
template <auto... Path, class T>
[[nodiscard]] constexpr auto& member(T& o) noexcept
{
    return (o .* ... .* Path);
}

/// Reads the field ``Path`` names, as it is stored.
template <auto... Path>
[[nodiscard]] json read_member(const Seen& s)
{
    return member<Path...>(s.obj);
}

/// Reads the enum field ``Path`` names by its stored name.
template <auto... Path>
[[nodiscard]] json read_name(const Seen& s)
{
    return std::string(to_string(member<Path...>(s.obj)));
}

/// ``row`` read by ``read`` instead: a field the box paints with its type's
/// value, or that reads another way than it is stored.
[[nodiscard]] constexpr Property reading(Property row, Read read)
{
    row.read = read;
    return row;
}

/// On or off.
template <auto... Path>
[[nodiscard]] constexpr Property flag_row(std::string_view name)
{
    return {name, [](const Property&, Object& o, const json& v) {
                return set_flag_field(member<Path...>(o), v);
            },
            read_member<Path...>};
}

/// A colour that must be given.
template <auto... Path>
[[nodiscard]] constexpr Property color_row(std::string_view name)
{
    return {name, [](const Property&, Object& o, const json& v) {
                return set_color_field(member<Path...>(o), v);
            },
            read_member<Path...>};
}

/// A colour where empty is none.
template <auto... Path>
[[nodiscard]] constexpr Property optional_color_row(std::string_view name)
{
    return {name, [](const Property&, Object& o, const json& v) {
                return set_optional_color(member<Path...>(o), v);
            },
            read_member<Path...>};
}

/// An angle in degrees, brought into one turn.
template <auto... Path>
[[nodiscard]] constexpr Property angle_row(std::string_view name)
{
    return {name, [](const Property&, Object& o, const json& v) {
                return set_angle_field(member<Path...>(o), v);
            },
            read_member<Path...>};
}

/// A number held to ``range``; ``message`` when it is not a number.
template <auto... Path>
[[nodiscard]] constexpr Property number_row(std::string_view name, std::string_view message,
                                            Range range)
{
    return {name,
            [](const Property& row, Object& o, const json& v) {
                const auto n = pv::number(v);
                if (!n || !row.range) {
                    return EditResult::fail(std::string(row.message));
                }
                member<Path...>(o) = row.range->clamp(*n);
                return EditResult::success();
            },
            read_member<Path...>, range, message};
}

/// A whole number held to ``range``; ``message`` when it is not a number.
template <auto... Path>
[[nodiscard]] constexpr Property whole_row(std::string_view name, std::string_view message,
                                           Range range)
{
    return {name,
            [](const Property& row, Object& o, const json& v) {
                const auto n = pv::whole(v);
                if (!n || !row.range) {
                    return EditResult::fail(std::string(row.message));
                }
                member<Path...>(o) = row.range->clamp(*n);
                return EditResult::success();
            },
            read_member<Path...>, range, message};
}

/// A size in canvas pixels (a blur, a distance, a width): 0 or more, and no
/// wider than an outline can be.
template <auto... Path>
[[nodiscard]] constexpr Property size_row(std::string_view name)
{
    return number_row<Path...>(name, "expected a size", k_size_range);
}

/// One of an enum's stored names, read by ``Parse``; ``message`` for any
/// other.
template <auto Parse, auto... Path>
[[nodiscard]] constexpr Property enum_row(std::string_view name, std::string_view message)
{
    return {name,
            [](const Property& row, Object& o, const json& v) {
                auto& field = member<Path...>(o);
                using Enum = std::remove_cvref_t<decltype(field)>;
                const auto value = pv::named(v, Parse, [](Enum e) { return to_string(e); });
                if (!value) {
                    return EditResult::fail(std::string(row.message));
                }
                field = *value;
                return EditResult::success();
            },
            read_name<Path...>, std::nullopt, message};
}

/// A text that must be given; ``message`` when it is empty.
template <auto... Path>
[[nodiscard]] constexpr Property required_text_row(std::string_view name, std::string_view message)
{
    return {name,
            [](const Property& row, Object& o, const json& v) {
                auto s = pv::text(v);
                if (!s || s->empty()) {
                    return EditResult::fail(std::string(row.message));
                }
                member<Path...>(o) = std::move(*s);
                return EditResult::success();
            },
            read_member<Path...>, std::nullopt, message};
}

/// How a picture fits its box.
template <auto... Path>
[[nodiscard]] constexpr Property fit_row(std::string_view name)
{
    return {name, [](const Property&, Object& o, const json& v) {
                auto s = pv::text(v);
                if (!s || !one_of(*s, {"contain", "cover", "fill"})) {
                    return EditResult::fail("invalid object-fit");
                }
                member<Path...>(o) = std::move(*s);
                return EditResult::success();
            },
            read_member<Path...>};
}

/// A paragraph setting made on the whole box in pixels, which takes the
/// lines' own (``Line``) off once it is taken.
template <auto Field, auto Line>
[[nodiscard]] constexpr Property paragraph_size_row(std::string_view name)
{
    return {name,
            [](const Property&, Object& o, const json& v) {
                auto set = set_size_field(o.paragraph.*Field, v);
                if (set) {
                    clear_line_formats(o, [](model::LineFormat& f) { f.*Line = -1; });
                }
                return set;
            },
            read_member<&Object::paragraph, Field>, k_size_range};
}

/// One of the shape's adjustment knobs, read in the kind's window.
template <auto Field>
[[nodiscard]] constexpr Property adjust_row(std::string_view name, Range range)
{
    return {name,
            [](const Property&, Object& o, const json& v) {
                return set_adjust(o, v, [](geom::ShapeAdjust& a, double n) { a.*Field = n; });
            },
            [](const Seen& s) -> json { return s.adjust.*Field; }, range};
}

/// A follow cue's bold, italic or underline: its own, or the box's.
template <auto Field, auto Box>
[[nodiscard]] constexpr Property upcoming_flag_row(std::string_view name)
{
    return {name,
            [](const Property&, Object& o, const json& v) {
                return set_upcoming_flag(o.*Field, o.*Box, v);
            },
            [](const Seen& s) -> json { return (s.obj.*Field).value_or(s.obj.*Box); }};
}

/// Bold, italic or underline on the whole box (``set_box_flag``).
template <auto Field, auto Style>
[[nodiscard]] constexpr Property box_flag_row(std::string_view name)
{
    return {name,
            [](const Property&, Object& o, const json& v) {
                return set_box_flag(o, o.*Field, Style, v);
            },
            read_member<Field>};
}

constexpr std::array k_properties = {
    reading(required_text_row<&Object::font_family>("font_family", "font required"),
            [](const Seen& s) -> json { return s.type.font_family; }),
    reading(whole_row<&Object::font_size>("font_size", "expected a font size", k_font_size_range),
            [](const Seen& s) -> json { return s.type.font_size; }),
    reading(color_row<&Object::font_color>("font_color"),
            [](const Seen& s) -> json { return s.type.font_color; }),
    box_flag_row<&Object::bold, &model::TextStyle::bold>("bold"),
    box_flag_row<&Object::italic, &model::TextStyle::italic>("italic"),
    box_flag_row<&Object::underline, &model::TextStyle::underline>("underline"),
    Property{"align",
             [](const Property&, Object& o, const json& v) {
                 auto s = pv::text(v);
                 if (!s || !one_of(*s, {"left", "center", "right"})) {
                     return EditResult::fail("invalid align");
                 }
                 o.text_align = std::move(*s);
                 clear_line_formats(o, [](model::LineFormat& f) { f.align.clear(); });
                 return EditResult::success();
             },
             [](const Seen& s) -> json { return s.type.text_align; }},
    Property{"valign",
             [](const Property&, Object& o, const json& v) {
                 auto s = pv::text(v);
                 if (!s || !one_of(*s, {"top", "middle", "bottom"})) {
                     return EditResult::fail("invalid valign");
                 }
                 o.vertical_align = std::move(*s);
                 return EditResult::success();
             },
             [](const Seen& s) -> json { return s.type.vertical_align; }},
    Property{"line_height",
             [](const Property&, Object& o, const json& v) {
                 const auto n = pv::number(v);
                 if (!n) {
                     return EditResult::fail("expected a line height");
                 }
                 o.line_height = layout::clamp_overlay_line_height(*n);
                 clear_line_formats(o, [](model::LineFormat& f) { f.line_pct = 0; });
                 return EditResult::success();
             },
             [](const Seen& s) -> json { return s.type.line_height; }, k_line_height_range},
    Property{"line_gap",
             [](const Property&, Object& o, const json& v) {
                 const auto n = pv::whole(v);
                 if (!n) {
                     return EditResult::fail("expected a line gap");
                 }
                 o.line_gap = layout::clamp_overlay_line_gap(*n);
                 return EditResult::success();
             },
             read_member<&Object::line_gap>, k_line_gap_range},
    Property{"letter_spacing",
             [](const Property&, Object& o, const json& v) {
                 const auto n = pv::number(v);
                 if (!n) {
                     return EditResult::fail("expected a letter spacing");
                 }
                 o.letter_spacing = layout::clamp_overlay_letter_spacing(*n);
                 return EditResult::success();
             },
             read_member<&Object::letter_spacing>, k_letter_spacing_range},
    enum_row<&canvas::text_case_from_string, &Object::text_case>("text_case", "invalid case"),
    number_row<&Object::opacity>("opacity", "expected an opacity", k_share_range),
    reading(fit_row<&Object::object_fit>("object_fit"),
            [](const Seen& s) -> json { return painted_object_fit(s.obj); }),
    required_text_row<&Object::filename>("filename", "image filename required"),
    optional_color_row<&Object::fill, &canvas::Fill::color>("fill"),
    Property{"fill_kind",
             [](const Property&, Object& o, const json& v) {
                 const auto kind = pv::named(
                     v, [](std::string_view s) { return canvas::fill_kind_from_string(s); },
                     [](canvas::FillKind k) { return canvas::to_string(k); });
                 if (!kind) {
                     return EditResult::fail("invalid fill kind");
                 }
                 o.fill.kind = *kind;
                 // A fill that is not a picture holds none; chosen again, a
                 // picture fill starts with none.
                 if (*kind != canvas::FillKind::Picture) {
                     o.fill.picture = {};
                 }
                 // Solid with no colour would paint nothing: a shape takes a
                 // new shape's colour, a box a translucent one its text
                 // shows through, for the operator to change.
                 if (*kind == canvas::FillKind::Solid && o.fill.color.empty()) {
                     o.fill.color = std::string(o.type == ObjectType::Shape ? k_default_shape_fill
                                                                            : k_default_box_fill);
                 }
                 // A gradient starts from the box's colour to black.
                 if (*kind == canvas::FillKind::Gradient && o.fill.gradient.stops.size() < 2) {
                     const std::string from =
                         o.fill.color.empty() ? std::string("#ffffff") : o.fill.color;
                     o.fill.gradient.stops = {{0.0, from}, {1.0, "#000000"}};
                 }
                 return EditResult::success();
             },
             // What paints: a solid fill with no colour reads as none; a
             // picture fill reads as one even before its picture is chosen.
             [](const Seen& s) -> json {
                 const auto& fill = s.obj.fill;
                 return fill.kind == canvas::FillKind::Picture || canvas::fill_paints(fill)
                            ? std::string(canvas::to_string(fill.kind))
                            : std::string("none");
             }},
    // A gradient's: its kind, its direction, and the colours at its ends
    // (the first stop and the last; any between are kept).
    enum_row<&canvas::gradient_kind_from_string, &Object::fill, &canvas::Fill::gradient,
             &canvas::Gradient::kind>("gradient_kind", "invalid gradient"),
    angle_row<&Object::fill, &canvas::Fill::gradient, &canvas::Gradient::angle>("gradient_angle"),
    number_row<&Object::fill, &canvas::Fill::gradient, &canvas::Gradient::center_x>(
        "gradient_center_x", "expected a share", k_share_range),
    number_row<&Object::fill, &canvas::Fill::gradient, &canvas::Gradient::center_y>(
        "gradient_center_y", "expected a share", k_share_range),
    Property{"gradient_from",
             [](const Property&, Object& o, const json& v) {
                 return set_gradient_end(o.fill.gradient, true, v);
             },
             [](const Seen& s) -> json {
                 const auto& stops = s.obj.fill.gradient.stops;
                 return stops.empty() ? std::string() : stops.front().color;
             }},
    Property{"gradient_to",
             [](const Property&, Object& o, const json& v) {
                 return set_gradient_end(o.fill.gradient, false, v);
             },
             [](const Seen& s) -> json {
                 const auto& stops = s.obj.fill.gradient.stops;
                 return stops.size() < 2 ? std::string() : stops.back().color;
             }},
    Property{"fill_picture_file",
             [](const Property&, Object& o, const json& v) {
                 auto s = pv::text(v);
                 if (!s || s->empty()) {
                     return EditResult::fail("picture filename required");
                 }
                 o.fill.picture.file = std::move(*s);
                 o.fill.kind = canvas::FillKind::Picture;
                 return EditResult::success();
             },
             read_member<&Object::fill, &canvas::Fill::picture, &canvas::PictureFill::file>},
    fit_row<&Object::fill, &canvas::Fill::picture, &canvas::PictureFill::fit>("fill_picture_fit"),
    optional_color_row<&Object::line, &canvas::Line::color>("stroke"),
    enum_row<&canvas::line_dash_from_string, &Object::line, &canvas::Line::dash>(
        "line_dash", "invalid line dash"),
    number_row<&Object::line, &canvas::Line::width>("stroke_width", "invalid border width",
                                                    k_size_range),
    // Effects: each field by its own name, so a toggle or a field writes one.
    flag_row<&Object::effects, &canvas::Effects::shadow, &canvas::Shadow::on>("shadow_on"),
    color_row<&Object::effects, &canvas::Effects::shadow, &canvas::Shadow::color>("shadow_color"),
    size_row<&Object::effects, &canvas::Effects::shadow, &canvas::Shadow::blur>("shadow_blur"),
    size_row<&Object::effects, &canvas::Effects::shadow, &canvas::Shadow::distance>(
        "shadow_distance"),
    angle_row<&Object::effects, &canvas::Effects::shadow, &canvas::Shadow::angle>("shadow_angle"),
    flag_row<&Object::effects, &canvas::Effects::glow, &canvas::Glow::on>("glow_on"),
    color_row<&Object::effects, &canvas::Effects::glow, &canvas::Glow::color>("glow_color"),
    size_row<&Object::effects, &canvas::Effects::glow, &canvas::Glow::size>("glow_size"),
    size_row<&Object::effects, &canvas::Effects::soft_edge>("soft_edge"),
    color_row<&Object::effects, &canvas::Effects::text_outline, &canvas::TextOutline::color>(
        "text_outline_color"),
    size_row<&Object::effects, &canvas::Effects::text_outline, &canvas::TextOutline::width>(
        "text_outline_width"),
    flag_row<&Object::effects, &canvas::Effects::text_shadow, &canvas::Shadow::on>(
        "text_shadow_on"),
    color_row<&Object::effects, &canvas::Effects::text_shadow, &canvas::Shadow::color>(
        "text_shadow_color"),
    size_row<&Object::effects, &canvas::Effects::text_shadow, &canvas::Shadow::blur>(
        "text_shadow_blur"),
    size_row<&Object::effects, &canvas::Effects::text_shadow, &canvas::Shadow::distance>(
        "text_shadow_distance"),
    angle_row<&Object::effects, &canvas::Effects::text_shadow, &canvas::Shadow::angle>(
        "text_shadow_angle"),
    // A picture's adjustments.
    number_row<&Object::picture, &canvas::Picture::crop, &canvas::Crop::left>(
        "crop_left", "expected a crop", k_crop_range),
    number_row<&Object::picture, &canvas::Picture::crop, &canvas::Crop::top>(
        "crop_top", "expected a crop", k_crop_range),
    number_row<&Object::picture, &canvas::Picture::crop, &canvas::Crop::right>(
        "crop_right", "expected a crop", k_crop_range),
    number_row<&Object::picture, &canvas::Picture::crop, &canvas::Crop::bottom>(
        "crop_bottom", "expected a crop", k_crop_range),
    enum_row<&canvas::recolor_from_string, &Object::picture, &canvas::Picture::recolor>(
        "recolor", "invalid recolor"),
    color_row<&Object::picture, &canvas::Picture::tint>("tint"),
    number_row<&Object::picture, &canvas::Picture::transparency>(
        "picture_transparency", "expected a transparency", k_share_range),
    // A video's.
    enum_row<&canvas::video_start_from_string, &Object::video, &canvas::Video::start>(
        "video_start", "invalid video start"),
    flag_row<&Object::video, &canvas::Video::loop>("video_loop"),
    flag_row<&Object::video, &canvas::Video::mute>("video_mute"),
    Property{"video_poster",
             [](const Property&, Object& o, const json& v) {
                 auto s = pv::text(v);
                 if (!s) {
                     return EditResult::fail("expected a picture");
                 }
                 o.video.poster = std::move(*s);
                 return EditResult::success();
             },
             read_member<&Object::video, &canvas::Video::poster>},
    // Paragraphs.
    enum_row<&canvas::bullets_from_string, &Object::paragraph, &canvas::Paragraph::bullets>(
        "bullets", "invalid bullets"),
    paragraph_size_row<&canvas::Paragraph::space_before, &model::LineFormat::before_pct>(
        "space_before"),
    paragraph_size_row<&canvas::Paragraph::space_after, &model::LineFormat::after_pct>(
        "space_after"),
    paragraph_size_row<&canvas::Paragraph::indent, &model::LineFormat::indent_pct>("indent"),
    flag_row<&Object::paragraph, &canvas::Paragraph::shrink_to_fit>("shrink_to_fit"),
    flag_row<&Object::paragraph, &canvas::Paragraph::grow_to_fit>("grow_to_fit"),
    whole_row<&Object::paragraph, &canvas::Paragraph::columns>(
        "columns", "expected a number of columns", k_columns_range),
    size_row<&Object::paragraph, &canvas::Paragraph::column_gap>("column_gap"),
    size_row<&Object::paragraph, &canvas::Paragraph::margins, &canvas::Margins::left>(
        "margin_left"),
    size_row<&Object::paragraph, &canvas::Paragraph::margins, &canvas::Margins::top>(
        "margin_top"),
    size_row<&Object::paragraph, &canvas::Paragraph::margins, &canvas::Margins::right>(
        "margin_right"),
    size_row<&Object::paragraph, &canvas::Paragraph::margins, &canvas::Margins::bottom>(
        "margin_bottom"),
    Property{"shape_kind",
             [](const Property&, Object& o, const json& v) {
                 const auto kind = pv::named(
                     v, [](std::string_view s) { return geom::shape_kind_from_string(s); },
                     [](geom::ShapeKind k) { return geom::to_string(k); });
                 if (!kind) {
                     return EditResult::fail("unknown shape");
                 }
                 // The adjustments are re-clamped into the new kind's window.
                 o.shape_kind = *kind;
                 o.shape_adjust = geom::clamp_adjust(o.shape_kind, o.shape_adjust);
                 return EditResult::success();
             },
             read_name<&Object::shape_kind>},
    adjust_row<&geom::ShapeAdjust::corner>("shape_corner", k_corner_range),
    Property{"shape_points",
             [](const Property&, Object& o, const json& v) {
                 const auto n = pv::whole(v);
                 if (!n) {
                     return EditResult::fail("expected a number of points");
                 }
                 auto adjust = o.shape_adjust;
                 adjust.points = *n;
                 o.shape_adjust = geom::clamp_adjust(o.shape_kind, adjust);
                 return EditResult::success();
             },
             [](const Seen& s) -> json { return s.adjust.points; }, k_points_range},
    adjust_row<&geom::ShapeAdjust::inner>("shape_inner", k_inner_range),
    adjust_row<&geom::ShapeAdjust::head>("shape_head", k_head_range),
    adjust_row<&geom::ShapeAdjust::thickness>("shape_thickness", k_thickness_range),
    // A table's.
    Property{"table_rows",
             [](const Property&, Object& o, const json& v) {
                 return set_table_size(o.table, true, v);
             },
             read_member<&Object::table, &canvas::Table::rows>, k_table_side_range},
    Property{"table_columns",
             [](const Property&, Object& o, const json& v) {
                 return set_table_size(o.table, false, v);
             },
             read_member<&Object::table, &canvas::Table::columns>, k_table_side_range},
    flag_row<&Object::table, &canvas::Table::header>("table_header"),
    flag_row<&Object::table, &canvas::Table::banding>("table_banding"),
    color_row<&Object::table, &canvas::Table::border_color>("table_border_color"),
    number_row<&Object::table, &canvas::Table::border_width>(
        "table_border_width", "expected a width", k_table_border_range),
    Property{"table_cells",
             [](const Property&, Object& o, const json& v) {
                 if (!v.is_array()) {
                     return EditResult::fail("expected the cells");
                 }
                 const auto count = static_cast<std::size_t>(o.table.rows) * static_cast<std::size_t>(o.table.columns);
                 std::vector<std::string> cells(count);
                 for (std::size_t i = 0; i < count && i < v.size(); ++i) {
                     if (v[i].is_string()) {
                         cells[i] = v[i].get<std::string>();
                     }
                 }
                 o.table.cells = std::move(cells);
                 return EditResult::success();
             },
             read_member<&Object::table, &canvas::Table::cells>},
    Property{"shape_path",
             [](const Property&, Object& o, const json& v) {
                 if (!v.is_array()) {
                     return EditResult::fail("expected points");
                 }
                 std::vector<geom::PathPoint> path;
                 for (const auto& entry : v) {
                     auto point = canvas::path_point_from_json(entry);
                     if (!point) {
                         return EditResult::fail("expected points");
                     }
                     point->x = std::clamp(point->x, 0.0, 1.0);
                     point->y = std::clamp(point->y, 0.0, 1.0);
                     path.push_back(*point);
                 }
                 o.shape_adjust.path = std::move(path);
                 return EditResult::success();
             },
             [](const Seen& s) -> json { return drawn_points(s.adjust); }},
    Property{"shape_closed",
             [](const Property&, Object& o, const json& v) {
                 const bool was = o.shape_adjust.closed;
                 auto result = set_flag_field(o.shape_adjust.closed, v);
                 if (result && o.shape_adjust.closed != was) {
                     // Joining up changes the curve at the ends.
                     fit_drawn_box(o);
                 }
                 return result;
             },
             [](const Seen& s) -> json { return s.adjust.closed; }},
    // An open outline's ends: none, an arrow or a dot.
    enum_row<&canvas::line_end_from_string, &Object::line, &canvas::Line::start>(
        "line_start", "invalid line end"),
    enum_row<&canvas::line_end_from_string, &Object::line, &canvas::Line::end>(
        "line_end", "invalid line end"),
    enum_row<&indicator_fallback_from_string, &Object::indicator_fallback>(
        "indicator_fallback", "invalid indicator fallback"),
    enum_row<&canvas::indicator_shows_from_string, &Object::indicator_shows>(
        "indicator_shows", "invalid indicator content"),
    enum_row<&parse::section_label_from_string, &Object::indicator_label>(
        "indicator_label", "invalid indicator label"),
    number_row<&Object::indicator_gap>("indicator_gap", "expected an indicator gap",
                                       k_indicator_gap_range),
    flag_row<&Object::clock_24h>("clock_24h"),
    flag_row<&Object::clock_seconds>("clock_seconds"),
    Property{"clock_mode",
             [](const Property&, Object& o, const json& v) {
                 const auto mode = pv::named(
                     v, [](std::string_view s) { return canvas::clock_mode_from_string(s); },
                     [](canvas::ClockMode m) { return canvas::to_string(m); });
                 // A video's countdown is a theme's element of its own.
                 if (!mode || (*mode == canvas::ClockMode::Countdown && o.clock_mode != *mode)) {
                     return EditResult::fail("invalid clock");
                 }
                 o.clock_mode = *mode;
                 return EditResult::success();
             },
             read_name<&Object::clock_mode>},
    // The timer a clock follows, and what it does once time runs out.
    enum_row<&canvas::clock_follows_from_string, &Object::clock_timer, &canvas::ClockTimer::follows>(
        "clock_follows", "invalid timer"),
    Property{"clock_timer_name",
             [](const Property&, Object& o, const json& v) {
                 auto s = pv::text(v);
                 if (!s) {
                     return EditResult::fail("expected a timer's name");
                 }
                 o.clock_timer.name = std::move(*s);
                 return EditResult::success();
             },
             read_member<&Object::clock_timer, &canvas::ClockTimer::name>},
    enum_row<&canvas::clock_end_from_string, &Object::clock_timer, &canvas::ClockTimer::at_end>(
        "clock_at_end", "invalid end"),
    color_row<&Object::clock_timer, &canvas::ClockTimer::over_color>("clock_over_color"),
    reading(color_row<&Object::upcoming_color>("upcoming_color"),
            [](const Seen& s) -> json {
                return s.obj.upcoming_color.empty() ? std::string(k_default_upcoming_color)
                                                    : s.obj.upcoming_color;
            }),
    flag_row<&Object::show_chords>("show_chords"),
    whole_row<&Object::chords, &layout::ChordStyle::size_pct>(
        "chord_size_pct", "expected a chord size", k_chord_size_range),
    whole_row<&Object::chords, &layout::ChordStyle::gap_pct>(
        "chord_gap_pct", "expected a chord gap", k_chord_gap_range),
    color_row<&Object::chords, &layout::ChordStyle::color>("chord_color"),
    Property{"upcoming_font_size",
             [](const Property&, Object& o, const json& v) {
                 const auto n = pv::whole(v);
                 if (!n) {
                     return EditResult::fail("expected a font size");
                 }
                 // 0 follows the box's own size.
                 o.upcoming_font_size = *n <= 0 ? 0 : k_font_size_range.clamp(*n);
                 return EditResult::success();
             },
             [](const Seen& s) -> json {
                 return s.obj.upcoming_font_size > 0 ? s.obj.upcoming_font_size : s.type.font_size;
             },
             k_font_size_range},
    upcoming_flag_row<&Object::upcoming_bold, &Object::bold>("upcoming_bold"),
    upcoming_flag_row<&Object::upcoming_italic, &Object::italic>("upcoming_italic"),
    upcoming_flag_row<&Object::upcoming_underline, &Object::underline>("upcoming_underline"),
};

}  // namespace

EditResult set_flag_field(bool& field, const json& v)
{
    const auto on = pv::flag(v);
    if (!on) {
        return EditResult::fail("expected on or off");
    }
    field = *on;
    return EditResult::success();
}

EditResult set_color_field(std::string& field, const json& v)
{
    auto s = pv::text(v);
    if (!s || s->empty()) {
        return EditResult::fail("color required");
    }
    field = std::move(*s);
    return EditResult::success();
}

EditResult set_object_property(Object& obj, std::string_view name, const nlohmann::json& value)
{
    for (const auto& property : k_properties) {
        if (property.name == name) {
            return property.apply(property, obj, value);
        }
    }
    return EditResult::fail("unknown property " + std::string(name));
}

json object_property_ranges(const Object& obj)
{
    json out = json::object();
    for (const auto& property : k_properties) {
        if (property.range) {
            Range range = *property.range;
            if (property.name == "shape_head") {
                range.max = geom::head_max(obj.shape_kind);
            }
            out[std::string(property.name)] = range;
        }
    }
    return out;
}

json object_property_values(const Object& obj)
{
    const canvas::BoxType type = painted_type(obj);
    const geom::ShapeAdjust adjust = geom::clamp_adjust(obj.shape_kind, obj.shape_adjust);
    // Halves round up, as the ribbon's own Math.round did.
    const auto px = [](double v) { return static_cast<int>(std::floor(v + 0.5)); };
    json out = {
        {"x", px(obj.x)},
        {"y", px(obj.y)},
        {"width", px(obj.w)},
        {"height", px(obj.h)},
        {"rotation", obj.rotation},
    };
    const Seen seen{obj, type, adjust};
    for (const auto& property : k_properties) {
        out[std::string(property.name)] = property.read(seen);
    }
    return out;
}

}  // namespace seventhslide::freeform
