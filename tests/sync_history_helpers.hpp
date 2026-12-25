#pragma once

// Computers sharing one library, for the tests of the sync rules: each holds a
// replicated state, and what its user does becomes change files that touch what
// was worked on and used. ``random_history`` has them work at random, folding
// in each other's files late and in different orders.
//
// Only what the rules need of a computer: no database, no copies.

#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// A uid of its own for each letter, in the letters' order.
inline std::string uid(char letter)
{
    return std::string(32, letter);
}

/// Numbers from the engine alone: the library's distributions differ between
/// platforms.
class Dice {
public:
    explicit Dice(unsigned seed)
        : engine_(seed)
    {
    }
    std::size_t below(std::size_t n) { return engine_() % n; }
    bool one_in(std::size_t n) { return below(n) == 0; }
    template <typename List>
    auto& of(List& from)
    {
        return *std::next(std::begin(from), static_cast<std::ptrdiff_t>(below(std::size(from))));
    }

private:
    std::mt19937 engine_;
};

/// One computer. Its user's work is kept until ``send`` makes a change file of
/// it, as one sync does.
class Computer {
public:
    explicit Computer(std::string machine)
        : machine_(std::move(machine))
    {
    }

    [[nodiscard]] const std::string& machine() const { return machine_; }
    [[nodiscard]] const sync::ReplicatedState& state() const { return state_; }
    [[nodiscard]] const sync::StateView& view() const { return view_; }
    [[nodiscard]] bool shows(const sync::RecordId& id) const { return view_.shows(id); }
    /// Its change files, each sync's together.
    [[nodiscard]] const std::vector<std::vector<sync::FileChanges>>& sent() const { return sent_; }

    void create(const sync::RecordId& id, const std::map<std::string, nlohmann::json>& fields = {})
    {
        draft_.records[id].created = true;
        for (const auto& named : names_of(id, {})) {
            use(named);
        }
        for (const auto& [field, value] : fields) {
            write(id, field, value);
        }
        touch_above(id);
    }

    /// A field, or a record's owner: a move.
    void write(const sync::RecordId& id, const std::string& field, const nlohmann::json& value)
    {
        const auto before = names_in(id, field, value_of(id, field));
        draft_.records[id].fields[field] = {value};
        for (const auto& named : names_in(id, field, value)) {
            if (!before.contains(named)) {
                use(named);
            }
        }
        touch_above(id);
    }

    /// The cut of a circle, written down: at the top, as its user saw it.
    void write_cut(const sync::RecordId& folder) { draft_.records[folder].fields["parent_id"] = {nullptr, true}; }

    void add_words(const sync::RecordId& id, const std::string& field, const std::set<std::string>& words)
    {
        change_words(id, field).added = words;
    }

    /// ``words``, as far as this computer has them.
    void remove_words(const sync::RecordId& id, const std::string& field, const std::set<std::string>& words)
    {
        const auto& list = state_.values.at(id).words.at(field);
        for (const auto& word : words) {
            change_words(id, field).removed[word] = list.words.at(word).added;
        }
    }

    void order_words(const sync::RecordId& id, const std::string& field, const std::vector<std::string>& words)
    {
        change_words(id, field).order = words;
    }

    /// ``records``, with everything under them here. An entry whose file goes
    /// is listed with it, as the app takes it out itself. Taking a record out
    /// of an owner that stays is work on that owner, but not when it only
    /// moves (``moved``: a picture filed elsewhere).
    void remove(const std::set<sync::RecordId>& records, bool moved = false)
    {
        auto group = records;
        for (bool grew = true; grew;) {
            grew = false;
            for (const auto& [id, view] : view_.records) {
                for (const auto& owner : owners_of(id)) {
                    if (group.contains(owner) && !created_now(id)) {
                        grew = group.insert(id).second || grew;
                    }
                }
            }
        }
        if (!draft_.deleted) {
            draft_.deleted.emplace();
        }
        for (const auto& id : group) {
            sync::Ties ties;
            for (const auto& ref : db::owner_references(id.table)) {
                const std::string field(ref.field);
                if (const auto& owner = view_.records.at(id).owners.at(field)) {
                    ties.owners[field] = {std::string(ref.target), *owner};
                }
            }
            ties.names = names_of(id, state_.values.at(id).fields);
            draft_.deleted->records[id] = ties;
            for (const auto& [field, owner] : ties.owners) {
                if (!moved && !group.contains(owner)) {
                    touch(owner);
                    touch_above(owner);
                }
            }
        }
    }

