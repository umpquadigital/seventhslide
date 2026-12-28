// SyncEngine: applying what the others sent.
//
// One slice of SyncEngine (declared in sync_engine.hpp): reading a change
// file, applying each computer's files in order once every file each was
// made on top of is applied (apply_incoming, apply_file), and trying held
// changes again (retry_held). A file that cannot be applied holds up its
// writer's files alone, and a held change that cannot stays held. How one
// change merges is sync_engine_merge.cpp's.
// Seam: db and the store (SyncStore).

#include "seventhslide/sync/sync_engine.hpp"

#include "sync_engine_internal.hpp"

#include "seventhslide/db/schema.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/library_media.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::sync {

bool as_this_schema(db::Database& db, Change& change)
{
    if (!db::syncs_as_records(change.table)) {
        return false;
    }
    const auto known = db::record_fields(db, change.table);
    const auto drop = [](auto& fields, const std::set<std::string>& kept) {
        std::erase_if(fields, [&](const auto& field) { return !kept.contains(field.first); });
    };
    // A delete's base too: it holds every field the record had there, and is
    // held to every field it has here (``saw_every_field``).
    drop(change.base, known);
    drop(change.before, known);
    if (change.document.is_object()) {
        for (auto field = change.document.begin(); field != change.document.end();) {
            field = known.contains(field.key()) ? std::next(field) : change.document.erase(field);
        }
    }
    // Likewise what pointed at a record deleted, as the deleting computer saw it.
    for (auto& referrer : change.referrers) {
        if (db::syncs_as_records(referrer.table)) {
            drop(referrer.versions, db::record_fields(db, referrer.table));
        }
    }
    return true;
}

std::optional<ChangeFile> SyncEngine::read_change_file(const std::string& machine, std::int64_t n)
{
    ChangeFile file;
    try {
        file = change_file_from_json(unseal(store_.read(Numbered::Changes, machine, n), "A sync change file").body);
    } catch (const NewerFormat&) {
        throw;
    } catch (const std::exception&) {
        store_.set_aside(Numbered::Changes, machine, n);
        return std::nullopt;
    }
    if (file.library != db::library_uid(db_)) {
        throw std::runtime_error("A change file in this library's sync folder belongs to another library");
    }
    if (file.machine != machine || file.sequence != n) {
        throw std::runtime_error("A sync change file is not where it belongs (computer " + machine + ", file "
                                 + std::to_string(n) + ")");
    }
    return file;
}

bool SyncEngine::Origin::saw(const std::string& machine, std::int64_t number) const
{
    if (machine == version.machine) {
        return number < sequence;
    }
    const auto it = seen.find(machine);
    return it != seen.end() && it->second >= number;
}

