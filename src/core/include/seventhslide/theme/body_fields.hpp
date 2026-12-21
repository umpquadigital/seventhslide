#pragma once

// The body options of a theme element (theme_elements.hpp's BodyOptions), each
// stated once: its stored key, its name in the designer, the binding whose
// body stores it, its kind and range, and what it does. Storing and reading an
// element, carrying it onto another canvas, the designer's properties and the
// boxes a resolved theme paints all read these rows, so a new option is one
// row.
//
// Seam: plain C++20 + nlohmann/json (no Qt).

#include "seventhslide/canvas/property_value.hpp"
#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/geom/canvas.hpp"
#include "seventhslide/theme/theme_elements.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <span>
#include <string_view>

namespace seventhslide::theme {

/// What a body option holds.
enum class BodyFieldKind {
    /// On or off.
    Flag,
    /// A colour that must be given.
    Color,
    /// A font family that must be given.
    Font,
    /// A whole number held to the row's range.
    Number,
    /// A size in canvas pixels, scaled with its canvas.
    Length,
    /// One of the row's ``choices``.
    Choice,
    /// A line's own type over the box's (canvas::LineType). In the designer
    /// it is six properties, ``<designer>_family``, ``_size``, ``_bold``,
    /// ``_italic``, ``_underline`` and ``_color``; an empty family or colour,
    /// a size of 0 or a null flag hands the field back to the box.
    LineType,
};

/// One body option. The functions are made from the path to its field by one
/// maker per kind (body_fields.cpp).
struct BodyField {
    /// Its key under a stored element's ``body``.
    std::string_view stored;
    /// Its property name in the designer (a LineType's names start with it).
    std::string_view designer;
    /// The binding whose body stores it: Lyrics, BibleText or Upcoming.
    ElementBinding binding;
    BodyFieldKind kind;
    /// The span the designer holds it to (a LineType's: its size's, past 0).
    std::optional<canvas::Range> range;
    /// What a value it refuses is told.
    std::string_view message;
    /// A Choice's names, its default first.
    std::span<const std::string_view> choices;

    /// Put it in ``body``, a stored element's body.
    void (*write)(const BodyField& row, const BodyOptions& from, nlohmann::json& body);
    /// Read it from ``body``, as a stored element is read: within its span, a
    /// missing or empty value at its default.
    void (*read)(const BodyField& row, const nlohmann::json& body, BodyOptions& to);
    /// Set it from the designer's ``value``; ``part`` is a LineType's field
    /// (``family``, ``size``, ...), empty for the rest.
    freeform::EditResult (*set)(const BodyField& row, BodyOptions& to, std::string_view part,
                                const nlohmann::json& value);
    /// Its value under its designer name(s), as the designer reads it.
    void (*value)(const BodyField& row, const BodyOptions& from, nlohmann::json& values);
    /// Carry its lengths by ``mapping``; null for an option that has none.
    void (*map)(BodyOptions& options, const geom::CanvasMapping& mapping);
    /// The same on its stored value; null for an option that has none.
    void (*map_stored)(nlohmann::json& stored, const geom::CanvasMapping& mapping);
};

/// Every body option, Lyrics' first.
[[nodiscard]] std::span<const BodyField> body_fields() noexcept;

/// Whether ``binding`` has a body: what Lyrics, BibleText and Upcoming
/// elements store their options in.
[[nodiscard]] constexpr bool has_body(ElementBinding binding) noexcept
{
    return binding == ElementBinding::Lyrics || binding == ElementBinding::BibleText
           || binding == ElementBinding::Upcoming;
}

}  // namespace seventhslide::theme