    /// Makes a change file of the work since the last, or, with its delete in
    /// two, as many as that takes.
    void send(bool in_two = false)
    {
        auto file = std::exchange(draft_, {});
        for (auto& [id, change] : file.records) {
            // A change says that its record is used.
            change.touched = change.touched && !change.created && change.words.empty()
                             && std::ranges::all_of(change.fields, [](const auto& field) { return field.second.cut; });
        }
        file.seen = state_.absorbed;
        file.seen.erase(machine_);
        file.file = {machine_, sync::count_of(state_.absorbed, machine_) + 1};
        file.counter = state_.greatest_counter + 1;
        std::vector<sync::FileChanges> files;
        if (file.deleted) {
            file.deleted->first = file.file;
            file.deleted->seen = file.seen;
        }
        files.push_back(file);
        if (in_two && file.deleted && file.deleted->records.size() > 1) {
            auto& first = *files.front().deleted;
            first.parts = 2;
            auto second = file;
            second.records.clear();
            second.file.sequence += 1;
            second.counter += 1;
            second.deleted = first;
            second.deleted->part = 2;
            const auto middle = std::next(first.records.begin(), static_cast<std::ptrdiff_t>(first.records.size() / 2));
            second.deleted->records = {middle, first.records.end()};
            first.records.erase(middle, first.records.end());
            files.push_back(std::move(second));
        }
        for (auto& made : files) {
            made.last = files.back().file.sequence;
        }
        fold(files);
        sent_.push_back(std::move(files));
    }

    /// Folds in what ``other`` has sent and this has not, at most ``syncs`` of
    /// its syncs.
    void take(const Computer& other, std::size_t syncs = static_cast<std::size_t>(-1))
    {
        for (const auto& files : other.sent_) {
            if (syncs > 0 && !sync::saw(state_.absorbed, files.front().file)) {
                fold(files);
                --syncs;
            }
        }
    }

private:
    void fold(const std::vector<sync::FileChanges>& files)
    {
        for (const auto& file : files) {
            join(state_, changes_of(file));
            drop_values_past_rescue(state_);
        }
        view_ = view_of(state_);
    }

    sync::WordChanges& change_words(const sync::RecordId& id, const std::string& field)
    {
        touch_above(id);
        return draft_.records[id].words[field];
    }

    [[nodiscard]] nlohmann::json value_of(const sync::RecordId& id, const std::string& field) const
    {
        const auto values = state_.values.find(id);
        if (values == state_.values.end() || !values->second.fields.contains(field)) {
            return nullptr;
        }
        return values->second.fields.at(field).value;
    }

    static std::set<sync::RecordId> names_in(const sync::RecordId& id, const std::string& field,
                                             const nlohmann::json& value)
    {
        std::set<sync::RecordId> out;
        for (const auto& [place, named] : sync::names_in_json(id, field, value)) {
            out.insert(named);
        }
        return out;
    }

    /// What a record holding ``fields`` names, and what its key does besides
    /// its owner.
    static std::set<sync::RecordId> names_of(const sync::RecordId& id,
                                             const std::map<std::string, sync::FieldWrite>& fields)
    {
        std::set<sync::RecordId> out;
        for (const auto& [field, write] : fields) {
            out.merge(names_in(id, field, write.value));
        }
        for (const auto& name : db::k_sync_key_names) {
            if (name.table == id.table) {
                out.insert({std::string(name.target), std::string(db::key_column_value(id.table, id.key, name.column))});
            }
        }
        return out;
    }

