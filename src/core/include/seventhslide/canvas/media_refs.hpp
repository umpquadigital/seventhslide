#pragma once

// Every library file a stored canvas object names: one table, read by the walk
// over a stored Freeform document (freeform/media_refs.hpp). A new part that
// holds a file goes in this table and in that header's visit_media.
// Seam: plain C++20 + nlohmann/json.

#include "seventhslide/json/read.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

namespace seventhslide::canvas {

enum class MediaRefKind {
    Picture,
    Video,
};

/// One file field of a stored object: ``key`` (or ``key.sub`` when ``sub`` is
/// set) on objects of ``type``, or of every type when ``type`` is empty; when
/// ``when_key`` is set, only while the object's ``when_key`` is the string
/// ``when_value``. A key left out is never that value, so ``when_value`` is
/// one the writer always stores, never a default it leaves out.
struct ObjectMediaField {
    std::string_view type;
    std::string_view key;
    std::string_view sub;
    MediaRefKind kind;
    std::string_view when_key;
    std::string_view when_value;
};

inline constexpr ObjectMediaField k_object_media_fields[] = {
    {"image", "filename", {}, MediaRefKind::Picture, {}, {}},
    // A fill's picture, on any object, while the fill is a picture.
    {{}, "fill_picture", "file", MediaRefKind::Picture, "fill_kind", "picture"},
    // A video object's file, and the picture it shows until it plays.
    {"video", "filename", {}, MediaRefKind::Video, {}, {}},
    {"video", "video", "poster", MediaRefKind::Picture, {}, {}},
};

/// ``fn(path, kind)`` for every file field ``obj`` (a stored object) holds, in
/// table order. ``path`` is the JSON string node, so a caller may read it or
/// point it at another file. ``Json`` is ``nlohmann::json`` or ``const
/// nlohmann::json``.
template <class Json, class Fn>
void visit_object_media(Json& obj, Fn&& fn)
{
    if (!obj.is_object()) {
        return;
    }
    const auto* type = json::member(obj, "type");
    // Both arms string_view: a std::string arm and a "" arm would make the
    // result a temporary std::string, gone before type_name is read.
    const std::string_view type_name = type != nullptr && type->is_string()
        ? std::string_view(type->template get_ref<const std::string&>())
        : std::string_view{};
    for (const auto& field : k_object_media_fields) {
        if (!field.type.empty() && field.type != type_name) {
            continue;
        }
        if (!field.when_key.empty()) {
            const auto* when = json::member(obj, field.when_key);
            if (when == nullptr || !when->is_string()
                || when->template get_ref<const std::string&>() != field.when_value) {
                continue;
            }
        }
        auto* node = json::member(obj, field.key);
        if (node != nullptr && !field.sub.empty()) {
            node = json::member(*node, field.sub);
        }
        if (node != nullptr && node->is_string()) {
            fn(*node, field.kind);
        }
    }
}

}  // namespace seventhslide::canvas
