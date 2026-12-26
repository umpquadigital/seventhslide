#include "media_json.hpp"

#include "checked_json.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/record_json.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// The largest media file that is declared, 4 TiB: a sum of a million sizes
/// is still a number.
constexpr std::int64_t k_largest_media_file = std::int64_t{1} << 42;

/// Whether each name in ``path`` is kept as it is.
bool has_kept_names(std::string_view path)
{
    while (!path.empty()) {
        const auto name = path.substr(0, path.find('/'));
        if (!is_kept_text(name)) {
            return false;
        }
        path.remove_prefix(std::min(path.size(), name.size() + 1));
    }
    return true;
}

}  // namespace

json media_to_json(const db::MediaDigest& media)
{
    return {{"path", media.path}, {"size", media.size}, {"root", media.root}};
}

db::MediaDigest media_from_json(const json& entry)
{
    db::MediaDigest out{text_of(member(entry, "path")), number_in(entry, "size", 0, k_largest_media_file + 1),
                        text_of(member(entry, "root")), std::nullopt};
    if (!is_fingerprint(out.root)) {
        refuse("No root of a media file: " + seventhslide::json::brief(json(out.root)));
    }
    return out;
}

void check_media_path(std::string_view path)
{
    if (!db::is_sync_media_path(path) || !has_kept_names(path)) {
        refuse("No media file of a library: " + seventhslide::json::brief(json(path)));
    }
}

}  // namespace seventhslide::sync
