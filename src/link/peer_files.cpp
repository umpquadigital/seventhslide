// Peer: shared log entries and admin keys asked for, as they come, and change
// files and snapshots' indexes checked at the gate off this thread, held for
// their media, and stored.

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include "seventhslide/link/library_store.hpp"
#include "seventhslide/link/off_thread.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/member_list.hpp"

#include <QPointer>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>

namespace seventhslide::link {
namespace {

/// The bytes free on the disk at ``path``: ``free_space`` when given, else
/// as the system says; -1 when it cannot be told.
std::int64_t free_on(const std::function<std::int64_t(const std::filesystem::path&)>& free_space,
                     const std::filesystem::path& path)
{
    if (free_space) {
        return free_space(path);
    }
    std::error_code ec;
    const auto space = std::filesystem::space(path, ec);
    return ec ? -1 : static_cast<std::int64_t>(space.available);
}

}  // namespace

void Peer::take_store_file(const SyncedLibrary& lib, const json& m)
{
    const bool snapshot = store_file_kind(text_of(m, "type")) == StoreFile::Snapshot;
    take_file(lib, text_of(m, "machine"), number_of(m, snapshot ? "files" : "sequence"), text_of(m, "text"),
              snapshot);
}

void Peer::refuse(const std::string& uid, const std::string& name)
{
    fetches_.say(uid, this, name, FetchTable::Said::Refused);
    if (fetches_.count(uid, this, FetchTable::Said::Refused) > k_most_refused) {
        malformed("more refused than any library holds");
    }
}

void Peer::not_taken(const std::string& uid, const std::string& name, const Taken& taken)
{
    switch (taken.put) {
    case Put::Stored:
    case Put::Had:
        return;
    case Put::NotYet:
        // Until the store here changes (``store_changed``).
        fetches_.say(uid, this, name, FetchTable::Said::NotYet);
        return;
    case Put::Damaged:
        emit refused(QString::fromStdString(taken.why));
        fetches_.say(uid, this, name, FetchTable::Said::Damaged);
        came_damaged(uid, name);
        return;
    case Put::Bad:
        // By name and sender, as the other ``refused`` do not say: what a test
        // of many computers judges by.
        qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "refused"
                                   << QString::fromStdString(name) << "of" << QString::fromStdString(uid) << "from"
                                   << QString::fromStdString(machine_) << ":" << QString::fromStdString(taken.why);
        emit refused(QString::fromStdString(taken.why));
        refuse(uid, name);
        return;
    case Put::Ours:
        // Not held against the computer that sent it, nor asked of any other
        // meanwhile: the trouble is here. Asked for again a while later
        // (``let_go_of_unanswered``).
        qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "could not keep"
                                   << QString::fromStdString(name) << "of" << QString::fromStdString(uid) << ":"
                                   << QString::fromStdString(taken.why);
        shared_.not_kept(uid, name, taken.why);
        return;
    }
}

void Peer::came_damaged(const std::string& uid, const std::string& name)
{
    using std::chrono::milliseconds;
    const LibraryState::Damaged once{shared_.now(), milliseconds(shared_.try_again_ms)};
    if (const auto [it, first] = state_[uid].damaged.try_emplace(name, once); !first) {
        const milliseconds longest = std::chrono::hours(1);
        const milliseconds wait = std::min(it->second.wait * 2, longest);
        it->second = {once.since, std::max(wait, milliseconds(shared_.unanswered_ms))};
    }
}

void Peer::ask_damaged_again()
{
    const auto now = shared_.now();
    std::vector<std::string> ask;
    for (auto& [uid, st] : state_) {
        bool any = false;
        std::erase_if(st.damaged, [&](auto& each) {
            auto& [name, came] = each;
            if (now - came.since < came.wait) {
                return false;
            }
            if (!fetches_.lift(uid, this, name, FetchTable::Said::Damaged)) {
                return true;  // asked for since, and not damaged then
            }
            came.since = now;
            any = true;
            if (is_member(name) && st.their_have && st.their_have->ends.empty()) {
                st.their_have->ends = std::exchange(st.their_have->ends_after_damage, {});
            }
            return false;
        });
        if (any) {
            ask.push_back(uid);
        }
    }
    for (const auto& uid : ask) {
        want_more(uid);
    }
}

void Peer::entry_not_taken(const std::string& uid, const std::string& name, const Taken& taken,
                           const sync::MemberList& by)
{
    if (taken.put != Put::NotYet) {
        not_taken(uid, name, taken);
        return;
    }
    const auto* lib = library(uid);
    if (lib == nullptr) {
        return;
    }
    const auto read = members(*lib);
    if (read.now() == nullptr) {
        // Not known whether it is still that one: nothing is recorded, and
        // it is asked for again once the list can be read.
        undecide(uid);
    } else if (by.now() != nullptr && list_said(*by.now()) == list_said(*read.now())) {
        fetches_.say(uid, this, name, FetchTable::Said::NotYet);
    }
}

void Peer::take_admin_key(const SyncedLibrary& lib, const json& m)
{
    const auto fingerprint = text_of(m, "fingerprint");
    const auto name = item("admin_key", fingerprint);
    auto text = std::make_shared<const std::string>(text_of(m, "text"));
    // Gated by the list as the worker reads it: by every entry put before
    // this one, through any connection. ``by``: that list.
    auto by = std::make_shared<sync::MemberList>();
    put_entry(
        lib, name,
        [uid = lib.uid, fingerprint, text, by](sync::SyncStore& store) {
            return put(
                [&] {
                    *by = sync::member_list(store, uid);
                    return gate_of(nullptr, *by);
                },
                [&](const sync::Gate& gate) { gate.admin_key(fingerprint, *text); },
                [&](const sync::Gate&) { store.write_admin_key(fingerprint, *text); });
        },
        [this, uid = lib.uid, name, by](const Taken& taken) { entry_not_taken(uid, name, taken, *by); });
}

bool Peer::begin_to_store(const SyncedLibrary& lib, const std::string& name)
{
    // Sent only in answer to a want (``serve``), and put once: anything else
    // is let by.
    if (!asked(lib.uid, name)) {
        return false;
    }
    // Still fetched, until put, whether or not this connection lasts that
    // long, or pauses: the link's once it is gone (``FetchTable::release_all``).
    state_[lib.uid].requested.erase(name);
    fetches_.storing(lib.uid, name, this, shared_.now());
    return true;
}

void Peer::put_entry(const SyncedLibrary& lib, const std::string& name, std::function<Taken(sync::SyncStore&)> work,
                     std::function<void(const Taken&)> not_kept)
{
    if (begin_to_store(lib, name)) {
        lib.files->put(std::move(work), &shared_.context, hear_of(lib.uid, name, false, std::move(not_kept)));
    }
}

std::function<void(const Taken&)> Peer::hear_of(const std::string& uid, const std::string& name, bool shared_log,
                                                std::function<void(const Taken&)> not_kept)
{
    return [this, here = QPointer(this), shared = &shared_, uid, name, shared_log,
            not_kept = std::move(not_kept)](const Taken& taken) {
        shared->fetches.stored(uid, name);
        if (taken.put == Put::Stored) {
            shared->kept(uid, name);
        }
        // This connection is gone, or shares the library no more.
        if (!here || closed_ || failing_ || !allowed_.contains(uid)) {
            const auto& told = shared_log ? shared->logged : shared->stored;
            if (taken.kept() && told) {
                told(uid);
            }
            // As ``Peer::not_taken`` has it.
            if (taken.put == Put::Ours) {
                shared->not_kept(uid, name, taken.why);
            } else if (!taken.kept() && shared->fetch_again) {
                shared->fetch_again(uid);  // another may have it
            }
            return;
        }
        contained([&] {
            if (taken.kept()) {
                // The log changes nothing the gate lets in by: no
                // ``store_changed``.
                if (shared_log) {
                    logged_.insert(uid);
                } else {
                    store_changed(uid);
                }
            } else {
                not_kept(taken);
            }
            got(uid, name, taken.kept() ? Got::Stored : Got::NotHere);
            // Once for every entry the same read let be told.
            tell_stored_soon();
            check_next();
        });
    };
}

void Peer::take_log(const SyncedLibrary& lib, const json& m)
{
    const auto machine = text_of(m, "machine");
    const auto n = number_of(m, "sequence");
    if (!sync::is_machine_id(machine) || n < 1) {
        malformed("a shared log entry that is not one");
    }
    auto text = std::make_shared<const std::string>(text_of(m, "text"));
    const auto name = item("log", machine, n);
    if (!begin_to_store(lib, name)) {
        return;
    }
    auto by = std::make_shared<sync::MemberList>();
    auto not_kept = [this, uid = lib.uid, name, by](const Taken& taken) { entry_not_taken(uid, name, taken, *by); };
    lib.files->put_log({machine, n, std::move(text), by, hear_of(lib.uid, name, true, std::move(not_kept))},
                       &shared_.context);
}

void Peer::take_file(const SyncedLibrary& lib, std::string machine, std::int64_t number,
                     std::string text, bool snapshot)
{
    if (halted()) {
        return;  // on its way when the pause came: let go of, and fetched again later
    }
    Arrived file{lib.uid, snapshot, std::move(machine), number, nullptr};
    const auto name = file.name();
    // Only a file asked for, and only once: one come again while it waits or
    // is checked is let by.
    if (!asked(lib.uid, name)) {
        return;
    }
    fetches_.move(lib.uid, name, this, FetchTable::Stage::Arrived, shared_.now());
    file.text = std::make_shared<const std::string>(std::move(text));
    arrived_.push_back(std::move(file));
    check_next();
}

void Peer::check_next()
{
    // The member entries that came before a file may let its writer in: it is
    // checked once they are written (``hear_of`` checks on), by the list
    // that holds them. The files of a library keep their order; another's
    // are checked meanwhile.
    const auto entries_coming = [this](const std::string& uid) {
        return fetches_.any(this, uid, item(k_member, ""), FetchTable::bit(FetchTable::Stage::Storing));
    };
    while (!checking_) {
        const auto next = std::ranges::find_if(arrived_, [&](const Arrived& a) { return !entries_coming(a.library); });
        if (next == arrived_.end()) {
            return;
        }
        auto file = std::move(*next);
        arrived_.erase(next);
        if (std::exchange(waiting_for_check_, false)) {
            read_soon();  // room for another to wait
        }
        const auto* lib = library(file.library);
        // Only a file asked for, and not let go of since (a pause).
        if (lib == nullptr || !fetches_.holds(file.library, file.name(), this, FetchTable::Stage::Arrived)) {
            continue;
        }
        // Of the list as it is now: the gate's copy goes with the file. Not
        // checked by a list that cannot be read: nothing is recorded of it,
        // and it is asked for again once the list can be read.
        const auto read = members(*lib);
        if (read.now() == nullptr) {
            undecide(file.library);
            got(file.library, file.name(), Got::NotHere);
            continue;
        }
        checking_ = {file.library, file.name()};
        // The list goes with the file as read, not copied here: the gate
        // copies it on the pool.
        run_off_thread(
            this, shared_.files,
            [file, read, store = lib->store, media = lib->media, free_space = shared_.free_space] {
                const auto& list = *read.now();
                FileCheck out;
                try {
                    out.by = list_said(list);
                    out.let_in = lets_in(list);
                    const sync::Gate gate(list);
                    if (file.snapshot) {
                        // Each part here is kept a while longer: this one
                        // is about to name it.
                        std::int64_t bytes = 0;
                        out.label = std::make_shared<const sync::SnapshotLabel>(
                            gate.snapshot_label({file.machine, file.number}, *file.text));
                        const auto& parts = out.label->parts;
                        for (const auto& part : parts) {
                            if (!store->keep_part(part.sha256)) {
                                out.parts_absent.emplace(part.sha256, part.size);
                                bytes += part.size;
                            }
                        }
                        // Room for them, and for as much again as one file
                        // more: what else comes meanwhile.
                        const auto free = bytes > 0 ? free_on(free_space, media) : -1;
                        if (free >= 0 && free < bytes + sync::k_largest_store_file) {
                            constexpr std::int64_t mb = 1000 * 1000;
                            out.taken = {Put::Ours,
                                         "A sync snapshot was not taken for now: there is not room for it on this "
                                         "computer's disk ("
                                             + std::to_string((bytes + mb - 1) / mb) + " MB, and "
                                             + std::to_string(free / mb) + " MB free)"};
                        }
                        return out;
                    }
                    for (const auto& digest : gate.changes({file.machine, file.number}, *file.text).label.media) {
                        std::error_code ec;
                        if (!std::filesystem::exists(media / digest.path, ec)) {
                            out.absent.push_back(digest);
                        }
                    }
                } catch (const sync::NotYet& ex) {
                    out.taken = {Put::NotYet, ex.what()};
                } catch (const sync::DamagedFile& ex) {
                    out.taken = {Put::Damaged, ex.what()};
                } catch (const sync::RefusedFile& ex) {
                    // A change file is kept all the same, as every computer has it
                    // so: the library's sync says whose it is.
                    if (file.snapshot) {
                        out.taken = {Put::Bad, ex.what()};
                    }
                } catch (const std::exception& ex) {
                    out.taken = {Put::Bad, ex.what()};
                }
                return out;
            },
            [this, file](FileCheck checked) { contained([&] { file_checked(file, std::move(checked)); }); });
    }
}

void Peer::file_checked(const Arrived& file, FileCheck checked)
{
    checking_.reset();
    // What came after it waited to be read meanwhile: as much on its way.
    heard_answer();
    emit files_coming(file.library);
    const auto name = file.name();
    const auto* lib = library(file.library);
    const auto it = state_.find(file.library);
    // Let go of meanwhile (a pause, the library gone, the connection closed):
    // fetched again, from here or elsewhere.
    if (!fetches_.holds(file.library, name, this, FetchTable::Stage::Arrived)) {
        check_next();
        return;
    }
    if (closed_ || halted() || lib == nullptr || it == state_.end()) {
        fetches_.release(file.library, name, this);
        // The other end paused: another connection may have it.
        if (halted() && !shared_.paused) {
            emit let_go(file.library);
        }
        check_next();
        return;
    }
    auto& st = it->second;
    // Nor kept or refused by a list that cannot be read now: nothing is
    // recorded, and it is asked for again once it can (``check_next``).
    const auto read = members(*lib);
    if (read.now() == nullptr) {
        undecide(file.library);
        got(file.library, name, Got::NotHere);
        check_next();
        return;
    }
    const auto& list = *read.now();
    // Refused for now by the list it was checked against: when the list says
    // more by now (an entry came, through any connection), it is asked for
    // again rather than waiting for the next.
    auto& taken = checked.taken;
    bool ask_again = taken.put == Put::NotYet && list_said(list) != checked.by;
    if (taken.kept() && !file.snapshot) {
        try {
            gate_of(*lib, read).admit_change_file(file.machine, file.number);
        } catch (const sync::NotYet& ex) {
            taken = {Put::NotYet, ex.what()};
            ask_again = false;  // asked of the list as it is now
        }
    }
    auto how = Got::NotHere;
    if (taken.kept() && file.snapshot) {
        // Kept once its parts are; it stays this connection's to fetch
        // meanwhile.
        fetches_.move(file.library, name, this, FetchTable::Stage::Held, shared_.now());
        st.waiting.push_back({file.machine, file.number, file.text, checked.label, std::move(checked.parts_absent)});
        how = Got::Held;
        settle_waiting(file.library);
    } else if (taken.kept()) {
        Pending pending{file.machine, file.number, file.text, {}, shared_.now()};
        // What does not fit the size limit is not waited for: the file is
        // kept without it, and fetched later only if it fits.
        auto room = lib->media_room ? lib->media_room() : std::int64_t{-1};
        for (const auto& digest : checked.absent) {
            std::error_code ec;
            if (std::filesystem::exists(lib->media / digest.path, ec)) {
                continue;  // come meanwhile
            }
            if (room >= 0) {
                if (digest.size > room) {
                    continue;
                }
                room -= digest.size;
            }
            pending.needs.insert(digest.path);
            st.media_expected[digest.path] = digest;
        }
        fetches_.move(file.library, name, this, FetchTable::Stage::Held, shared_.now());
        st.pending.push_back(std::move(pending));
        how = Got::Held;  // kept by settle_pending, now or once its media is here
    } else if (taken.put == Put::NotYet) {
        emit not_yet(QString::fromStdString(taken.why));
        if (!ask_again) {
            not_taken(file.library, name, taken);
        }
    } else if (taken.put == Put::Bad && file.snapshot && lets_in(list) != checked.let_in) {
        // Checked against a list that let others write than this one: a
        // snapshot is asked for again.
        emit refused(QString::fromStdString(taken.why));
    } else {
        not_taken(file.library, name, taken);
    }
    settle_pending(file.library);
    got(file.library, name, how);
    check_next();
}

void Peer::store_file(const SyncedLibrary& lib, const std::string& machine, std::int64_t number,
                      std::shared_ptr<const std::string> text, std::shared_ptr<const sync::SnapshotLabel> snapshot)
{
    const auto uid = lib.uid;
    const auto name = item(snapshot ? StoreFile::Snapshot : StoreFile::Change, machine, number);
    // Still fetched, until written, whether or not this connection lasts that
    // long: the link's once it is gone, and reported through what outlasts it.
    fetches_.move(uid, name, this, FetchTable::Stage::Storing, shared_.now());
    ++shared_.storing;
    // The parts an index names that are gone: said by the worker, read here
    // once it is done.
    auto gone = std::make_shared<std::map<std::string, std::int64_t>>();
    lib.files->put(
        [snapshot, machine, number, text, gone](sync::SyncStore& store) {
            // Checked at the gate already: there already (or a change file
            // let go of here meanwhile) is had; the disk is this computer's.
            return put_checked([&] {
                if (snapshot) {
                    // Each part once more, kept a while longer: housekeeping
                    // may have let one go since it was found here.
                    for (const auto& part : snapshot->parts) {
                        if (!store.keep_part(part.sha256)) {
                            gone->emplace(part.sha256, part.size);
                        }
                    }
                    if (gone->empty()) {
                        store.write_snapshot({machine, number}, *text);
                    }
                } else {
                    store.write(sync::Numbered::Changes, machine, number, *text);
                }
            });
        },
        &shared_.context,
        [this, here = QPointer(this), shared = &shared_, uid, name, machine, number, text, snapshot,
         gone](const Taken& taken) {
            const StoreOutcome out{taken, std::move(*gone)};
            --shared->storing;
            const bool written = out.gone.empty() && out.taken.kept();
            if (written && out.taken.put == Put::Stored) {
                shared->kept(uid, name);
            }
            const bool gone_here = !here || closed_ || failing_ || !allowed_.contains(uid);
            // A part gone: fetched again over this connection, and the index
            // waits for it as before, while the fetch is still its own. Anything
            // else ends the fetch, before anything here can fail.
            const bool again = !out.gone.empty() && !gone_here && !halted()
                               && shared->fetches.move(uid, name, this, FetchTable::Stage::Held, shared->now());
            if (!again) {
                shared->fetches.stored(uid, name);
            }
            // This connection is gone, or shares the library no more.
            if (gone_here) {
                if (written && shared->stored) {
                    shared->stored(uid);
                }
                // Not kept for this computer's own trouble: asked of no
                // connection a while, as ``Peer::not_taken`` has it.
                if (out.gone.empty() && out.taken.put == Put::Ours) {
                    shared->not_kept(uid, name, out.taken.why);
                }
                // One not written is for another to fetch.
                if (shared->part_free) {
                    shared->part_free(uid);
                }
                return;
            }
            contained([&] {
                heard_answer();
                auto& st = state_[uid];
                if (again) {
                    st.waiting.push_back({machine, number, text, snapshot, out.gone});
                    want_media(uid);
                    return;
                }
                if (written) {
                    store_changed(uid);
                    if (snapshot && out.taken.put == Put::Had) {
                        // There, though this computer cannot read it.
                        fetches_.say(uid, this, name, FetchTable::Said::Missing);
                    }
                } else {
                    not_taken(uid, name, out.taken);
                }
                // Not written, and not asked for again here while halted.
                if (!out.gone.empty() || (!written && halted())) {
                    emit let_go(uid);
                }
                tell_stored();
                // What waited for it (its writer, a file it vouches for) may
                // be asked for now.
                if (!closed_ && allowed_.contains(uid)) {
                    want_more(uid);
                }
            });
        });
}

void Peer::settle_pending(const std::string& uid)
{
    const auto* lib = library(uid);
    if (lib == nullptr || closed_) {
        return;
    }
    auto& st = state_[uid];
    const auto now = shared_.now();
    const auto longest = std::chrono::milliseconds(shared_.hold_for_media_ms);
    for (auto it = st.pending.begin(); it != st.pending.end();) {
        if (!it->needs.empty() && now - it->held_since < longest) {
            ++it;
            continue;
        }
        // What has not come is owed: fetched on, over any connection.
        owe(uid, *it);
        store_file(*lib, it->machine, it->number, it->text, nullptr);
        it = st.pending.erase(it);
    }
    hold_until_next();
}

void Peer::owe(const std::string& uid, const Pending& file)
{
    const auto& st = state_[uid];
    for (const auto& path : file.needs) {
        if (const auto digest = st.media_expected.find(path); digest != st.media_expected.end()) {
            shared_.owed_media[uid][path] = digest->second;
        }
    }
}

void Peer::settle_held()
{
    std::vector<std::string> held;
    for (const auto& [uid, st] : state_) {
        if (!st.pending.empty()) {
            held.push_back(uid);
        }
    }
    for (const auto& uid : held) {
        settle_pending(uid);
    }
}

void Peer::hold_until_next()
{
    std::optional<std::chrono::steady_clock::time_point> first;
    for (const auto& [uid, st] : state_) {
        for (const auto& p : st.pending) {
            if (!first || p.held_since < *first) {
                first = p.held_since;
            }
        }
    }
    if (!first) {
        held_long_enough_.stop();
        return;
    }
    const auto due = *first + std::chrono::milliseconds(shared_.hold_for_media_ms);
    const auto wait = std::chrono::ceil<std::chrono::milliseconds>(due - shared_.now());
    held_long_enough_.start(static_cast<int>(std::max<std::int64_t>(0, wait.count())));
}

void Peer::store_held()
{
    for (auto& [uid, st] : state_) {
        const auto* lib = library(uid);
        if (lib == nullptr || st.pending.empty()) {
            continue;
        }
        for (const auto& file : st.pending) {
            owe(uid, file);
        }
        // Still fetched, until written: no other connection is to ask for it
        // meanwhile. The link's, as it outlasts this connection.
        std::vector<std::string> names;
        for (const auto& file : st.pending) {
            auto name = item(StoreFile::Change, file.machine, file.number);
            if (fetches_.move(uid, name, this, FetchTable::Stage::Storing, shared_.now(), fetches_.link())) {
                names.push_back(std::move(name));
            }
        }
        // Written as ``store_file`` writes, but reported through what lasts
        // longer than this connection: it is gone before the write is done.
        ++shared_.storing;
        lib->files->put(
            [held = std::exchange(st.pending, {})](sync::SyncStore& store) {
                bool any = false;
                for (const auto& file : held) {
                    try {
                        store.write(sync::Numbered::Changes, file.machine, file.number, *file.text);
                        any = true;
                    } catch (const std::exception&) {
                        // There already (come through another connection), or
                        // the disk: fetched again as if never come.
                    }
                }
                return any ? Taken{} : Taken{Put::Ours, "None of the change files held could be written"};
            },
            &shared_.context,
            [shared = &shared_, library = uid, names = std::move(names)](const Taken& taken) {
                --shared->storing;
                for (const auto& name : names) {
                    shared->fetches.stored(library, name);
                }
                if (taken.kept() && shared->stored) {
                    shared->stored(library);
                }
                // One that could not be written is for another to fetch.
                if (shared->part_free) {
                    shared->part_free(library);
                }
            });
    }
}

}  // namespace seventhslide::link