    /// Its owners, as its user has it.
    [[nodiscard]] std::set<sync::RecordId> owners_of(const sync::RecordId& id) const
    {
        std::set<sync::RecordId> out;
        const auto draft = draft_.records.find(id);
        const auto here = view_.records.find(id);
        for (const auto& ref : db::owner_references(id.table)) {
            const std::string field(ref.field);
            nlohmann::json owner = std::string(db::key_column_value(id.table, id.key, field));
            if (draft != draft_.records.end() && draft->second.fields.contains(field)) {
                owner = draft->second.fields.at(field).value;
            } else if (owner == "") {
                const auto* read = here != view_.records.end() ? &here->second.owners.at(field) : nullptr;
                owner = read != nullptr && *read ? nlohmann::json(**read) : nlohmann::json();
            }
            if (owner.is_string()) {
                out.insert({std::string(ref.target), owner.get<std::string>()});
            }
        }
        return out;
    }

    [[nodiscard]] bool created_now(const sync::RecordId& id) const
    {
        const auto draft = draft_.records.find(id);
        return draft != draft_.records.end() && draft->second.created;
    }

    void touch(const sync::RecordId& id) { draft_.records[id].touched = true; }

    void touch_above(const sync::RecordId& id)
    {
        for (const auto& owner : owners_of(id)) {
            touch(owner);
            touch_above(owner);
        }
    }

    /// What is not here cannot be used.
    void use(const sync::RecordId& id)
    {
        if (shows(id) || created_now(id)) {
            touch(id);
            touch_above(id);
        }
    }

    std::string machine_;
    sync::ReplicatedState state_;
    sync::StateView view_;
    sync::FileChanges draft_;
    std::vector<std::vector<sync::FileChanges>> sent_;
};

/// Every computer folds in what every other sent, each in an order of its own.
/// They then hold one state; what it shows.
inline const sync::StateView& sync_all(std::initializer_list<Computer*> computers)
{
    const std::vector<Computer*> all(computers);
    for (std::size_t i = 0; i < all.size(); ++i) {
        for (std::size_t j = 1; j < all.size(); ++j) {
            all[i]->take(*all[(i + j) % all.size()]);
        }
    }
    for (const auto* computer : all) {
        REQUIRE(computer->state() == all.front()->state());
    }
    return all.front()->view();
}

/// The records a random history is made of.
struct HistoryRecords {
    std::vector<sync::RecordId> songs, profiles, services, rows, folders, documents, albums, pictures, programs, outputs,
        machines, sends;

    HistoryRecords()
    {
        for (const char c : {'1', '2', '3'}) {
            songs.push_back({"songs", uid(c)});
            rows.push_back({"service_items", uid(c)});
            documents.push_back({"freeform_items", uid(c)});
            folders.push_back({"freeform_folders", uid(c)});
            pictures.push_back({"image_files", std::string(1, c) + ".jpg"});
        }
        for (const char c : {'a', 'b', 'c'}) {
            sends.push_back({"signage_sends", uid(c)});
        }
        for (const char c : {'1', '2'}) {
            profiles.push_back({"style_profiles", uid(c)});
            services.push_back({"services", uid(c)});
            albums.push_back({"image_folders", uid(c)});
            programs.push_back({"signage_programs", uid(c)});
            outputs.push_back({"signage_outputs", uid(c)});
            machines.push_back({"signage_machines", std::string("machine-") + c});
        }
    }
};

/// Those of ``from`` that ``computer`` shows.
inline std::vector<sync::RecordId> shown_of(const Computer& computer, const std::vector<sync::RecordId>& from)
{
    std::vector<sync::RecordId> out;
    for (const auto& id : from) {
        if (computer.shows(id)) {
            out.push_back(id);
        }
    }
    return out;
}

