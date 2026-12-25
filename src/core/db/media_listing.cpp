#include "seventhslide/db/media_listing.hpp"

#include "seventhslide/db/search_text.hpp"

#include <optional>
#include <utility>
#include <vector>

namespace seventhslide::db {
MediaListing list_media(MediaRepository& repo,
                        MediaKind kind,
                        std::optional<std::int64_t> folder,
                        std::string_view query)
{
    MediaListing out;
    out.folders = repo.folders(kind).children(folder);
    if (folder) {
        out.files = repo.list_folder_files(kind, *folder);
    } else {
        // The root lists only unfiled files; the rest stay inside their folders.
        for (auto& file : repo.list_unfiled_files(kind)) {
            out.files.push_back({.item_id = -1, .file = std::move(file)});
        }
    }

    const SearchQuery search(query);
    std::erase_if(out.folders, [&](const model::Folder& f) { return !search.matches(f.name); });
    std::erase_if(out.files, [&](const FiledMediaFile& f) {
        return !search.matches(f.file.title()) && !search.matches(f.file.filename);
    });
    return out;
}

}  // namespace seventhslide::db
