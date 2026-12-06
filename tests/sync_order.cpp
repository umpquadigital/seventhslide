// The arrival-order test's replay and judge (sync_order.hpp).

#include "sync_order.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/sync/change_file.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/snapshot.hpp>

#include "test_qt_app.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <iomanip>
#include <iterator>
#include <ranges>
#include <set>
#include <sstream>
#include <tuple>

namespace seventhslide::test::order {

namespace {

/// A change file of the archive, as one that may have seen another.
struct Written {
    FileName file;
    const std::map<std::string, std::int64_t>* seen = nullptr;
};

/// Whether ``a`` was made on top of ``b``: a later file of the same
/// computer, or one that had seen it.
bool saw(const Written& a, const Written& b)
{
    if (a.file.machine == b.file.machine) {
        return a.file.sequence > b.file.sequence;
    }
    const auto it = a.seen->find(b.file.machine);
    return it != a.seen->end() && it->second >= b.file.sequence;
}

std::map<std::string, std::int64_t> without_zeros(std::map<std::string, std::int64_t> applied)
{
    std::erase_if(applied, [](const auto& e) { return e.second == 0; });
    return applied;
}

}  // namespace

// ---- The SET ----

void Archive::harvest(sync::SyncStore& store)
{
    for (const auto& machine : store.machines(sync::Numbered::Changes)) {
        for (const auto n : store.sequences(sync::Numbered::Changes, machine)) {
            if (files.contains({machine, n})) {
                continue;
            }
            ArchivedFile kept;
            kept.bytes = store.read(sync::Numbered::Changes, machine, n);
            const auto file = sync::change_file_from_json(sync::unseal(kept.bytes, "A change file").body);
            kept.seen = file.seen;
            kept.media = file.media;
            for (const auto& c : file.changes) {
                ArchivedFile::Touch touch{c.table, c.key, c.deleted, {}, c.document};
                for (const auto& [field, version] : c.base) {
                    touch.fields.push_back(field);
                }
                kept.changes.push_back(std::move(touch));
            }
            files.emplace(FileName{machine, n}, std::move(kept));
        }
    }
    for (const auto& name : store.snapshots()) {
        if (snapshot(name) != nullptr) {
            continue;
        }
        ArchivedSnapshot kept{name, store.read_snapshot(name), {}, {}, false, false};
        const auto index = sync::snapshot_index_from_json(sync::unseal(kept.index, "A snapshot").body);
        for (const auto& part : index.parts) {
            kept.parts[part.sha256] = store.read_part(part.sha256);
        }
        kept.files = index.files;
        snapshots.push_back(std::move(kept));
        std::ranges::sort(snapshots, sync::older, &ArchivedSnapshot::name);
    }
}

const ArchivedSnapshot* Archive::snapshot(const sync::SnapshotName& name) const
{
    const auto it = std::ranges::find(snapshots, name, &ArchivedSnapshot::name);
    return it != snapshots.end() ? &*it : nullptr;
}

std::map<std::string, std::int64_t> Archive::last() const
{
    std::map<std::string, std::int64_t> out;
    for (const auto& [name, file] : files) {
        out[name.machine] = std::max(out[name.machine], name.sequence);
    }
    return out;
}

void Archive::mark_mid_history()
{
    for (auto& s : snapshots) {
        s.mid_history = true;
    }
}

bool Archive::mark_final()
{
    if (snapshots.empty() || snapshots.back().files != last()) {
        return false;
    }
    snapshots.back().final = true;
    return true;
}

std::vector<const ArchivedSnapshot*> Archive::mid_history() const
{
    std::vector<const ArchivedSnapshot*> out;
    for (const auto& s : snapshots) {
        if (s.mid_history) {
            out.push_back(&s);
        }
    }
    return out;
}

const ArchivedSnapshot* Archive::final_snapshot() const
{
    return !snapshots.empty() && snapshots.back().final ? &snapshots.back() : nullptr;
}

bool holds(const ArchivedSnapshot& snapshot, const FileName& file)
{
    const auto it = snapshot.files.find(file.machine);
    return it != snapshot.files.end() && file.sequence <= it->second;
}

int bible_pairs(const Archive& archive)
{
    std::map<std::string, std::vector<Written>> deleted;
    std::map<std::string, std::vector<Written>> kept;  // renamed or used
    for (const auto& [name, file] : archive.files) {
        for (const auto& c : file.changes) {
            if (c.table == "bibles" && c.deleted) {
                deleted[c.key].push_back({name, &file.seen});
            } else if (c.table == "bibles" && std::ranges::find(c.fields, "name") != c.fields.end()) {
                kept[c.key].push_back({name, &file.seen});
            } else if (c.table == "service_items" && !c.deleted && std::ranges::find(c.fields, "data") != c.fields.end()
                       && c.document.contains("data") && c.document["data"].is_string()) {
                const auto data = nlohmann::json::parse(c.document["data"].get<std::string>(), nullptr, false);
                if (data.is_object() && data.contains("bible_id") && data["bible_id"].is_string()) {
                    kept[data["bible_id"].get<std::string>()].push_back({name, &file.seen});
                }
            }
        }
    }
    int pairs = 0;
    for (const auto& [uid, deletes] : deleted) {
        for (const auto& d : deletes) {
            for (const auto& k : kept[uid]) {
                if (d.file.machine != k.file.machine && !saw(d, k) && !saw(k, d)) {
                    ++pairs;
                }
            }
        }
    }
    return pairs;
}

int split_fields(const Archive& archive)
{
    std::map<std::tuple<std::string, std::string, std::string>, std::vector<Written>> writes;
    for (const auto& [name, file] : archive.files) {
        for (const auto& c : file.changes) {
            if (c.deleted) {
                continue;
            }
            for (const auto& field : c.fields) {
                writes[{c.table, c.key, field}].push_back({name, &file.seen});
            }
        }
    }
    int split = 0;
    for (const auto& [field, all] : writes) {
        const auto latest = std::ranges::count_if(all, [&](const Written& w) {
            return std::ranges::none_of(all, [&](const Written& other) { return saw(other, w); });
        });
        split += latest > 1 ? 1 : 0;
    }
    return split;
}

// ---- Scripts ----

namespace {

struct HolderName {
    HolderKind kind;
    std::string_view label;
};

/// The first holders, by number: one of each kind but the random one.
constexpr std::array<HolderName, 5> k_holders = {{{HolderKind::AtOnce, "at-once"},
                                                  {HolderKind::OneByOne, "one-by-one"},
                                                  {HolderKind::MidSnapshot, "mid-snapshot"},
                                                  {HolderKind::JoinsFinal, "joins-final"},
                                                  {HolderKind::CatchUp, "catch-up"}}};

}  // namespace

HolderKind holder_kind(int h)
{
    return h < static_cast<int>(k_holders.size()) ? k_holders[static_cast<std::size_t>(h)].kind : HolderKind::Random;
}

std::string holder_label(int h)
{
    return h < static_cast<int>(k_holders.size()) ? std::string(k_holders[static_cast<std::size_t>(h)].label)
                                                  : "random-" + std::to_string(h);
}

int below(std::mt19937& rng, int n)
{
    return static_cast<int>(rng() % static_cast<unsigned>(n));
}

bool stores(const std::vector<sync::SnapshotName>& there, const sync::SnapshotName& name)
{
    return std::ranges::all_of(there, [&](const sync::SnapshotName& n) { return sync::older(n, name); });
}

Script make_script(const Archive& archive, HolderKind kind, std::mt19937& rng)
{
    std::vector<FileName> all;
    for (const auto& [name, file] : archive.files) {
        all.push_back(name);
    }
    const auto mids = archive.mid_history();
    Script script;
    auto& out = script.arrivals;
    // ``list`` in its order, a sync after each arrival one time in
    // ``one_in``, which may catch up when ``coin``, on a coin's toss.
    const auto add_cut = [&](const std::vector<Arrival>& list, int one_in, bool coin) {
        for (const auto& a : list) {
            out.push_back(a);
            if (below(rng, one_in) == 0) {
                out.emplace_back(Sync{coin && below(rng, 2) == 0});
            }
        }
    };
    const auto as_arrivals = [](const std::vector<FileName>& files) {
        return std::vector<Arrival>(files.begin(), files.end());
    };
    // Every file, in a random order, cut one time in three.
    const auto files_only = [&] {
        auto list = all;
        shuffle(list, rng);
        add_cut(as_arrivals(list), 3, true);
    };
    // The files above ``snapshot``, and each at or below it one time in two.
    const auto after = [&](const ArchivedSnapshot& snapshot) {
        std::vector<Arrival> list;
        for (const auto& f : all) {
            if (!holds(snapshot, f) || below(rng, 2) == 0) {
                list.emplace_back(f);
            }
        }
        return list;
    };
    switch (kind) {
    case HolderKind::AtOnce:
        out = as_arrivals(all);
        out.emplace_back(Sync{false});
        break;
    case HolderKind::OneByOne: {
        auto list = all;
        shuffle(list, rng);
        for (const auto& f : list) {
            out.emplace_back(f);
            out.emplace_back(Sync{false});
        }
        break;
    }
    case HolderKind::MidSnapshot:
        if (mids.empty()) {
            files_only();
        } else {
            script.join = mids.back()->name;
            auto list = after(*mids.back());
            shuffle(list, rng);
            add_cut(list, 3, true);
        }
        break;
    case HolderKind::JoinsFinal:
        if (const auto* final = archive.final_snapshot()) {
            script.join = final->name;
        } else {
            files_only();
        }
        break;
    case HolderKind::CatchUp: {
        const auto* s =
            mids.empty() ? nullptr : mids[static_cast<std::size_t>(below(rng, static_cast<int>(mids.size())))];
        std::vector<std::pair<std::string, std::int64_t>> machines;
        if (s != nullptr) {
            std::ranges::copy_if(s->files, std::back_inserter(machines), [](const auto& e) { return e.second >= 1; });
        }
        if (machines.empty()) {
            files_only();
            break;
        }
        const auto& [machine, most] = machines[static_cast<std::size_t>(below(rng, static_cast<int>(machines.size())))];
        const std::int64_t from = 1 + below(rng, static_cast<int>(most));
        std::vector<FileName> before;
        std::vector<FileName> rest;
        for (const auto& f : all) {
            (f.machine == machine && f.sequence >= from ? rest : before).push_back(f);
        }
        shuffle(before, rng);
        add_cut(as_arrivals(before), 3, false);
        out.emplace_back(Sync{false});
        out.emplace_back(s->name);
        out.emplace_back(Sync{true});
        shuffle(rest, rng);
        add_cut(as_arrivals(rest), 3, true);
        script.catch_up = CatchUpPlan{s->name, machine, from};
        break;
    }
    case HolderKind::Random: {
        static constexpr std::array one_in = {1, 3, 10};
        const int cut = one_in[static_cast<std::size_t>(below(rng, 3))];
        const ArchivedSnapshot* join = nullptr;
        if (below(rng, 3) != 0 && !mids.empty()) {
            join = mids[static_cast<std::size_t>(below(rng, static_cast<int>(mids.size())))];
        }
        std::vector<Arrival> list;
        if (join != nullptr) {
            script.join = join->name;
            list = after(*join);
        } else {
            list = as_arrivals(all);
        }
        for (int extra = below(rng, 3); extra > 0 && !archive.snapshots.empty(); --extra) {
            const auto at = below(rng, static_cast<int>(archive.snapshots.size()));
            list.emplace_back(archive.snapshots[static_cast<std::size_t>(at)].name);
        }
        shuffle(list, rng);
        add_cut(list, cut, true);
        break;
    }
    }
    if (out.empty() || !std::holds_alternative<Sync>(out.back())) {
        out.emplace_back(Sync{true});
    }
    return script;
}

std::string describe(const Script& script)
{
    const auto snapshot = [](const sync::SnapshotName& n) {
        return "[" + n.machine + "/" + std::to_string(n.files) + "]";
    };
    std::string out = script.join ? "join " + snapshot(*script.join) + ":" : "no snapshot:";
    for (const auto& a : script.arrivals) {
        if (const auto* f = std::get_if<FileName>(&a)) {
            out += " " + f->machine + "#" + std::to_string(f->sequence);
        } else if (const auto* n = std::get_if<sync::SnapshotName>(&a)) {
            out += " " + snapshot(*n);
        } else {
            out += std::get<Sync>(a).may_catch_up ? " |+" : " |";
        }
    }
    return out;
}

// ---- What a library holds, compared ----

std::string_view aspect_name(Aspect a)
{
    static constexpr std::array<std::string_view, 9> names = {"Applied", "Alive",   "Document", "Versions", "Held",
                                                               "Media",   "Counter", "Rows",     "Marked"};
    static_assert(names.size() == static_cast<std::size_t>(Aspect::Marked) + 1);
    return names[static_cast<std::size_t>(a)];
}

std::string LibraryState::value(const Place& place) const
{
    const auto it = values.find(place);
    return it != values.end() ? it->second : std::string();
}

std::map<std::string, std::int64_t> LibraryState::applied() const
{
    std::map<std::string, std::int64_t> out;
    for (auto it = values.lower_bound({Aspect::Applied, "", ""});
         it != values.end() && it->first.aspect == Aspect::Applied; ++it) {
        out[it->first.key] = std::stoll(it->second);
    }
    return out;
}

void LibraryState::forget(Aspect aspect)
{
    std::erase_if(values, [&](const auto& e) { return e.first.aspect == aspect; });
}

LibraryState state_of(db::Database& db)
{
    LibraryState s;
    auto& v = s.values;
    db::SyncBookkeeping book(db);
    for (const auto& [machine, n] : without_zeros(book.applied())) {
        v[{Aspect::Applied, "-", machine}] = std::to_string(n);
    }
    book.for_each_shared([&](db::SharedRecord r) {
        if (!r.copy.document && r.copy.versions.empty()) {
            return;  // a blank copy: an id kept, no record yet
        }
        v[{Aspect::Alive, r.table, r.key}] = r.copy.document ? "live" : "deleted";
        if (r.copy.document) {
            v[{Aspect::Document, r.table, r.key}] = r.copy.document->dump();
        }
        v[{Aspect::Versions, r.table, r.key}] = db::versions_to_json(r.copy.versions).dump();
    });
    std::map<std::pair<std::string, std::string>, std::set<std::string>> held;
    for (const auto& h : book.held()) {
        held[{h.table, h.key}].insert(h.machine + "#" + std::to_string(h.sequence) + " " + h.change.dump());
    }
    for (const auto& [record, changes] : held) {
        auto& text = v[{Aspect::Held, record.first, record.second}];
        for (const auto& c : changes) {
            text += c + "\n";
        }
    }
    for (const auto& m : book.media_digests()) {
        v[{Aspect::Media, "-", m.path}] = std::to_string(m.size) + " " + m.root + " "
                                          + (m.version ? db::version_to_json(*m.version).dump() : std::string("-"));
    }
    v[{Aspect::Counter, "-", "-"}] = std::to_string(book.counter());
    for (const auto table : db::record_tables_in_order()) {
        for (const auto& key : db::record_keys(db, table)) {
            const auto r = db::read_record(db, table, key);
            v[{Aspect::Rows, std::string(table), key}] = r ? r->dump() : std::string("none");
        }
    }
    for (const auto& m : db::marked_records(db)) {
        v[{Aspect::Marked, m.table, m.key}] = "marked";
    }
    return s;
}

std::vector<Difference> compare(const LibraryState& a, const LibraryState& b)
{
    std::set<Place> places;
    for (const auto* side : {&a, &b}) {
        for (const auto& [place, text] : side->values) {
            places.insert(place);
        }
    }
    const Place counter{Aspect::Counter, "-", "-"};
    const bool counters = a.values.contains(counter) && b.values.contains(counter);
    std::vector<Difference> out;
    std::set<std::pair<std::string, std::string>> named;
    for (const auto& p : places) {  // by aspect first: the first aspect names a key
        if (a.value(p) == b.value(p) || (p.aspect == Aspect::Counter && !counters)) {
            continue;
        }
        if (p.aspect == Aspect::Marked || named.emplace(p.table, p.key).second) {
            out.push_back({p.aspect, p.table, p.key});
        }
    }
    return out;
}

// ---- Holders ----

namespace {

db::Database new_library()
{
    ensure_qt_application();
    auto db = db::Database::open_memory();
    db::ensure_schema(db);
    return db;
}

}  // namespace

Holder::Holder(const std::string& machine)
    : db(new_library()), engine(db, store, root.path / "media", {machine, machine, crypto::SigningKey::generate()})
{
    engine.set_holds_only(true);
    engine.set_writes_snapshots(false);
}

HolderRun run_script(Holder& holder, const Archive& archive, const Script& script, std::string_view library)
{
    HolderRun run;
    const auto wrong = [&](const std::string& what) {
        if (run.harness.empty()) {
            run.harness = what;
        }
    };
    const auto applied = [&] { return without_zeros(db::SyncBookkeeping(holder.db).applied()); };
    std::set<FileName> delivered;
    const auto deliver = [&](const FileName& f) {
        if (delivered.insert(f).second) {
            holder.store.write(sync::Numbered::Changes, f.machine, f.sequence, archive.files.at(f).bytes);
        }
    };
    const auto put = [&](const sync::SnapshotName& name) {
        const auto* kept = archive.snapshot(name);
        if (kept == nullptr) {
            wrong("a snapshot the archive has not: " + name.machine + "/" + std::to_string(name.files));
        } else if (stores(holder.store.snapshots(), name)) {
            for (const auto& [sha256, bytes] : kept->parts) {
                holder.store.write_part(sha256, bytes);
            }
            holder.store.write_snapshot(name, kept->index);
        }
    };
    const auto sync_now = [&](bool may_catch_up) {
        const bool partly = !applied().empty();
        run.last = holder.engine.sync(may_catch_up);
        if (run.last.caught_up) {
            run.caught_up = true;
            run.partial_catch_ups += partly ? 1 : 0;
        }
        run.applied_by_sync.push_back(applied());
        std::set<FileName> there;
        for (const auto& machine : holder.store.machines(sync::Numbered::Changes)) {
            for (const auto n : holder.store.sequences(sync::Numbered::Changes, machine)) {
                there.insert({machine, n});
            }
        }
        if (there != delivered) {
            wrong("after a sync, the store holds other change files than those brought");
        }
    };

    if (script.join) {
        put(*script.join);
        if (const auto there = holder.store.snapshots(); std::ranges::find(there, *script.join) == there.end()) {
            wrong("the snapshot to join from is not in the store");
        }
    }
    holder.engine.join(library);
    run.applied_at_join = applied();
    if (const auto* s = script.join ? archive.snapshot(*script.join) : nullptr;
        s != nullptr && run.applied_at_join != without_zeros(s->files)) {
        run.refused["Join"] = "the join did not start from " + s->name.machine + "/" + std::to_string(s->name.files);
    }

    bool catching_up = false;  // the catch-up plan's snapshot came, its sync not yet
    for (const auto& a : script.arrivals) {
        if (const auto* f = std::get_if<FileName>(&a)) {
            deliver(*f);
        } else if (const auto* name = std::get_if<sync::SnapshotName>(&a)) {
            put(*name);
            catching_up = script.catch_up && script.catch_up->snapshot == *name;
        } else if (!catching_up) {
            sync_now(std::get<Sync>(a).may_catch_up);
        } else {
            // What the construction is for: the snapshot alone there, the
            // machine's files applied up to ``from`` and no further.
            const auto& plan = *script.catch_up;
            const auto there = holder.store.snapshots();
            const auto before = applied();
            const auto it = before.find(plan.machine);
            const auto done = it != before.end() ? it->second : 0;
            const auto at = " (" + plan.machine + "'s files applied up to " + std::to_string(done) + ", from "
                            + std::to_string(plan.from) + " to come)";
            if (there.size() != 1 || there.front() != plan.snapshot) {
                wrong("the catch-up snapshot is not the only one there" + at);
            } else if (delivered.contains({plan.machine, plan.from})) {
                wrong("the file to be caught up past is there" + at);
            } else if (done != plan.from - 1) {
                wrong("the files before the one caught up past are not all applied" + at);
            }
            sync_now(std::get<Sync>(a).may_catch_up);
            catching_up = false;
            if (!run.last.caught_up && run.harness.empty()) {
                auto& why = run.refused["CatchUp"];
                why = "it did not catch up" + at;
                for (const auto& n : run.last.not_applied) {
                    why += "; " + n.why;
                }
            }
        }
    }
    for (const auto& [name, file] : archive.files) {
        deliver(name);
    }
    sync_now(true);
    run.state = state_of(holder.db);
    (void)holder.engine.sync(false);
    run.after_idle = state_of(holder.db);
    return run;
}

// ---- Findings ----

std::string incomplete_of(const LibraryState& state, const sync::SyncResult& last, const Archive& archive)
{
    std::string out;
    if (state.applied() != archive.last()) {
        out += "it applied less than the archive holds; ";
    }
    if (last.files_waiting > 0) {
        out += std::to_string(last.files_waiting) + " files waiting, on";
        for (const auto& m : last.waiting_on) {
            out += " " + m;
        }
        out += "; ";
    }
    for (const auto& n : last.not_applied) {
        out += "not applied " + n.machine + "#" + std::to_string(n.file) + ": " + n.why + "; ";
    }
    return out;
}

std::string partition_text(const std::vector<std::vector<std::string>>& classes)
{
    std::string out;
    for (const auto& c : classes) {
        out += out.empty() ? "{" : " | {";
        for (std::size_t i = 0; i < c.size(); ++i) {
            out += (i == 0 ? "" : ", ") + c[i];
        }
        out += "}";
    }
    return out;
}

std::string finding_text(const Finding& f)
{
    return f.kind + " " + f.aspect + " " + f.table + ": " + partition_text(f.classes)
           + (f.note.empty() ? std::string() : " (" + f.note + ")");
}

namespace {

using Actors = std::vector<const Actor*>;

/// ``members`` split into classes of equal ``projection``, each in the
/// order of its first member.
std::vector<Actors> partition(const Actors& members, const std::function<std::string(const Actor&)>& projection)
{
    std::vector<std::pair<std::string, Actors>> classes;
    for (const auto* a : members) {
        auto p = projection(*a);
        const auto it = std::ranges::find(classes, p, &std::pair<std::string, Actors>::first);
        if (it != classes.end()) {
            it->second.push_back(a);
        } else {
            classes.emplace_back(std::move(p), Actors{a});
        }
    }
    std::vector<Actors> out;
    for (auto& [p, c] : classes) {
        out.push_back(std::move(c));
    }
    return out;
}

/// What ``a`` holds of ``table``'s ``keys`` in ``aspect``, a line each.
std::string values_of(const Actor& a, Aspect aspect, const std::string& table, const std::set<std::string>& keys)
{
    std::string out;
    for (const auto& k : keys) {
        out += a.state.value(aspect, table, k) + "\n";
    }
    return out;
}

/// Whether ``among`` hold more than one value at ``place``.
bool split(const Actors& among, const Place& place)
{
    return std::ranges::any_of(among, [&](const Actor* a) {
        return a->state.value(place) != among.front()->state.value(place);
    });
}

/// Every place of ``aspect`` that any of ``among`` holds a value at.
std::set<Place> places_of(const Actors& among, Aspect aspect)
{
    std::set<Place> out;
    for (const auto* a : among) {
        const auto& values = a->state.values;
        for (auto it = values.lower_bound({aspect, "", ""}); it != values.end() && it->first.aspect == aspect; ++it) {
            out.insert(it->first);
        }
    }
    return out;
}

/// A finding of ``classes``, with ``key``'s value in each class.
Finding finding_of(std::string kind, Aspect aspect, const std::string& table, const std::vector<Actors>& classes,
                   const std::string& key)
{
    Finding f{std::move(kind), std::string(aspect_name(aspect)), table, {}, key, {}, {}};
    for (const auto& c : classes) {
        f.classes.emplace_back();
        for (const auto* a : c) {
            f.classes.back().push_back(a->label);
        }
        f.values.push_back(c.front()->state.value(aspect, table, key));
    }
    return f;
}

/// Computers that have not applied the whole SET: which files, and why.
void incomplete_findings(const std::vector<Actor>& actors, std::vector<Finding>& out)
{
    Actors all;
    std::string why;
    std::vector<std::string> short_of;
    for (const auto& a : actors) {
        all.push_back(&a);
        if (!a.incomplete.empty()) {
            short_of.push_back(a.label);
            why += (why.empty() ? "" : " ") + a.label + ": " + a.incomplete;
        }
    }
    if (const auto by_applied =
            partition(all, [](const Actor& a) { return nlohmann::json(a.state.applied()).dump(); });
        by_applied.size() > 1) {
        const auto places = places_of(all, Aspect::Applied);
        const auto it = std::ranges::find_if(places, [&](const Place& p) { return split(all, p); });
        out.push_back(finding_of("incomplete", Aspect::Applied, "-", by_applied, it != places.end() ? it->key : ""));
    }
    if (!short_of.empty()) {
        out.push_back({"incomplete", "Waiting", "-", {short_of}, "", {}, why});
    }
}

/// The shared state of each record, named once: ``order`` by the first
/// aspect the holders and the server split on, else ``live`` by the first
/// any computer differs in (one with its own state).
void shared_findings(const Actors& whole, std::vector<Finding>& out)
{
    struct Named {
        std::string kind;
        Aspect aspect;
    };
    std::map<std::pair<std::string, std::string>, Named> named;  // by table and key
    const auto members_for = [&](Aspect aspect) {
        Actors members;
        std::ranges::copy_if(whole, std::back_inserter(members), [&](const Actor* a) {
            return aspect != Aspect::Counter || a->state.values.contains({Aspect::Counter, "-", "-"});
        });
        return members;
    };
    for (const auto aspect : {Aspect::Alive, Aspect::Document, Aspect::Versions, Aspect::Held, Aspect::Media,
                              Aspect::Counter}) {
        const auto members = members_for(aspect);
        Actors others;
        std::ranges::copy_if(members, std::back_inserter(others),
                             [](const Actor* a) { return a->role != ActorRole::Editor; });
        for (const auto& p : places_of(members, aspect)) {
            const auto record = std::make_pair(p.table, p.key);
            const auto it = named.find(record);
            if (it != named.end() && it->second.kind == "order") {
                continue;
            }
            if (split(others, p)) {
                named.insert_or_assign(record, Named{"order", aspect});
            } else if (it == named.end() && split(members, p)) {
                named.emplace(record, Named{"live", aspect});
            }
        }
    }
    std::map<std::tuple<Aspect, std::string, std::string>, std::set<std::string>> keys;  // by aspect, table, kind
    for (const auto& [record, n] : named) {
        keys[{n.aspect, record.first, n.kind}].insert(record.second);
    }
    for (const auto& [where, found] : keys) {
        const auto& [aspect, table, kind] = where;
        const auto classes = partition(members_for(aspect),
                                       [&](const Actor& a) { return values_of(a, aspect, table, found); });
        out.push_back(finding_of(kind, aspect, table, classes, *found.begin()));
    }
}

/// Whether ``a`` and ``b`` hold the same shared state: files applied, shared
/// copies, held changes and media.
bool same_shared(const Actor& a, const Actor& b)
{
    const auto shared = [](const LibraryState& s) {
        return std::ranges::subrange(s.values.begin(), s.values.lower_bound({Aspect::Counter, "", ""}));
    };
    return std::ranges::equal(shared(a.state), shared(b.state));
}

/// The rows, among computers whose whole shared state is the same.
void rows_findings(const Actors& whole, std::vector<Finding>& out)
{
    std::vector<Actors> groups;
    for (const auto* a : whole) {
        const auto it = std::ranges::find_if(groups, [&](const Actors& g) { return same_shared(*g.front(), *a); });
        if (it != groups.end()) {
            it->push_back(a);
        } else {
            groups.push_back({a});
        }
    }
    for (const auto& group : groups) {
        std::map<std::string, std::set<std::string>> keys;  // by table
        for (const auto& p : places_of(group, Aspect::Rows)) {
            if (split(group, p)) {
                keys[p.table].insert(p.key);
            }
        }
        for (const auto& [table, found] : keys) {
            const auto classes =
                partition(group, [&](const Actor& a) { return values_of(a, Aspect::Rows, table, found); });
            out.push_back(finding_of("rows", Aspect::Rows, table, classes, *found.begin()));
        }
    }
}

/// Records still marked once all is applied and sent.
void marked_findings(const Actors& whole, std::vector<Finding>& out)
{
    std::map<std::string, std::set<std::string>> keys;  // by table
    for (const auto& p : places_of(whole, Aspect::Marked)) {
        keys[p.table].insert(p.key);
    }
    for (const auto& [table, found] : keys) {
        const auto classes =
            partition(whole, [&](const Actor& a) { return values_of(a, Aspect::Marked, table, found); });
        out.push_back(finding_of("marked", Aspect::Marked, table, classes, *found.begin()));
    }
}

/// A holder whose library changed in a sync with nothing new.
void idle_findings(const Actors& whole, std::vector<Finding>& out)
{
    for (const auto* a : whole) {
        if (a->after_idle && *a->after_idle != a->state) {
            const auto d = compare(a->state, *a->after_idle);
            Finding f{"idle", "-", "-", {{a->label}}, "", {}, ""};
            if (!d.empty()) {
                f.aspect = aspect_name(d.front().aspect);
                f.table = d.front().table;
                f.key = d.front().key;
            }
            out.push_back(std::move(f));
        }
    }
}

}  // namespace

std::vector<Finding> classify(const std::vector<Actor>& actors)
{
    std::vector<Finding> out;
    // Those that have not applied it all are said, and compared no further.
    incomplete_findings(actors, out);
    Actors whole;
    for (const auto& a : actors) {
        if (a.incomplete.empty()) {
            whole.push_back(&a);
        }
    }
    shared_findings(whole, out);
    rows_findings(whole, out);
    marked_findings(whole, out);
    idle_findings(whole, out);
    return out;
}

Finding threw(const std::string& what)
{
    return {"threw", "-", "-", {}, "", {}, what};
}

// ---- A seed's run, and many ----

std::string plain_label(std::string label)
{
    static constexpr std::string_view k_caught_up = "+catch-up";
    if (label.ends_with(k_caught_up)) {
        label.resize(label.size() - k_caught_up.size());
    }
    return label;
}

void replay(SeedRun& run, std::string_view library, int holders, const Script& server)
{
    const auto add = [&](const std::string& label, const Script& script) {
        Holder holder("holder-" + label);
        const auto r = run_script(holder, run.archive, script, library);
        // The ``catch-up`` holder catches up by its script, or a finding says
        // why not.
        const auto name = label + (r.caught_up && label != "catch-up" ? "+catch-up" : "");
        run.actors.push_back(
            {name, ActorRole::Holder, r.state, incomplete_of(r.state, r.last, run.archive), r.after_idle});
        run.scripts[name] = script;
        run.counts.holder_catch_ups += r.partial_catch_ups;
        if (!r.harness.empty()) {
            run.findings.push_back({"harness", "-", "-", {{name}}, "", {}, r.harness});
        }
        for (const auto& [step, why] : r.refused) {
            run.findings.push_back({"incomplete", step, "-", {{name}}, "", {}, why});
        }
    };
    for (int h = 0; h < holders; ++h) {
        std::seed_seq seq{run.seed, static_cast<unsigned>(h)};
        std::mt19937 rng(seq);
        add(holder_label(h), make_script(run.archive, holder_kind(h), rng));
    }
    add("server-replay", server);
    auto found = classify(run.actors);
    run.findings.insert(run.findings.end(), found.begin(), found.end());
}

std::string trace(const Archive& archive, const std::string& table, const std::string& key)
{
    std::string out;
    for (const auto& [name, file] : archive.files) {
        for (const auto& c : file.changes) {
            if (c.table != table || c.key != key) {
                continue;
            }
            out += "      " + name.machine + "#" + std::to_string(name.sequence) + " seen "
                   + nlohmann::json(file.seen).dump() + ": "
                   + (c.deleted ? std::string("deleted") : "sets " + nlohmann::json(c.fields).dump()) + "\n";
        }
    }
    for (const auto& s : archive.snapshots) {
        const auto index = sync::snapshot_index_from_json(sync::unseal(s.index, "A snapshot").body);
        sync::PartReader reader(index);
        for (const auto& ref : index.parts) {
            const auto part = reader.next(s.parts.at(ref.sha256));
            for (const auto& r : part.records) {
                if (r.table == table && r.key == key) {
                    out += "      snapshot [" + s.name.machine + "/" + std::to_string(s.name.files) + "]"
                           + (s.mid_history ? " mid-history" : "") + (s.final ? " final" : "") + ": "
                           + (r.document ? "live" : "deleted") + "\n";
                }
            }
        }
    }
    return out.empty() ? "      (no file or snapshot touches it)\n" : out;
}

std::string seed_report(const SeedRun& run, bool detail)
{
    const auto& c = run.counts;
    std::ostringstream out;
    out << "seed " << run.seed << ": " << run.findings.size() << " findings, " << c.files << " files, "
        << c.mid_snapshots << " mid-history snapshots" << (c.final_snapshot ? "" : " and no final one") << ", "
        << c.let_go << " files let go, " << c.holder_catch_ups << " catch-ups onto a partly applied library ("
        << c.history_catch_ups << " in the history), " << c.bible_pairs << " Bibles deleted against a rename or use, "
        << c.split_fields << " fields last set on two computers at once, " << c.settling_files
        << " files sent while settling; " << std::fixed << std::setprecision(1) << run.seconds << " s\n"
        << "  again: SEVENTHSLIDE_SEED=" << run.seed
        << " SEVENTHSLIDE_SEEDS=1 SEVENTHSLIDE_ORDER_DETAIL=1 QT_QPA_PLATFORM=offscreen "
           "build/bin/seventhslide_tests_sync \"[.order]\"\n";
    for (const auto& f : run.findings) {
        out << "  " << finding_text(f) << "\n";
        if (!detail || f.classes.empty()) {
            continue;
        }
        if (!f.key.empty()) {
            out << "    " << f.table << " " << f.key << ":\n";
            for (std::size_t i = 0; i < f.values.size(); ++i) {
                out << "      " << partition_text({f.classes[i]}) << " "
                    << (f.values[i].empty() ? "(none)" : f.values[i]) << "\n";
            }
            if (f.table != "-") {
                out << "    trace:\n" << trace(run.archive, f.table, f.key);
            }
        }
        const auto largest =
            std::ranges::max_element(f.classes, {}, [](const auto& labels) { return labels.size(); });
        for (const auto& cls : f.classes) {
            if (&cls == &*largest) {
                continue;
            }
            for (const auto& label : cls) {
                if (const auto it = run.scripts.find(label); it != run.scripts.end()) {
                    out << "    script of " << label << ": " << describe(it->second) << "\n";
                }
            }
        }
    }
    return out.str();
}

std::string json_line(const SeedRun& run)
{
    nlohmann::json findings = nlohmann::json::array();
    for (const auto& f : run.findings) {
        auto classes = f.classes;
        for (auto& cls : classes) {
            for (auto& label : cls) {
                label = plain_label(label);
            }
        }
        findings.push_back({{"class", f.kind},
                            {"aspect", f.aspect},
                            {"table", f.table},
                            {"classes", classes},
                            {"key", f.key},
                            {"values", f.values},
                            {"note", f.note}});
    }
    std::vector<std::string> caught_up;
    for (const auto& a : run.actors) {
        if (a.label != plain_label(a.label)) {
            caught_up.push_back(plain_label(a.label));
        }
    }
    return nlohmann::json{{"seed", run.seed}, {"findings", findings}, {"caught_up", caught_up}}.dump();
}

void Summary::add(const SeedRun& run)
{
    ++seeds_;
    seconds_ += run.seconds;
    const auto& c = run.counts;
    total_.files += c.files;
    total_.mid_snapshots += c.mid_snapshots;
    total_.let_go += c.let_go;
    total_.holder_catch_ups += c.holder_catch_ups;
    total_.history_catch_ups += c.history_catch_ups;
    total_.bible_pairs += c.bible_pairs;
    total_.split_fields += c.split_fields;
    total_.settling_files += c.settling_files;
    seeds_no_mid_ += c.mid_snapshots == 0 ? 1 : 0;
    seeds_no_final_ += c.final_snapshot ? 0 : 1;
    seeds_let_go_ += c.let_go > 0 ? 1 : 0;
    seeds_bible_ += c.bible_pairs > 0 ? 1 : 0;
    seeds_split_ += c.split_fields > 0 ? 1 : 0;
    if (run.findings.empty()) {
        return;
    }
    ++red_;
    std::set<std::string> classes;
    std::set<std::string> places;
    std::set<std::string> partitions;
    for (const auto& f : run.findings) {
        classes.insert(f.kind);
        places.insert(f.kind + " " + f.aspect + " " + f.table);
        auto plain = f.classes;
        for (auto& cls : plain) {
            for (auto& label : cls) {
                label = plain_label(label);
            }
        }
        partitions.insert(f.kind + " " + f.aspect + " " + f.table + ": " + partition_text(plain));
    }
    for (const auto& x : classes) {
        by_class_[x].push_back(run.seed);
    }
    for (const auto& x : places) {
        by_place_[x].push_back(run.seed);
    }
    for (const auto& x : partitions) {
        by_partition_[x].push_back(run.seed);
    }
}

std::string Summary::text() const
{
    const auto most_first = [](const Seeds& by) {
        std::vector<std::pair<std::string, std::vector<unsigned>>> out(by.begin(), by.end());
        std::ranges::stable_sort(out, std::greater<>(), [](const auto& e) { return e.second.size(); });
        return out;
    };
    const auto mean = [&](int total) {
        std::ostringstream m;
        m << std::fixed << std::setprecision(1) << (seeds_ > 0 ? static_cast<double>(total) / seeds_ : 0.0);
        return m.str() + (total == 0 ? " (not exercised)" : "");
    };
    std::ostringstream out;
    out << "Seeds " << seeds_ << ", red " << red_ << ", " << std::fixed << std::setprecision(1) << seconds_ << " s ("
        << (seeds_ > 0 ? seconds_ / seeds_ : 0.0) << " s a seed)\n";
    out << "By class (seeds):";
    for (const auto& [cls, seeds] : by_class_) {
        out << " " << cls << " " << seeds.size() << ";";
    }
    out << "\nBy class, aspect and table (seeds):\n";
    for (const auto& [place, seeds] : most_first(by_place_)) {
        out << "  " << seeds.size() << "  " << place << "\n";
    }
    out << "Commonest partitions (seeds, the first 10):\n";
    auto common = most_first(by_partition_);
    common.resize(std::min<std::size_t>(common.size(), 10));
    for (const auto& [partition, seeds] : common) {
        out << "  " << seeds.size() << "  " << partition << "\n    seeds";
        for (std::size_t i = 0; i < std::min<std::size_t>(seeds.size(), 10); ++i) {
            out << " " << seeds[i];
        }
        out << "\n";
    }
    const auto& t = total_;
    out << "A seed's history, on the mean: " << mean(t.files) << " change files; " << mean(t.mid_snapshots)
        << " mid-history snapshots (" << seeds_no_mid_ << " seeds with none; " << seeds_no_final_
        << " with no final one); " << mean(t.let_go) << " files let go (in " << seeds_let_go_ << " seeds); "
        << mean(t.holder_catch_ups) << " catch-ups onto a partly applied library by holders, "
        << mean(t.history_catch_ups) << " in the history; " << mean(t.bible_pairs)
        << " Bibles deleted on one editor and renamed or used on another (in " << seeds_bible_ << " seeds); "
        << mean(t.split_fields) << " fields last set on two computers at once (in " << seeds_split_ << " seeds); "
        << mean(t.settling_files) << " files sent while settling\n";
    return out.str();
}

}  // namespace seventhslide::test::order