/// One document in several hands at once: one moves it to another folder, one
/// who may know of that deletes the folder, and one who does not works on the
/// document, or moves it too and may delete where to.
inline void meet_on_a_document(std::array<Computer, 3>& computers, Dice& dice, const HistoryRecords& all)
{
    const auto first = dice.below(3);
    const auto second = 1 + dice.below(2);
    auto& mover = computers[first];
    auto& deleter = computers[(first + second) % 3];
    auto& other = computers[(first + 3 - second) % 3];
    const auto& document = dice.of(all.documents);
    const auto move = [&](Computer& computer) {
        if (const auto folders = shown_of(computer, all.folders); !folders.empty()) {
            computer.write(document, "folder_id", dice.of(folders).key);
            computer.send();
        }
    };
    const auto delete_folder = [&](Computer& computer) {
        if (!computer.shows(document)) {
            return;
        }
        if (const auto& folder = computer.view().records.at(document).owners.at("folder_id")) {
            const sync::RecordId going{"freeform_folders", *folder};
            if (dice.one_in(4)) {
                computer.remove({document});
                computer.send();
            }
            computer.remove({going});
            computer.send(dice.one_in(3));
        }
    };
    if (!mover.shows(document) || !other.shows(document)) {
        return;
    }
    move(mover);
    if (!dice.one_in(4)) {
        deleter.take(mover);
    }
    delete_folder(dice.one_in(3) ? mover : deleter);
    if (dice.one_in(2)) {
        other.write(document, "name", std::to_string(dice.below(1000)));
        other.send();
    } else {
        move(other);
        if (dice.one_in(2)) {
            delete_folder(other);
        }
    }
}

