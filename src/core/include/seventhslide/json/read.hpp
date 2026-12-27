#pragma once

// Tolerant reads of one key out of a JSON object.
//
// Every one of these returns the fallback for a missing key, a null, a wrong
// type, or a value that is not an object at all - so a caller can read a blob
// it did not write without checking each step.
//
// Two integer readers exist on purpose:
//   ``int_or``       rounds (a geometry value of 47.6 means 48)
//   ``style_int``    truncates: the painters and the layout engine read a
//                    theme's behaviour keys that way, and their output is
//                    pixel-compared.
// Both give the fallback for a number no ``int`` holds, as ``num_or`` does
// for one that is not finite (a value built in memory may be NaN).

#include "seventhslide/util/numbers.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::json {

/// ``j[key]`` when ``j`` is an object holding it, else null. ``Json`` is
/// ``nlohmann::json`` or ``const nlohmann::json``, for a walk that rewrites.
template <class Json>
[[nodiscard]] Json* member(Json& j, std::string_view key)
{
    const auto it = j.find(key);
    return it == j.end() ? nullptr : &*it;
}

[[nodiscard]] inline const nlohmann::json* find(const nlohmann::json& j, std::string_view key)
{
    return member(j, key);
}

[[nodiscard]] inline std::string str_or(const nlohmann::json& j,
                                        std::string_view key,
                                        std::string_view fallback = {})
{
    const auto* v = find(j, key);
    return v != nullptr && v->is_string() ? v->get<std::string>() : std::string(fallback);
}

[[nodiscard]] inline double num_or(const nlohmann::json& j, std::string_view key, double fallback)
{
    const auto* v = find(j, key);
    if (v == nullptr || !v->is_number()) {
        return fallback;
    }
    const double n = v->get<double>();
    return std::isfinite(n) ? n : fallback;
}

/// ``v`` rounded to the nearest integer, when it is a number an ``int`` holds;
/// otherwise the fallback (a hand-edited 1e12, not whatever its cast would
/// wrap to). For one element of an array; ``int_or`` reads a key.
[[nodiscard]] inline int int_value(const nlohmann::json& v, int fallback)
{
    if (!v.is_number()) {
        return fallback;
    }
    return util::int_from(std::round(v.get<double>())).value_or(fallback);
}

/// ``int_value`` of ``j[key]``.
[[nodiscard]] inline int int_or(const nlohmann::json& j, std::string_view key, int fallback)
{
    const auto* v = find(j, key);
    return v != nullptr ? int_value(*v, fallback) : fallback;
}

/// Truncated toward zero: the flat-style-key reader the painters use. A
/// number no ``int`` holds is the fallback, as for ``int_or``.
[[nodiscard]] inline int style_int(const nlohmann::json& j, std::string_view key, int fallback)
{
    const auto* v = find(j, key);
    if (v == nullptr || !v->is_number()) {
        return fallback;
    }
    return util::int_from(v->get<double>()).value_or(fallback);
}

/// A boolean; anything else is the fallback.
[[nodiscard]] inline bool bool_or(const nlohmann::json& j, std::string_view key, bool fallback)
{
    const auto* v = find(j, key);
    return v != nullptr && v->is_boolean() ? v->get<bool>() : fallback;
}

[[nodiscard]] inline nlohmann::json object_or_empty(const nlohmann::json& j, std::string_view key)
{
    const auto* v = find(j, key);
    return v != nullptr && v->is_object() ? *v : nlohmann::json::object();
}

[[nodiscard]] inline nlohmann::json array_or_empty(const nlohmann::json& j, std::string_view key)
{
    const auto* v = find(j, key);
    return v != nullptr && v->is_array() ? *v : nlohmann::json::array();
}

/// The boolean at ``j[key]``; nullopt for anything else.
[[nodiscard]] inline std::optional<bool> optional_bool(const nlohmann::json& j, std::string_view key)
{
    const auto* v = find(j, key);
    return v != nullptr && v->is_boolean() ? std::optional(v->get<bool>()) : std::nullopt;
}

/// Reads the object at ``j[key]`` into ``out``, which keeps its value when
/// there is none.
template <class T>
void read_object(const nlohmann::json& j, std::string_view key, T& out)
{
    if (const auto* v = find(j, key); v != nullptr && v->is_object()) {
        out = v->get<T>();
    }
}

/// ``j`` when it is an object, else an empty one. ``object_or_empty`` reads a
/// key.
[[nodiscard]] inline nlohmann::json as_object(const nlohmann::json& j)
{
    return j.is_object() ? j : nlohmann::json::object();
}

/// The strings in ``j`` when it is an array, skipping anything else in it;
/// empty when ``j`` is not an array.
[[nodiscard]] inline std::vector<std::string> strings_in(const nlohmann::json& j)
{
    std::vector<std::string> out;
    if (j.is_array()) {
        for (const auto& el : j) {
            if (el.is_string()) {
                out.push_back(el.get<std::string>());
            }
        }
    }
    return out;
}

/// ``strings_in`` of ``j[key]``.
[[nodiscard]] inline std::vector<std::string> strings_or_empty(const nlohmann::json& j,
                                                               std::string_view key)
{
    const auto* v = find(j, key);
    return v != nullptr ? strings_in(*v) : std::vector<std::string>{};
}

/// The objects in the list ``j[key]``, each read as a ``T``; anything else in
/// it is skipped.
template <class T>
[[nodiscard]] std::vector<T> records_or_empty(const nlohmann::json& j, std::string_view key)
{
    std::vector<T> out;
    const auto* list = find(j, key);
    if (list == nullptr || !list->is_array()) {
        return out;
    }
    for (const auto& el : *list) {
        if (el.is_object()) {
            out.push_back(el.get<T>());
        }
    }
    return out;
}

}  // namespace seventhslide::json
