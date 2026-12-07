#pragma once

// A name for each enumerator and back (util/enum_names.hpp), and an enum read
// from the canvas's stored forms. Internal to src/core/canvas.

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>

namespace seventhslide::canvas {

using util::Named;
using util::name_of;
using util::value_of;

/// The enumerator ``j[key]`` names in ``table``; ``fallback`` when it is not
/// a string, and the table's first row when it names none.
template <class E, std::size_t N>
[[nodiscard]] E enum_or(const nlohmann::json& j, const char* key, const Named<E> (&table)[N],
                        E fallback)
{
    const auto* v = json::find(j, key);
    return v != nullptr && v->is_string() ? value_of(table, v->get_ref<const std::string&>())
                                          : fallback;
}

}  // namespace seventhslide::canvas
