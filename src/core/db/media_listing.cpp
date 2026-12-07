#include "seventhslide/db/media_listing.hpp"

#include "seventhslide/db/search_text.hpp"

#include <optional>
#include <utility>

namespace seventhslide::db {
MediaListing list_media(MediaRepository& repo,
                        MediaKind kind,
                        std::optional<std::int64_t> folder,
                        std::string_view query)
{
    const SearchQuery search(query);
    const auto matches = [&search](std::string_view text) { return search.matches(text); };
    MediaListing out;

    for (auto& f : repo.folders(kind).children(folder)) {
        if (f.id && matches(f.name)) {
            out.folders.push_back(std::move(f));
        }
    }

    if (folder) {
        for (auto& [item_id, file] : repo.list_folder_files(kind, *folder)) {
            if (!matches(file.title()) && !matches(file.filename)) {
                continue;
            }
            auto title = file.title();
            out.files.push_back({item_id, std::move(file.filename), std::move(title)});
        }
        return out;
    }

    // The root lists only unfiled files; the rest stay inside their folders.
    for (auto& file : repo.list_unfiled_files(kind)) {
        if (!matches(file.title()) && !matches(file.filename)) {
            continue;
        }
        auto title = file.title();
        out.files.push_back({-1, std::move(file.filename), std::move(title)});
    }
    return out;
}

}  // namespace seventhslide::db
