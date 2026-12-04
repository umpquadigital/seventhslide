// SyncEngine: folders moved into each other.
//
// One slice of SyncEngine (declared in sync_engine.hpp): open_folder_cycles,
// which finds the folders that two computers' moves left going round in a
// circle, reached from no top folder, and puts one of each circle at the
// top, as a change made here.
// Seam: db (the folder tables).

#include "seventhslide/sync/sync_engine.hpp"

#include "sync_engine_internal.hpp"

#include "seventhslide/db/query.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace seventhslide::sync {
namespace {

/// Whether ``r`` is a folder's parent: a column naming another record of its
/// own table.
bool names_parent(const db::SyncReference& r)
{
    return r.in == db::RefIn::Column && r.table == r.target;
}

/// The uid of one folder of each cycle in ``parent``'s table: its smallest,
/// the one every computer with that cycle picks. Each folder is gone through
/// once, however deep the tree.
std::vector<std::string> one_of_each_cycle(db::Database& db, const db::SyncReference& parent)
{
    struct Folder {
        std::int64_t parent = 0;
        std::string uid;
        /// The chain it was followed in: the folder that one began at.
        std::optional<std::int64_t> chain;
    };
    std::map<std::int64_t, Folder> folders;  // those in another folder
    auto q = db::prepare_forward_only(db,
                                      QStringLiteral("SELECT id, %1, uid FROM %2 WHERE %1 IS NOT NULL")
                                          .arg(db::sql_text(parent.field), db::sql_text(parent.table)),
                                      "read the folders");
    db::exec(q, {}, "read the folders");
    while (q.next()) {
        folders.emplace(q.value(0).toLongLong(),
                        Folder{q.value(1).toLongLong(), q.value(2).toString().toStdString(), std::nullopt});
    }
    std::vector<std::string> out;
    for (const auto id : std::views::keys(folders)) {
        // Up from folder to folder, to the top or to one followed already.
        auto at = folders.find(id);
        while (at != folders.end() && !at->second.chain) {
            at->second.chain = id;
            at = folders.find(at->second.parent);
        }
        if (at == folders.end() || at->second.chain != id) {
            continue;
        }
        // Back at one of its own: a cycle.
        auto smallest = at->second.uid;
        for (auto up = folders.find(at->second.parent); up != at; up = folders.find(up->second.parent)) {
            smallest = std::min(smallest, up->second.uid);
        }
        out.push_back(std::move(smallest));
    }
    return out;
}

}  // namespace

void SyncEngine::open_folder_cycles(SyncResult& result)
{
    // Only an editor's change counts everywhere. And only on the whole of what
    // came: a file not applied yet may open the cycle.
    if (!writes_snapshots_ || holds_only_ || result.files_waiting > 0
        || applied_from(book_.applied(), machine_) < book_.last_sent()) {
        return;
    }
    const auto has_cycle = [&](const db::SyncReference& r) {
        return names_parent(r) && !one_of_each_cycle(db_, r).empty();
    };
    if (std::ranges::none_of(db::k_sync_references, has_cycle) || behind()) {
        return;
    }
    // Found again under the lock: the window may have moved one since.
    std::vector<RecordName> opened;
    db::Transaction tx(db_);
    for (const auto& r : db::k_sync_references) {
        if (!names_parent(r)) {
            continue;
        }
        for (const auto& uid : one_of_each_cycle(db_, r)) {
            db::exec(db_,
                     QStringLiteral("UPDATE %1 SET %2 = NULL WHERE uid = ?")
                         .arg(db::sql_text(r.table), db::sql_text(r.field)),
                     {db::sql_text(uid)}, "open a cycle of folders");
            opened.emplace_back(r.table, uid);
        }
    }
    tx.commit();
    for (const auto& [table, uid] : opened) {
        result.changed.add(table, uid);
    }
}

}  // namespace seventhslide::sync
