#pragma once

// Writes of one key into a JSON object, for stored forms that leave out what
// is the default.
//
// Plain C++20 + nlohmann/json (no Qt).

#include <nlohmann/json.hpp>

#include <string_view>
#include <type_traits>

namespace seventhslide::json {

/// Sets ``j[key]`` to ``v`` unless it equals ``plain``. An enum is written as
/// the name its own ``to_string`` gives.
template <class T>
void put_unless(nlohmann::json& j, std::string_view key, const T& v, const T& plain)
{
    if (v == plain) {
        return;
    }
    if constexpr (std::is_enum_v<T>) {
        j[key] = to_string(v);
    } else {
        j[key] = v;
    }
}

}  // namespace seventhslide::json
