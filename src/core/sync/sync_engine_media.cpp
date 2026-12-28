// SyncEngine: the media files the library's records own.
//
// One slice of SyncEngine (declared in sync_engine.hpp): the media against
// the size limit (media_use, missing_media), and the records the limit keeps
// here (held_back). The rest of it is library_media.hpp's.
// Seam: db (the records and the media declarations) and the media folder.

#include "seventhslide/sync/sync_engine.hpp"

#include "sync_engine_internal.hpp"

#include "seventhslide/sync/library_media.hpp"

#include <algorithm>
#include <set>

namespace seventhslide::sync {

std::vector<db::MediaDigest> SyncEngine::missing_media(const MediaUse& use)
{
    return sync::missing_media(media_, media_here(db_), use);
}

MediaUse SyncEngine::media_use()
{
    return sync::media_use(db_, media_, media_here(db_), size_limit_);
}

std::set<SyncEngine::RecordName> SyncEngine::held_back(const MediaUse& use)
{
    std::set<std::string> paths;
    std::set<std::string> names;
    for (const auto& o : use.over) {
        if (!book_.media_digest(o.path)) {
            paths.insert(o.path);
            names.insert(o.path.substr(o.path.find('/') + 1));
        }
    }
    std::set<RecordName> out;
    if (paths.empty()) {
        return out;
    }
    for (const auto& [table, key] : marked_now()) {
        if (db::never_held_back(table)) {
            continue;
        }
        const auto current = db::read_record(db_, table, key);
        if (!current) {
            continue;
        }
        // Owning it, or naming it (a folder's entry for it, a service item).
        const bool hold = std::ranges::any_of(files_of(table, key, *current),
                                              [&](const std::string& p) { return paths.contains(p); })
                          || std::ranges::any_of(db::names_in(table, key, *current),
                                                 [&](const std::string& n) { return names.contains(n); });
        if (hold) {
            out.emplace(table, key);
        }
    }
    return out;
}

}  // namespace seventhslide::sync
