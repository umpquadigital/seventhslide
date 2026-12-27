#pragma once

// Every library file a stored canvas object names, for the walk over a stored
// Freeform document (freeform/media_refs.hpp). A new part that holds a file
// goes in visit_object_media and in that header's visit_media.

#include "seventhslide/json/read.hpp"

#include <nlohmann/json.hpp>

#include <string_view>

namespace seventhslide::canvas {

enum class MediaRefKind {
    Picture,
    Video,
};

/// ``fn(path, kind)`` for every file ``obj`` (a stored object) names. ``path``
/// is the JSON string node, so a caller may read it or point it at another
/// file. ``Json`` is ``nlohmann::json`` or ``const nlohmann::json``.
template <class Json, class Fn>
void visit_object_media(Json& obj, Fn&& fn)
{
    const auto visit = [&](Json* file, MediaRefKind kind) {
        if (file != nullptr && file->is_string()) {
            fn(*file, kind);
        }
    };
    const auto part = [&](std::string_view key, std::string_view name) -> Json* {
        auto* whole = json::member(obj, key);
        return whole != nullptr ? json::member(*whole, name) : nullptr;
    };
    const auto type = json::str_or(obj, "type");
    if (type == "image") {
        visit(json::member(obj, "filename"), MediaRefKind::Picture);
    }
    if (json::str_or(obj, "fill_kind") == "picture") {
        visit(part("fill_picture", "file"), MediaRefKind::Picture);
    }
    if (type == "video") {
        visit(json::member(obj, "filename"), MediaRefKind::Video);
        visit(part("video", "poster"), MediaRefKind::Picture);
    }
}

}  // namespace seventhslide::canvas
