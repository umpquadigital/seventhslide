#pragma once

// An enum read from the canvas's stored forms. Internal to src/core/canvas.

#include "seventhslide/canvas/enum_names.hpp"
#include "seventhslide/json/read.hpp"

#include <nlohmann/json.hpp>

#include <string>

namespace seventhslide::canvas {

/// The enumerator ``j[key]`` names; ``fallback`` when it is not a string, and
/// the first in the enum's table when it names none.
template <NamedEnum E>
[[nodiscard]] E enum_or(const nlohmann::json& j, const char* key, E fallback)
{
    const auto* v = json::find(j, key);
    return v != nullptr && v->is_string() ? from_string<E>(v->get_ref<const std::string&>())
                                          : fallback;
}

}  // namespace seventhslide::canvas
