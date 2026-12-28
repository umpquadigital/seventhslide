#include "seventhslide/sync/library_media.hpp"

#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/freeform/own_media.hpp"
#include "seventhslide/model/static_media.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <system_error>
#include <utility>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// What the library calls media file ``path``.
std::string title_of(db::Database& db, const std::string& path)
{
    const auto slash = path.find('/');
    const auto folder = path.substr(0, slash);
    const auto name = path.substr(slash + 1);
    if (folder == model::k_freeform_media_subdir) {
        // A Freeform's own file is called what it was brought in as.
        if (const auto own = freeform::own_media_at(name)) {
            return freeform::own_media_title(own->name);
        }
        return name;
    }
    for (const auto& f : db::k_sync_files) {
        if (f.folder == folder && f.in == db::FileIn::Key) {
            if (const auto record = db::read_record(db, f.table, name)) {
                const auto title = record->value("display_name", std::string());
                if (!title.empty()) {
                    return title;
                }
            }
        }
    }
    return name;
}

}  // namespace

std::vector<std::string> files_owned(db::Database& db)
{
    std::vector<std::string> out;
    for (const auto& f : db::k_sync_files) {
        for (const auto& key : db::record_keys(db, f.table)) {
            // A file's record owns it by its key; a record naming files by
            // URL (an output) is read for them.
            const auto paths = f.in == db::FileIn::Key
                                   ? db::files_owned(f.table, key, json())
                                   : db::files_owned(f.table, key, db::read_record(db, f.table, key).value_or(json()));
            out.insert(out.end(), paths.begin(), paths.end());
        }
    }
    std::ranges::sort(out);
    const auto [first, last] = std::ranges::unique(out);
    out.erase(first, last);
    return out;
}

MediaHere media_here(db::Database& db)
{
    MediaHere here;
    here.owned = files_owned(db);
    for (auto& digest : db::SyncBookkeeping(db).media_digests()) {
        auto path = digest.path;
        here.declared.emplace(std::move(path), std::move(digest));
    }
    return here;
}

MediaUse media_use(db::Database& db, const std::filesystem::path& media, const MediaHere& here, std::int64_t limit)
{
    struct File {
        std::string path;
        std::int64_t size = 0;
        bool declared = false;
        std::optional<db::SyncVersion> version;
    };
    std::vector<File> files;
    for (const auto& path : here.owned) {
        if (const auto declared = here.declared.find(path); declared != here.declared.end()) {
            files.push_back({path, declared->second.size, true, declared->second.version});
        } else {
            // Made here and not sent yet (or lost before it was): as it is on
            // the disk.
            std::error_code ec;
            const auto size = std::filesystem::file_size(media / path, ec);
            files.push_back({path, ec ? 0 : static_cast<std::int64_t>(size), false, std::nullopt});
        }
    }
    // Declared first, the earliest first; then those made here, by name.
    std::ranges::sort(files, [](const File& a, const File& b) {
        if (a.declared != b.declared) {
            return a.declared;
        }
        if (a.version != b.version) {
            return a.version < b.version;
        }
        return a.path < b.path;
    });
    MediaUse use;
    use.limit = limit;
    for (const auto& f : files) {
        if (limit <= 0 || use.used + f.size <= limit) {
            use.used += f.size;
            continue;
        }
        std::error_code ec;
        use.over.push_back({f.path, f.size, title_of(db, f.path),
                            !f.declared && std::filesystem::exists(media / f.path, ec)});
    }
    return use;
}

std::vector<db::MediaDigest> missing_media(const std::filesystem::path& media, const MediaHere& here, const MediaUse& use)
{
    std::set<std::string> over;
    for (const auto& o : use.over) {
        over.insert(o.path);
    }
    std::vector<db::MediaDigest> out;
    for (const auto& path : here.owned) {
        std::error_code ec;
        if (!over.contains(path) && !std::filesystem::exists(media / path, ec)) {
            const auto declared = here.declared.find(path);
            out.push_back(declared != here.declared.end() ? declared->second
                                                          : db::MediaDigest{path, 0, {}, std::nullopt});
        }
    }
    return out;
}

std::optional<db::MediaDigest> read_digest(const std::filesystem::path& media, const PieceHashes& pieces,
                                           const std::string& path, const std::function<void()>& before_piece)
{
    const auto file = media / path;
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto hashes = pieces.of(path, file, before_piece);
    if (!hashes) {
        return std::nullopt;
    }
    return db::MediaDigest{path, static_cast<std::int64_t>(size), media_root(*hashes)};
}

std::map<std::string, db::MediaDigest> read_digests(const std::filesystem::path& media, const PieceHashes& pieces,
                                                    const std::set<std::string>& paths,
                                                    const std::function<void()>& before_piece)
{
    std::map<std::string, db::MediaDigest> out;
    for (const auto& path : paths) {
        if (auto digest = read_digest(media, pieces, path, before_piece)) {
            out.emplace(path, std::move(*digest));
        }
    }
    return out;
}

void remove_unowned(db::Database& db, const std::filesystem::path& media, const PieceHashes& pieces,
                    const std::vector<std::string>& paths)
{
    if (paths.empty()) {
        return;
    }
    // Read once, however many went: an output names its files in its JSON.
    const auto owned = files_owned(db);
    for (const auto& path : paths) {
        if (!std::ranges::binary_search(owned, path)) {
            std::error_code ec;
            std::filesystem::remove(media / path, ec);
            pieces.forget(path);
        }
    }
}

}  // namespace seventhslide::sync
