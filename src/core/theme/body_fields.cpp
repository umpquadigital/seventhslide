#include "seventhslide/theme/body_fields.hpp"

#include "seventhslide/canvas/parts.hpp"
#include "seventhslide/freeform/object_properties.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <type_traits>
#include <utility>

namespace seventhslide::theme {
namespace {

namespace pv = freeform::property_value;
using freeform::EditResult;
using json = nlohmann::json;
using canvas::Range;

constexpr util::Named<ChordShapes> k_chord_shapes_names[] = {
    {ChordShapes::Sounding, "sounding"},
    {ChordShapes::Capo, "capo"},
};
static_assert(std::size(k_chord_shapes_names) == static_cast<std::size_t>(ChordShapes::Capo) + 1);
constexpr auto k_chord_shapes_choices = util::names(k_chord_shapes_names);
constexpr util::Named<UpcomingShows> k_upcoming_shows_names[] = {
    {UpcomingShows::NextSlide, "next_slide"},
    {UpcomingShows::NextLines, "next_lines"},
};
static_assert(std::size(k_upcoming_shows_names)
              == static_cast<std::size_t>(UpcomingShows::NextLines) + 1);
constexpr auto k_upcoming_shows_choices = util::names(k_upcoming_shows_names);
/// How many lines an Upcoming box shows.
constexpr Range k_upcoming_count_range{1, k_max_upcoming_count};

/// Where a verse number sits beside the words, the first the default.
constexpr std::array<std::string_view, 3> k_verse_valign_choices = {"super", "middle", "baseline"};

// The spans the designer holds the options to.
constexpr Range k_chord_size_range{layout::k_min_chord_size_pct, layout::k_max_chord_size_pct};
constexpr Range k_chord_gap_range{0, layout::k_max_chord_gap_pct};
/// Verse numbers may be set smaller than a box's words.
constexpr Range k_verse_size_range{1, freeform::k_max_font_size};
constexpr Range k_verse_margin_range{0, k_max_verse_margin_pct};
/// A line type's own size; 0 hands the size back to the box.
constexpr Range k_line_size_range{8, freeform::k_max_font_size};

/// The field ``Path`` names in ``options``: each member of the one before
/// (``&BodyOptions::chords, &layout::ChordStyle::size_pct``).
template <auto... Path, class T>
[[nodiscard]] constexpr auto& field(T& options) noexcept
{
    return (options .* ... .* Path);
}

/// What an option read from a stored body falls back to.
const BodyOptions& defaults()
{
    static const BodyOptions fallback;
    return fallback;
}

[[nodiscard]] std::string key_of(std::string_view name)
{
    return std::string(name);
}

template <auto... Path>
void write_member(const BodyField& row, const BodyOptions& from, json& body)
{
    body[key_of(row.stored)] = field<Path...>(from);
}

template <auto... Path>
void value_member(const BodyField& row, const BodyOptions& from, json& values)
{
    values[key_of(row.designer)] = field<Path...>(from);
}

/// On or off.
template <auto... Path>
[[nodiscard]] constexpr BodyField flag_row(std::string_view stored, ElementBinding binding)
{
    return {
        .stored = stored,
        .designer = stored,
        .binding = binding,
        .kind = BodyFieldKind::Flag,
        .range = std::nullopt,
        .message = {},
        .choices = {},
        .write = write_member<Path...>,
        .read =
            [](const BodyField& row, const json& body, BodyOptions& to) {
                field<Path...>(to) = seventhslide::json::bool_or(body, key_of(row.stored).c_str(),
                                                                 field<Path...>(defaults()));
            },
        .set = [](const BodyField&, BodyOptions& to, std::string_view, const json& v) {
            return freeform::set_flag_field(field<Path...>(to), v);
        },
        .value = value_member<Path...>,
        .map = nullptr,
        .map_stored = nullptr,
    };
}

/// A text read as stored (a missing one at its default); ``Set`` is the
/// designer's writer.
template <auto Set, BodyFieldKind Kind, auto... Path>
[[nodiscard]] constexpr BodyField text_row(std::string_view stored, ElementBinding binding,
                                           std::string_view message = {},
                                           std::span<const std::string_view> choices = {})
{
    return {
        .stored = stored,
        .designer = stored,
        .binding = binding,
        .kind = Kind,
        .range = std::nullopt,
        .message = message,
        .choices = choices,
        .write = write_member<Path...>,
        .read =
            [](const BodyField& row, const json& body, BodyOptions& to) {
                field<Path...>(to) = seventhslide::json::str_or(body, key_of(row.stored).c_str(),
                                                                field<Path...>(defaults()));
            },
        .set = [](const BodyField& row, BodyOptions& to, std::string_view, const json& v) {
            return Set(row, field<Path...>(to), v);
        },
        .value = value_member<Path...>,
        .map = nullptr,
        .map_stored = nullptr,
    };
}

[[nodiscard]] EditResult set_color(const BodyField&, std::string& to, const json& v)
{
    return freeform::set_color_field(to, v);
}

[[nodiscard]] EditResult set_font(const BodyField& row, std::string& to, const json& v)
{
    auto s = pv::text(v);
    if (!s || s->empty()) {
        return EditResult::fail(std::string(row.message));
    }
    to = std::move(*s);
    return EditResult::success();
}

[[nodiscard]] EditResult set_choice(const BodyField& row, std::string& to, const json& v)
{
    auto s = pv::text(v);
    if (!s || std::find(row.choices.begin(), row.choices.end(), *s) == row.choices.end()) {
        return EditResult::fail(std::string(row.message));
    }
    to = std::move(*s);
    return EditResult::success();
}

/// A colour that must be given.
template <auto... Path>
[[nodiscard]] constexpr BodyField color_row(std::string_view stored, ElementBinding binding)
{
    return text_row<set_color, BodyFieldKind::Color, Path...>(stored, binding);
}

/// A whole number held to ``range``, as stored and in the designer.
template <auto... Path>
[[nodiscard]] constexpr BodyField number_row(std::string_view stored, std::string_view designer,
                                             ElementBinding binding, Range range,
                                             std::string_view message)
{
    return {
        .stored = stored,
        .designer = designer,
        .binding = binding,
        .kind = BodyFieldKind::Number,
        .range = range,
        .message = message,
        .choices = {},
        .write = write_member<Path...>,
        .read =
            [](const BodyField& row, const json& body, BodyOptions& to) {
                // NOLINTNEXTLINE(bugprone-unchecked-optional-access): every Number row has one.
                field<Path...>(to) = row.range->clamp(seventhslide::json::int_or(
                    body, key_of(row.stored).c_str(), field<Path...>(defaults())));
            },
        .set =
            [](const BodyField& row, BodyOptions& to, std::string_view, const json& v) {
                const auto n = pv::whole(v);
                if (!n || !row.range) {
                    return EditResult::fail(std::string(row.message));
                }
                field<Path...>(to) = row.range->clamp(*n);
                return EditResult::success();
            },
        .value = value_member<Path...>,
        .map = nullptr,
        .map_stored = nullptr,
    };
}

/// A size in canvas pixels: stored within canvas::k_max_reach (0 or less at
/// its default), held to ``range`` in the designer, scaled with its canvas.
template <auto... Path>
[[nodiscard]] constexpr BodyField length_row(std::string_view stored, ElementBinding binding,
                                             Range range, std::string_view message)
{
    return {
        .stored = stored,
        .designer = stored,
        .binding = binding,
        .kind = BodyFieldKind::Length,
        .range = range,
        .message = message,
        .choices = {},
        .write = write_member<Path...>,
        .read =
            [](const BodyField& row, const json& body, BodyOptions& to) {
                const int v = seventhslide::json::int_or(body, key_of(row.stored).c_str(), 0);
                field<Path...>(to) = std::min(v > 0 ? v : field<Path...>(defaults()),
                                              static_cast<int>(canvas::k_max_reach));
            },
        .set =
            [](const BodyField& row, BodyOptions& to, std::string_view, const json& v) {
                const auto n = pv::whole(v);
                if (!n || !row.range) {
                    return EditResult::fail(std::string(row.message));
                }
                field<Path...>(to) = row.range->clamp(*n);
                return EditResult::success();
            },
        .value = value_member<Path...>,
        .map =
            [](BodyOptions& options, const geom::CanvasMapping& mapping) {
                auto& v = field<Path...>(options);
                v = mapping.font_size(v);
            },
        .map_stored =
            [](json& value, const geom::CanvasMapping& mapping) {
                if (value.is_number()) {
                    value = mapping.font_size(seventhslide::json::int_value(value, 0));
                }
            },
    };
}

/// An enum by its stored name (``to_string`` and ``FromString``, ``Choices``
/// its names, default first); stored only when it is not the default.
template <auto FromString, const auto& Choices, auto... Path>
[[nodiscard]] constexpr BodyField enum_row(std::string_view stored, std::string_view designer,
                                           ElementBinding binding, std::string_view message)
{
    return {
        .stored = stored,
        .designer = designer,
        .binding = binding,
        .kind = BodyFieldKind::Choice,
        .range = std::nullopt,
        .message = message,
        .choices = Choices,
        .write =
            [](const BodyField& row, const BodyOptions& from, json& body) {
                if (field<Path...>(from) != field<Path...>(defaults())) {
                    body[key_of(row.stored)] = std::string(to_string(field<Path...>(from)));
                }
            },
        .read =
            [](const BodyField& row, const json& body, BodyOptions& to) {
                field<Path...>(to) = FromString(seventhslide::json::str_or(
                    body, key_of(row.stored).c_str(), to_string(field<Path...>(defaults()))));
            },
        .set =
            [](const BodyField& row, BodyOptions& to, std::string_view, const json& v) {
                using Enum = std::remove_cvref_t<decltype(field<Path...>(to))>;
                const auto value = pv::named(
                    v, [](std::string_view s) { return FromString(s); },
                    [](Enum e) { return to_string(e); });
                if (!value) {
                    return EditResult::fail(std::string(row.message));
                }
                field<Path...>(to) = *value;
                return EditResult::success();
            },
        .value =
            [](const BodyField& row, const BodyOptions& from, json& values) {
                values[key_of(row.designer)] = std::string(to_string(field<Path...>(from)));
            },
        .map = nullptr,
        .map_stored = nullptr,
    };
}

[[nodiscard]] EditResult set_line_type_field(canvas::LineType& type, std::string_view part,
                                             const json& v)
{
    if (part == "family" || part == "color") {
        auto s = pv::text(v);
        if (!s) {
            return EditResult::fail(part == "family" ? "expected a font" : "expected a color");
        }
        (part == "family" ? type.family : type.color) = std::move(*s);
        return EditResult::success();
    }
    if (part == "size") {
        const auto n = pv::whole(v);
        if (!n) {
            return EditResult::fail("expected a font size");
        }
        type.size = *n <= 0 ? 0 : k_line_size_range.clamp(*n);
        return EditResult::success();
    }
    if (part == "bold" || part == "italic" || part == "underline") {
        std::optional<bool> flag;
        if (!v.is_null()) {
            flag = pv::flag(v);
            if (!flag) {
                return EditResult::fail("expected on or off");
            }
        }
        (part == "bold" ? type.bold : part == "italic" ? type.italic : type.underline) = flag;
        return EditResult::success();
    }
    return EditResult::fail("unknown property");
}

/// A line's own type: stored as one object, six properties in the designer,
/// its size scaled with its canvas.
template <auto... Path>
[[nodiscard]] constexpr BodyField line_type_row(std::string_view stored, ElementBinding binding)
{
    return {
        .stored = stored,
        .designer = stored,
        .binding = binding,
        .kind = BodyFieldKind::LineType,
        .range = k_line_size_range,
        .message = {},
        .choices = {},
        .write = write_member<Path...>,
        .read =
            [](const BodyField& row, const json& body, BodyOptions& to) {
                if (const auto* type = seventhslide::json::find(body, key_of(row.stored).c_str())) {
                    field<Path...>(to) = type->get<canvas::LineType>();
                }
            },
        .set =
            [](const BodyField&, BodyOptions& to, std::string_view part, const json& v) {
                return set_line_type_field(field<Path...>(to), part, v);
            },
        .value =
            [](const BodyField& row, const BodyOptions& from, json& values) {
                const auto& type = field<Path...>(from);
                const auto key = [&row](std::string_view part) {
                    return key_of(row.designer) + "_" + std::string(part);
                };
                const auto flag = [](const std::optional<bool>& f) {
                    return f ? json(*f) : json(nullptr);
                };
                values[key("family")] = type.family;
                values[key("size")] = type.size;
                values[key("bold")] = flag(type.bold);
                values[key("italic")] = flag(type.italic);
                values[key("underline")] = flag(type.underline);
                values[key("color")] = type.color;
            },
        .map =
            [](BodyOptions& options, const geom::CanvasMapping& mapping) {
                auto& type = field<Path...>(options);
                if (type.size > 0) {
                    type.size = std::max(1, mapping.font_size(type.size));
                }
            },
        .map_stored =
            [](json& value, const geom::CanvasMapping& mapping) {
                if (!value.is_object()) {
                    return;
                }
                const auto it = value.find("size");
                if (it != value.end() && it->is_number() && it->get<double>() > 0) {
                    *it = std::max(1, mapping.font_size(seventhslide::json::int_value(*it, 0)));
                }
            },
    };
}

constexpr auto k_lyrics = ElementBinding::Lyrics;
constexpr auto k_bible_text = ElementBinding::BibleText;
constexpr auto k_upcoming = ElementBinding::Upcoming;
using Body = BodyOptions;
using Chords = layout::ChordStyle;

constexpr std::array k_body_fields = {
    // Lyrics: follow-lines' two line types, and the chords.
    line_type_row<&Body::active_line>("active_line", k_lyrics),
    line_type_row<&Body::other_lines>("other_lines", k_lyrics),
    flag_row<&Body::show_chords>("show_chords", k_lyrics),
    number_row<&Body::chords, &Chords::size_pct>("chord_size_pct", "chord_size_pct", k_lyrics,
                                         k_chord_size_range, "expected a chord size"),
    number_row<&Body::chords, &Chords::gap_pct>("chord_gap_pct", "chord_gap_pct", k_lyrics,
                                        k_chord_gap_range, "expected a chord gap"),
    color_row<&Body::chords, &Chords::color>("chord_color", k_lyrics),
    enum_row<chord_shapes_from_string, k_chord_shapes_choices, &Body::chord_shapes>(
        "chord_shapes", "chord_shapes", k_lyrics, "invalid chord shapes"),
    // BibleText: the verse numbers' run.
    flag_row<&Body::show_verse_numbers>("verse_numbers", k_bible_text),
    text_row<set_font, BodyFieldKind::Font, &Body::verse_font_family>("verse_font_family", k_bible_text,
                                                                   "font required"),
    length_row<&Body::verse_font_size>("verse_font_size", k_bible_text, k_verse_size_range,
                                    "expected a font size"),
    flag_row<&Body::verse_font_bold>("verse_font_bold", k_bible_text),
    flag_row<&Body::verse_font_italic>("verse_font_italic", k_bible_text),
    color_row<&Body::verse_color>("verse_color", k_bible_text),
    text_row<set_choice, BodyFieldKind::Choice, &Body::verse_valign>(
        "verse_valign", k_bible_text, "invalid verse number position", k_verse_valign_choices),
    number_row<&Body::verse_margin_right_pct>("verse_margin_right_pct", "verse_margin_pct", k_bible_text,
                                           k_verse_margin_range, "expected a margin"),
    // Upcoming: which lines still to come it shows.
    enum_row<upcoming_shows_from_string, k_upcoming_shows_choices, &Body::upcoming_shows>(
        "next_shows", "next_shows", k_upcoming, "invalid upcoming lines"),
    number_row<&Body::upcoming_count>("next_count", "next_count", k_upcoming, k_upcoming_count_range,
                                      "expected a line count"),
};

}  // namespace

std::span<const BodyField> body_fields() noexcept
{
    return k_body_fields;
}

std::string_view to_string(ChordShapes shapes) noexcept
{
    return util::name_of(k_chord_shapes_names, shapes);
}

ChordShapes chord_shapes_from_string(std::string_view s) noexcept
{
    return util::value_of(k_chord_shapes_names, s);
}

std::string_view to_string(UpcomingShows shows) noexcept
{
    return util::name_of(k_upcoming_shows_names, shows);
}

UpcomingShows upcoming_shows_from_string(std::string_view s) noexcept
{
    return util::value_of(k_upcoming_shows_names, s);
}

}  // namespace seventhslide::theme