void SyncEngine::apply_incoming(SyncResult& result)
{
    // What is marked is read afresh in each sync, and kept only through it.
    marked_.forget();
    returned_.clear();  // a sync that threw may have left some
    {
        // What arrived since may let a held change through.
        unowned_.clear();
        db::Transaction tx(db_);
        find_deleted_here();
        (void)retry_held();
        restore_naming();
        tx.commit();
        remove_unowned(db_, media_, pieces_, std::exchange(unowned_, {}));
    }
    auto applied = book_.applied();
    // This computer's own files are here, but for those to replay after
    // joining again (after the last applied, up to the last sent). A file
    // sent and never recorded (after the last sent) is here too: what it
    // holds is still unsent here.
    const auto last_sent = book_.last_sent();
    std::map<std::string, std::vector<std::int64_t>> files;
    last_in_store_.clear();
    for (const auto& m : store_.machines(Numbered::Changes)) {
        auto sequences = store_.sequences(Numbered::Changes, m);
        if (m != machine_ && counts_) {
            // One that counts nowhere is neither applied nor counted.
            std::erase_if(sequences, [&](std::int64_t n) { return !counts_(m, n); });
        }
        if (!sequences.empty()) {
            last_in_store_[m] = sequences.back();
        }
        if (m == machine_) {
            std::erase_if(sequences, [&](std::int64_t n) { return n > last_sent; });
        }
        files.emplace(m, std::move(sequences));
    }

    // The computers whose next file this sync could not apply: the files
    // after it wait, and it is tried again at the next sync.
    std::set<std::string> stopped;
    const auto stop = [&](const std::string& m, std::int64_t n, NotApplied why) {
        stopped.insert(m);
        why.machine = m;
        why.file = n;
        not_applied(std::move(why));
    };
    // What the next file of each computer that waits was made on top of.
    std::map<std::string, std::map<std::string, std::int64_t>> waits_on;
    for (bool progress = true; progress;) {
        progress = false;
        for (auto& [m, sequences] : files) {
            for (;;) {
                const auto next = applied[m] + 1;
                if (stopped.contains(m) || std::ranges::find(sequences, next) == sequences.end()) {
                    break;
                }
                std::optional<ChangeFile> read;
                const auto unread = not_applicable([&] { read = read_change_file(m, next); });
                if (unread) {
                    // One from a newer SeventhSlide is kept, to be applied
                    // once this computer is updated.
                    stop(m, next, *unread);
                    break;
                }
                if (!read) {
                    std::erase(sequences, next);  // damaged, set aside: fetched again
                    break;
                }
                ChangeFile& file = *read;
                const bool ready = std::ranges::all_of(file.seen, [&](const auto& seen) {
                    return applied[seen.first] >= seen.second
                           || (seen.first == machine_ && applied[machine_] >= last_sent);
                });
                if (!ready) {
                    waits_on[m] = file.seen;
                    break;
                }
                waits_on.erase(m);
                if (file.counter > book_.counter() + k_counter_leap) {
                    constexpr std::string_view why = "its version counter is far past any this library has";
                    stop(m, next, {{}, 0, std::string(why), std::string(why)});
                    break;
                }
                // Applied whole or not at all: one that throws takes back what
                // it wrote, and holds up only its writer's files.
                unowned_.clear();
                const auto refused = not_applicable([&] {
                    if (file.schema < db::k_schema_version) {
                        std::vector<Change> known;
                        for (auto& change : file.changes) {
                            if (as_this_schema(db_, change)) {
                                known.push_back(std::move(change));
                            }
                        }
                        file.changes = std::move(known);
                    }
                    db::Transaction tx(db_);
                    for (auto digest : file.media) {
                        digest.version = file.version();  // the file's, whatever it says
                        book_.set_media_digest(digest);
                    }
                    apply_file(file);
                    book_.set_applied(m, next, file.stamp);
                    book_.set_counter(std::max(book_.counter(), file.counter));
                    tx.commit();
                });
                if (refused) {
                    // Rolled back: no file it let go of goes, and what it
                    // added or marked is read afresh.
                    unowned_.clear();
                    arrived_.clear();
                    returned_.clear();
                    marked_.forget();
                    stop(m, next, *refused);
                    break;
                }
                for (const auto& change : file.changes) {
                    result.changed.add(change.table, change.key);
                }
                remove_unowned(db_, media_, pieces_, std::exchange(unowned_, {}));
                applied[m] = next;
                ++result.files_applied;
                progress = true;
            }
        }
    }
    // A computer's files held up here count toward a snapshot only as far
    // as they are applied: no snapshot would hold the rest.
    for (const auto& m : stopped) {
        last_in_store_[m] = applied[m];
    }
    for (const auto& [m, sequences] : files) {
        result.files_waiting += static_cast<int>(
            std::ranges::count_if(sequences, [&](std::int64_t n) { return n > applied[m]; }));
    }
    // Waiting on a computer whose next file is not here.
    for (const auto& [m, seen] : waits_on) {
        for (const auto& [other, n] : seen) {
            if (other == machine_ || applied[other] >= n) {
                continue;
            }
            const auto theirs = files.find(other);
            if (theirs == files.end()
                || std::ranges::find(theirs->second, applied[other] + 1) == theirs->second.end()) {
                result.waiting_on.insert(other);
            }
        }
    }
    for (const auto& held : book_.held()) {
        result.held.push_back(record_name(held.table, held.key));
    }
    // Held changes let through (one held in an earlier sync, too), and the
    // copies conflicts kept.
    result.changed.add(std::exchange(changed_, {}));
    marked_.forget();
}

void SyncEngine::not_applied(NotApplied what)
{
    // In words that may be shown as they are: a field's name, say, is the
    // writer's to choose.
    constexpr std::size_t k_longest_why = 300;
    constexpr std::size_t k_longest_detail = 1000;
    what.why = util::printable(what.why, k_longest_why);
    what.detail = util::printable(what.detail, k_longest_detail);
    if (!not_applied_said_.emplace(what.machine, what.file, what.why).second) {
        return;
    }
    if (not_applied_.size() < k_most_not_applied) {
        not_applied_.push_back(std::move(what));
    } else {
        ++not_applied_more_;
    }
}

