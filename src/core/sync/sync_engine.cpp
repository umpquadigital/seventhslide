// SyncEngine: making one, and a sync from end to end.
//
// One slice of SyncEngine (declared in sync_engine.hpp): its constructor,
// shared_form, and sync, which catches up, applies, sends, sees to the
// media and writes a snapshot, in that order. The rest is split by what it
// does: sync_engine_apply.cpp (applying the others' files in order),
// sync_engine_merge.cpp (merging one change, and the deletes that stay),
// sync_engine_marks.cpp (what is marked here), sync_engine_send.cpp
// (sending what changed), sync_engine_catch_up.cpp (joining and catching
// up from a snapshot), sync_engine_snapshot.cpp (writing one) and
// sync_engine_media.cpp (the media files records own).
// Seam: db and the store (SyncStore).

#include "seventhslide/sync/sync_engine.hpp"

#include "sync_engine_internal.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/sync/library_media.hpp"

#include <utility>

namespace seventhslide::sync {

Q_LOGGING_CATEGORY(lc_engine, "seventhslide.sync", QtInfoMsg)

json shared_form(std::string_view table, const json& document)
{
    if (!document.is_object()) {
        return document;
    }
    json out = document;
    for (const auto& part : db::parts_of(table)) {
        if (const auto it = out.find(part.table); it != out.end()) {
            *it = json{{"fingerprint", crypto::sha256_hex(it->dump())}};
        }
    }
    return out;
}

SyncEngine::SyncEngine(db::Database& db, SyncStore& store, std::filesystem::path media, Identity me)
    : db_(db), book_(db), store_(store), media_(std::move(media)), key_(std::move(me.key)),
      machine_(std::move(me.machine)), computer_(fit_computer_name(me.computer))
{
}

void SyncEngine::share_everything()
{
    book_.mark_everything();
}

SyncResult SyncEngine::sync(bool may_catch_up, const std::map<std::string, Progress>& heard)
{
    SyncResult result;
    not_applied_.clear();
    not_applied_more_ = 0;
    not_applied_said_.clear();
    const auto newest = newest_snapshot();
    // Whose this library here sends as: taken afresh under another id and cut
    // short, it is to be taken again (``refresh``), once there is one to take.
    // Apart from the others, nothing is merged: catching up would overwrite
    // what only this side has.
    if (const auto sender = book_.sender(); !sender) {
        db::Transaction tx(db_);
        book_.set_sender(machine_);
        tx.commit();
    } else if (*sender != machine_) {
        result.apart = newest.has_value();
        return result;
    }
    if (auto gone = gone_here(store_, book_.applied()); newest && !gone.empty() && newest->machine != machine_) {
        // Worked out again only when what it goes by changed: what was let go
        // of here, the newest, what its writer said, and its newest change
        // file.
        const auto writes = store_.sequences(Numbered::Changes, newest->machine);
        ApartKnown known{*newest, std::move(gone), heard, writes.empty() ? 0 : writes.back(), false};
        if (!apart_known_ || !apart_known_->same(known)) {
            const auto* label = newest_label(*newest);
            known.apart = label != nullptr && apart(store_, *newest, label->files, known.gone, heard);
            apart_known_ = std::move(known);
        }
        if (apart_known_->apart) {
            result.apart = true;
            return result;
        }
    }
    std::vector<std::string> let_go;
    // Behind the newest snapshot and not caught up: a snapshot written here
    // would hold less than the others have, so none is.
    bool behind_still = false;
    if (may_catch_up) {
        if (const auto snapshot = behind()) {
            // What is unsent goes first, to be merged like anyone's.
            send_changes(result);
            behind_still = true;
            if (catch_up_failed_ && catch_up_failed_->first == *snapshot) {
                // As its writer wrote it, it would fail the same way: worked
                // out again only once a newer one comes.
                not_applied(catch_up_failed_->second);
            } else {
                bool unusable = false;
                auto refused = not_applicable([&] {
                    try {
                        if (catch_up(*snapshot, result)) {
                            let_go = std::exchange(unowned_, {});
                            behind_still = false;
                        }
                    } catch (const UnusableSnapshot&) {
                        unusable = true;
                        throw;
                    }
                });
                if (refused) {
                    // Nothing of it was kept: what is here stands, and the
                    // files that can be applied to it are.
                    unowned_.clear();
                    if (unusable) {
                        refused->why = "The newest snapshot cannot be taken here, nor is it tried again until a newer "
                                       "one comes: "
                                       + refused->why;
                        catch_up_failed_.emplace(*snapshot, *refused);
                    } else {
                        refused->why = "The newest snapshot could not be caught up from, and is tried again at the "
                                       "next sync: "
                                       + refused->why;
                    }
                    not_applied(std::move(*refused));
                }
            }
        }
    } else if (const auto snapshot = behind()) {
        // Not caught up from now: what is here holds less than the others
        // have. Caught up from once it may be, unless it cannot be taken as
        // its writer wrote it.
        behind_still = true;
        result.behind = !catch_up_failed_ || catch_up_failed_->first != *snapshot;
    }
    apply_incoming(result);
    if (!let_go.empty()) {
        // Only now: a record the catching up took away may have come back.
        remove_unowned(db_, media_, pieces_, let_go);
    }
    send_changes(result);
    const auto here = media_here(db_);
    result.media = sync::media_use(db_, media_, here, size_limit_);
    result.media_missing = sync::missing_media(media_, here, result.media);
    // What came in and went out is done by now: a snapshot that cannot be
    // written is said, and the sync goes on.
    try {
        if (const auto now = newest_snapshot(); !behind_still && snapshot_due(now)) {
            snapshot_problem_.clear();
            result.snapshot_written = write_snapshot(now ? now->files : 0, snapshot_problem_);
            snapshot_failed_at_.reset();
        }
        if (!behind_still && !result.snapshot_written) {
            result.snapshot_written = snapshot_refused();
        }
    } catch (const std::exception& ex) {
        snapshot_problem_ = ex.what();
        snapshot_failed_at_ = files_in_store();
    }
    if (snapshot_after_ <= 0 || holds_only_ || !writes_snapshots_) {
        snapshot_problem_.clear();
    }
    result.snapshot_problem = snapshot_problem_;
    result.not_applied = std::move(not_applied_);
    result.not_applied_more = not_applied_more_;
    not_applied_.clear();
    return result;
}

}  // namespace seventhslide::sync