/// One thing ``computer``'s user does at random: to what it shows, or a record
/// it does not show, made again under its name (a file, an entry, a Send)
/// or for the first time.
inline void work_at_random(Computer& computer, Dice& dice, const HistoryRecords& all)
{
    using nlohmann::json;
    using sync::RecordId;
    const auto shown = [&](const std::vector<RecordId>& from) { return shown_of(computer, from); };
    const auto owner_or_none = [&](const std::vector<RecordId>& from) {
        const auto there = shown(from);
        return there.empty() || dice.one_in(4) ? json() : json(dice.of(there).key);
    };
    // A file or an entry deleted may be made again under its name; what has a
    // uid is not, but for a Send (below).
    const auto may_create = [&](const RecordId& id) {
        const auto record = computer.state().records.find(id);
        return !computer.shows(id)
               && (!db::syncs_by_uid(id.table) || record == computer.state().records.end()
                   || (!record->second.exists() && record->second.deleted_by.empty()));
    };
    const auto value = [&] { return json(std::to_string(dice.below(1000))); };
    /// Whether ``folder`` is ``under`` or somewhere in it.
    const auto within = [&](const RecordId& folder, const RecordId& under) {
        auto at = folder;
        while (at != under) {
            const auto& parent = computer.view().records.at(at).owners.at("parent_id");
            if (!parent) {
                return false;
            }
            at.key = *parent;
        }
        return true;
    };

    switch (dice.below(9)) {
    case 0: {
        const auto& song = dice.of(all.songs);
        if (may_create(song)) {
            computer.create(song, {{"title", value()}});
        } else if (computer.shows(song)) {
            dice.one_in(2) ? computer.remove({song}) : computer.write(song, "title", value());
        }
        break;
    }
    case 1: {
        const auto& profile = dice.of(all.profiles);
        const auto songs = shown(all.songs);
        json data = {{"songs", json::object()}, {"song_verse_orders", json::object()}};
        for (const auto& song : songs) {
            if (dice.one_in(2)) {
                data["songs"][song.key] = {{"1", value()}};
            }
        }
        if (may_create(profile)) {
            computer.create(profile, {{"data", data.dump()}});
        } else if (computer.shows(profile)) {
            if (dice.one_in(3)) {
                std::set<RecordId> going{profile};
                if (!songs.empty() && dice.one_in(2)) {
                    going.insert(dice.of(songs));
                }
                computer.remove(going);
            } else {
                computer.write(profile, "data", data.dump());
            }
        }
        break;
    }
    case 2: {
        const auto& service = dice.of(all.services);
        const auto& row = dice.of(all.rows);
        if (may_create(service)) {
            computer.create(service, {{"name", value()}});
        } else if (computer.shows(service)) {
            if (may_create(row)) {
                const auto rows = shown(all.rows);
                const auto data = rows.empty()
                    ? json::object()
                    : json{{"actions", json::array({json{{"play", dice.of(rows).key}}})}};
                computer.create(row, {{"service_id", service.key}, {"data", data.dump()}});
            } else if (computer.shows(row) && dice.one_in(2)) {
                dice.one_in(2) ? computer.remove({row}) : computer.write(row, "service_id", service.key);
            } else {
                dice.one_in(2) ? computer.remove({service}) : computer.write(service, "name", value());
            }
        }
        break;
    }
    case 3:
    case 4: {
        const auto& folder = dice.of(all.folders);
        if (may_create(folder)) {
            computer.create(folder, {{"name", value()}, {"parent_id", owner_or_none(all.folders)}});
        } else if (computer.shows(folder)) {
            const auto parents = shown(all.folders);
            const auto& parent = dice.of(parents);
            if (dice.one_in(4)) {
                computer.remove({folder});
            } else if (!within(parent, folder)) {
                computer.write(folder, "parent_id", parent.key);
            } else {
                computer.write(folder, "parent_id", nullptr);
            }
        }
        break;
    }
    case 5: {
        const auto& document = dice.of(all.documents);
        if (may_create(document)) {
            computer.create(document, {{"folder_id", owner_or_none(all.folders)}, {"name", value()}});
        } else if (computer.shows(document)) {
            switch (dice.below(4)) {
            case 0: computer.remove({document}); break;
            case 1: computer.write(document, "name", value()); break;
            default: computer.write(document, "folder_id", owner_or_none(all.folders)); break;
            }
        }
        break;
    }
    case 6:
    case 7: {
        const auto& album = dice.of(all.albums);
        const auto& picture = dice.of(all.pictures);
        const auto entry_in = [&](const RecordId& in) {
            return RecordId{"image_folder_items", in.key + "/" + picture.key};
        };
        const auto entry = entry_in(album);
        std::set<RecordId> entries;
        for (const auto& in : all.albums) {
            if (computer.shows(entry_in(in))) {
                entries.insert(entry_in(in));
            }
        }
        if (may_create(picture)) {
            computer.create(picture, {{"display_name", value()}});
            if (computer.shows(album)) {
                computer.create(entry, {{"sort_order", 0}});
            }
        } else if (may_create(album)) {
            computer.create(album, {{"name", value()}, {"parent_id", nullptr}});
        } else if (computer.shows(album) && computer.shows(picture)) {
            const bool filed = computer.shows(entry);
            switch (dice.below(5)) {
            case 0:
                // The app takes the entries of a file out with it.
                entries.insert(picture);
                computer.remove(entries);
                break;
            case 1:
                // And with an album, the files in it alone.
                if (filed && entries.size() == 1) {
                    computer.remove({album, picture});
                } else {
                    computer.remove({album});
                }
                break;
            case 2:
                if (filed) {
                    computer.write(entry, "sort_order", dice.below(1000));
                }
                break;
            case 3:
                if (filed) {
                    computer.remove({entry});
                }
                break;
            default:
                if (!filed) {
                    if (!entries.empty()) {
                        computer.remove(entries, true);
                    }
                    computer.create(entry, {{"sort_order", 0}});
                }
                break;
            }
        }
        break;
    }
    default: {
        const auto& program = dice.of(all.programs);
        const auto& output = dice.of(all.outputs);
        const auto& machine = dice.of(all.machines);
        const auto& send = dice.of(all.sends);
        const RecordId route{"signage_routes", program.key + "/" + machine.key + "/left"};
        const auto outputs = shown(all.outputs);
        if (may_create(program)) {
            computer.create(program, {{"name", value()}});
        } else if (may_create(machine) && dice.one_in(2)) {
            computer.create(machine, {{"name", value()}});
        } else if (computer.shows(program)) {
            if (may_create(output)) {
                computer.create(output, {{"program_id", program.key}});
            } else if (computer.shows(route)) {
                switch (dice.below(4)) {
                case 0: computer.remove({route}); break;
                case 1:
                    computer.remove(computer.shows(machine) ? std::set<RecordId>{route, machine}
                                                            : std::set<RecordId>{route});
                    break;
                case 2: computer.remove({program}); break;
                default: computer.write(route, "output_id", dice.of(outputs).key); break;
                }
            } else if (!outputs.empty()) {
                dice.one_in(5) ? computer.remove({outputs.front()})
                               : computer.create(route, {{"output_id", outputs.front().key}});
            }
        }
        // One computer alone makes it, and may again after its delete, as one
        // put back from a backup does.
        if (!computer.shows(send) && send.key.front() == computer.machine().front()
            && (may_create(send) || dice.one_in(4))) {
            computer.create(send, {{"send", value()}});
        } else if (computer.shows(send) && dice.one_in(2)) {
            computer.remove({send});
        }
        break;
    }
    }
}

