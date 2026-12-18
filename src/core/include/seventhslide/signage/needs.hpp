#pragma once

// What an entry needs on a computer before it may play: the media files its
// copy plays, and the fonts its Freeform document names. An entry is ready
// when all of them are there (plan.hpp); its themes' backgrounds and fonts
// are its program's outputs', not its own.
//
// Seam: plain C++20 + nlohmann/json.

#include <nlohmann/json.hpp>

#include <set>
#include <string>
#include <string_view>

namespace seventhslide::signage {

struct EntryNeeds {
    /// Each file, by its path under the media folder ("images/<name>",
    /// "videos/<name>", "audio/<name>", "freeform_media/<owner>/<name>").
    std::set<std::string> files;
    /// The font families its document names.
    std::set<std::string> families;

    [[nodiscard]] bool operator==(const EntryNeeds&) const = default;
};

/// What an entry of ``item_type`` whose copy is ``data`` needs: a picture's
/// file, an image folder's pictures, a video's or a sound's file, every file a
/// Freeform document names (``freeform::visit_document_media``) and its fonts,
/// and the fonts any copy's words name in their markup. A web page and a
/// live source need none of their own. Only what can be a library's media
/// file is named (``db::is_sync_media_path``).
[[nodiscard]] EntryNeeds needs_of(std::string_view item_type, const nlohmann::json& data);

}  // namespace seventhslide::signage
