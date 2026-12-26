#pragma once

// A media file as a change file or a snapshot declares it:
//
//     {"path":"images/a.png","size":1234,"root":"<64 hex>"}
//
// Another computer's is checked, and what is wrong refused with
// ``std::invalid_argument``. Not part of the public API.
// Seam: nlohmann/json.

#include "seventhslide/db/sync_bookkeeping.hpp"

#include <nlohmann/json.hpp>

#include <string_view>

namespace seventhslide::sync {

[[nodiscard]] nlohmann::json media_to_json(const db::MediaDigest& media);

/// What ``entry``, an object, declares, with no version. Whether its path is
/// one of a library is for ``check_media_path``.
[[nodiscard]] db::MediaDigest media_from_json(const nlohmann::json& entry);

/// Throws unless a library may have a media file at ``path``, and keeps its
/// name in the database.
void check_media_path(std::string_view path);

}  // namespace seventhslide::sync
