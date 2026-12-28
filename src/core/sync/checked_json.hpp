#pragma once

// Reading JSON that another computer wrote for a file of the store, where all
// that is there has to be known: each thing wrong is refused with
// ``std::invalid_argument``. Not part of the public API.
// Seam: nlohmann/json.

#include "seventhslide/json/parse.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>

namespace seventhslide::sync {

[[noreturn]] inline void refuse(const std::string& why)
{
    throw std::invalid_argument(why);
}

/// ``j`` must be an object of members named in ``known`` alone.
inline void hold_to(const nlohmann::json& j, std::initializer_list<std::string_view> known)
{
    if (!j.is_object()) {
        refuse("Not an object: " + json::brief(j));
    }
    for (const auto& [name, value] : j.items()) {
        if (std::ranges::find(known, name) == known.end()) {
            refuse("A member this format does not have: " + json::brief(nlohmann::json(name)));
        }
    }
}

inline std::string text_of(const nlohmann::json& j)
{
    if (!j.is_string()) {
        refuse("Not a text: " + json::brief(j));
    }
    return j.get<std::string>();
}

/// Object ``j``'s ``name``, which must be there.
inline const nlohmann::json& member(const nlohmann::json& j, const char* name)
{
    const auto it = j.find(name);
    if (it == j.end()) {
        refuse(std::string("No ") + name);
    }
    return *it;
}

/// ``j``, said as ``name``, a whole number from ``least``, which is not below
/// 0, and below ``end``.
inline std::int64_t number_of(const nlohmann::json& j, const char* name, std::int64_t least, std::int64_t end)
{
    // One past 64 bits reads as one below 0.
    const auto n = j.is_number_integer() ? j.get<std::int64_t>() : -1;
    if (n < least || n >= end) {
        refuse(std::string(name) + " is no number it may be: " + json::brief(j));
    }
    return n;
}

/// Object ``j``'s ``name``, as ``number_of`` reads it.
inline std::int64_t number_in(const nlohmann::json& j, const char* name, std::int64_t least, std::int64_t end)
{
    return number_of(member(j, name), name, least, end);
}

/// Object ``j``'s ``name``, of the type ``type`` and holding something; null
/// when it is not there.
template <typename Json>
Json* held(Json& j, const char* name, nlohmann::json::value_t type)
{
    const auto it = j.find(name);
    if (it == j.end()) {
        return nullptr;
    }
    if (it->type() != type || it->empty()) {
        refuse(std::string(name) + " holds nothing it may: " + json::brief(*it));
    }
    return &*it;
}

/// Whether object ``j`` says ``name``: true, or not there.
inline bool flag(const nlohmann::json& j, const char* name)
{
    const auto it = j.find(name);
    if (it != j.end() && *it != true) {
        refuse(std::string(name) + " is not true: " + json::brief(*it));
    }
    return it != j.end();
}

/// Appends to ``out`` the text of the object ``rest`` with one more member,
/// ``name``, whose text ``append_value`` appends: a large one, with no copy made.
template <typename Append>
void append_object(std::string& out, const nlohmann::json& rest, std::string_view name, Append append_value)
{
    char before = '{';
    const auto begin = [&](std::string_view member) {
        out += before;
        out.append(nlohmann::json(member).dump()).append(":");
        before = ',';
    };
    const auto append_it = [&] {
        begin(name);
        append_value();
    };
    // JSON is written in the order of the names.
    bool to_come = true;
    for (const auto& [member, held] : rest.items()) {
        if (to_come && name < member) {
            append_it();
            to_come = false;
        }
        begin(member);
        out += held.dump();
    }
    if (to_come) {
        append_it();
    }
    out += '}';
}

}  // namespace seventhslide::sync
