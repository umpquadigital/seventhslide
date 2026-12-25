#pragma once

// The names of the canvas's enums, and back. An enum that goes by name has its
// table of names (util::Named) directly after it, and an ``enum_names`` that
// gives the table; both stand before anything that asks for a name.
//
// Plain C++20 (no Qt).

#include "seventhslide/util/enum_names.hpp"

#include <string_view>

namespace seventhslide::canvas {

/// An enum with an ``enum_names`` beside it.
template <class E>
concept NamedEnum = requires(E value) { enum_names(value); };

template <NamedEnum E>
[[nodiscard]] constexpr std::string_view to_string(E value) noexcept
{
    return util::name_of(enum_names(value), value);
}

template <NamedEnum E>
[[nodiscard]] constexpr E from_string(std::string_view name) noexcept
{
    return util::value_of(enum_names(E{}), name);
}

}  // namespace seventhslide::canvas