void SyncEngine::apply_file(const ChangeFile& file)
{
    arrived_.clear();
    find_deleted_here();
    Origin origin{file.version(), file.sequence, file.seen, {}, file.computer};
    const auto kept = deletes_kept(file);
    for (const auto& [table, key] : kept) {
        if (db::syncs_by_uid(table)) {
            origin.kept.insert(key);
        }
    }
    const auto apply = [&](const Change& change) {
        if (!apply_change(change, origin)) {
            json waiting = change_to_json(change);
            waiting["counter"] = file.counter;
            waiting["computer"] = file.computer;
            book_.hold({change.table, change.key, file.machine, file.sequence, std::move(waiting)});
        }
    };
    // What is deleted goes last, what belongs to it or points at it first:
    // what the file moved out of it, or pointed elsewhere, is not deleted or
    // cut off with it here, nor what goes with it taken for changed here.
    std::vector<const Change*> deletes;
    for (const auto& change : file.changes) {
        if (change.deleted) {
            deletes.push_back(&change);
        } else {
            apply(change);
        }
    }
    // One of this file's pointing at one later in it (a new folder's new
    // parent) gets through now, before what it left is deleted; what others
    // sent only after: it may name one this file deletes, not knowing, and
    // waits for that to come back.
    auto arrived = std::exchange(arrived_, {});
    if (!arrived.empty()) {
        arrived = retry_held(std::move(arrived), &origin);
    }
    std::ranges::stable_sort(deletes, std::greater{}, [](const Change* c) { return table_rank(c->table); });
    for (const auto* change : deletes) {
        if (kept.contains({change->table, change->key})) {
            keep(*change, origin);
        } else {
            apply(*change);
        }
    }
    if (!arrived.empty()) {
        (void)retry_held(std::move(arrived));
    }
    restore_naming();
}

std::set<std::string> SyncEngine::retry_held(std::optional<std::set<std::string>> arrived, const Origin* file)
{
    for (bool progress = true; progress;) {
        progress = false;
        auto held = book_.held();
        if (file != nullptr) {
            std::erase_if(held, [&](const db::HeldChange& h) {
                return h.machine != file->version.machine || h.sequence != file->sequence;
            });
        }
        if (arrived) {
            std::erase_if(held, [&](const db::HeldChange& h) {
                const auto names = db::names_in(h.table, h.key, h.change.value("document", json()));
                return std::ranges::none_of(names, [&](const std::string& name) { return arrived->contains(name); });
            });
        }
        // Oldest first, as they were made.
        std::ranges::sort(held, [](const db::HeldChange& a, const db::HeldChange& b) {
            return db::SyncVersion{a.change.value("counter", std::int64_t{0}), a.machine}
                   < db::SyncVersion{b.change.value("counter", std::int64_t{0}), b.machine};
        });
        for (const auto& h : held) {
            const Origin origin{{h.change.value("counter", std::int64_t{0}), h.machine},
                                h.sequence,
                                {},
                                {},
                                h.change.value("computer", std::string())};
            // Each on its own: one that throws stays held, what it wrote
            // taken back, and the rest are tried. One that needs a record not
            // here keeps what bringing back the records it uses wrote.
            const auto unowned = unowned_.size();
            const auto deleted_here = deleted_here_;
            auto refused = not_applicable([&] {
                db::Transaction attempt(db_);
                const bool applied = apply_change(change_from_json(h.change), origin);
                if (applied) {
                    book_.release(h);
                }
                attempt.commit();
                if (applied) {
                    changed_.add(h.table, h.key);
                    progress = true;
                }
            });
            if (refused) {
                unowned_.resize(unowned);
                deleted_here_ = deleted_here;
                marked_.forget();
                refused->why = "A change to " + record_name(h.table, h.key)
                               + " that waits could not be applied, and is tried again at each sync: "
                               + refused->why;
                not_applied(std::move(*refused));
            }
        }
        if (arrived) {
            arrived->merge(arrived_);
        }
        arrived_.clear();
    }
    return arrived.value_or(std::set<std::string>{});
}

}  // namespace seventhslide::sync