/// What each computer sent, each sync's files together.
using SentFiles = std::map<std::string, std::vector<std::vector<sync::FileChanges>>>;

/// Three computers working on one library, with ``steps`` things done between
/// them; ``each`` is called with every computer on the way that holds
/// something new.
template <typename Each>
SentFiles random_history(unsigned seed, int steps, const Each& each)
{
    Dice dice(seed);
    const HistoryRecords all;
    std::array<Computer, 3> computers = {Computer("ada"), Computer("ben"), Computer("cam")};
    for (int i = 0; i < steps; ++i) {
        auto& computer = dice.of(computers);
        // A library starts on one computer.
        if (i < 12) {
            work_at_random(computers[0], dice, all);
            computers[0].send();
            computers[1].take(computers[0]);
            computers[2].take(computers[0]);
            continue;
        }
        if (dice.one_in(3)) {
            const auto& other = dice.of(computers);
            computer.take(other, 1 + dice.below(3));
        }
        if (dice.one_in(6)) {
            meet_on_a_document(computers, dice, all);
            for (const auto& one : computers) {
                each(one);
            }
            continue;
        }
        work_at_random(computer, dice, all);
        computer.send(dice.one_in(3));
        each(computer);
    }
    sync_all({&computers[0], &computers[1], &computers[2]});
    each(computers[0]);
    SentFiles sent;
    for (const auto& computer : computers) {
        if (!computer.sent().empty()) {
            sent[computer.sent().front().front().file.machine] = computer.sent();
        }
    }
    return sent;
}

/// Calls ``each`` with the files of each sync: every computer's in their
/// order, and the computers' in one no sync would wait for.
template <typename Each>
void in_mixed_order(const SentFiles& sent, Dice& dice, const Each& each)
{
    std::vector<std::pair<const std::vector<std::vector<sync::FileChanges>>*, std::size_t>> left;
    for (const auto& [machine, syncs] : sent) {
        left.emplace_back(&syncs, 0);
    }
    while (!left.empty()) {
        const auto at = dice.below(left.size());
        auto& [syncs, next] = left[at];
        each((*syncs)[next]);
        if (++next == syncs->size()) {
            left.erase(left.begin() + static_cast<std::ptrdiff_t>(at));
        }
    }
}

}  // namespace seventhslide::test
