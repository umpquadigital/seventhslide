#pragma once

// The files the media library shows at one folder, for one search box.
//
// The operator console and the phone remote browse the same library and must
// agree on the rules - which files a folder holds, that the root shows only
// unfiled ones, and of those only the visible. Those rules live here so there
// is one copy to change.

#include "seventhslide/db/media_kind.hpp"
#include "seventhslide/db/media_repository.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace seventhslide::db {

/**
 * Files to show at ``folder`` (nullopt = the root).
 *
 * ``query`` filters by case-insensitive substring against both a file's title
 * and its filename; empty matches everything.
 */
[[nodiscard]] std::vector<FiledMediaFile> list_media(MediaRepository& repo,
                                                     MediaKind kind,
                                                     std::optional<std::int64_t> folder,
                                                     std::string_view query);

}  // namespace seventhslide::db
