// The rules (sync/state_rules.hpp): what a replicated state shows, worked
// through case by case, and on random histories against the same rules stated
// plainly.

#include "sync_history_helpers.hpp"

#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/projection.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide;
using nlohmann::json;
using sync::FileChanges;
using sync::FileId;
using sync::RecordId;
using sync::ReplicatedState;
using sync::saw;
using sync::StateView;
using test::Computer;
using test::sync_all;
using test::uid;

namespace {

RecordId song(char c)
{
    return {"songs", uid(c)};
}
RecordId profile(char c)
{
    return {"style_profiles", uid(c)};
}
RecordId service(char c)
{
    return {"services", uid(c)};
}
RecordId row(char c)
{
    return {"service_items", uid(c)};
}
RecordId folder(char c)
{
    return {"freeform_folders", uid(c)};
}
RecordId document(char c)
{
    return {"freeform_items", uid(c)};
}
RecordId album(char c)
{
    return {"image_folders", uid(c)};
}
RecordId picture(char c)
{
    return {"image_files", std::string(1, c) + ".jpg"};
}
RecordId filed(char in, char what)
{
    return {"image_folder_items", album(in).key + "/" + picture(what).key};
}

/// A style profile's data with a theme for each of ``songs``.
json themes(const std::vector<RecordId>& songs, const std::string& theme = "t1")
{
    json out = {{"songs", json::object()}, {"song_verse_orders", json::object()}};
    for (const auto& s : songs) {
        out["songs"][s.key] = {{"main", theme}};
    }
    return out.dump();
}

/// A service row's data: its actions play ``rows``.
json playing(const std::vector<RecordId>& rows, const std::string& text = "Welcome")
{
    json out = {{"text", text}};
    for (const auto& r : rows) {
        out["actions"].push_back({{"play", r.key}});
    }
    return out.dump();
}

/// What ``field`` of ``id`` reads at ``computer``.
json read(const Computer& computer, const RecordId& id, const std::string& field)
{
    return sync::read_field(computer.state(), computer.view(), id, field).value();
}

/// The same, of a column that holds JSON.
json read_json(const Computer& computer, const RecordId& id, const std::string& field)
{
    return json::parse(read(computer, id, field).get<std::string>());
}

bool alive(const StateView& view, const RecordId& id)
{
    return view.records.at(id).alive;
}

/// Three computers, which begin with what ``church`` makes first.
struct Church {
    Computer church{"church"};
    Computer laptop{"laptop"};
    Computer office{"office"};

    const StateView& sync() { return sync_all({&church, &laptop, &office}); }
    /// ``church`` sends what it made, and all have it.
    void begin()
    {
        church.send();
        sync();
    }
};

// ---- The rules stated plainly --------------------------------------------------

/// The rules again, as questions asked of the sets of rescued records until no
/// answer changes. Slow, and nothing here is shared with the rules' own code.
class PlainRules {
public:
    explicit PlainRules(const ReplicatedState& state)
        : state_(state)
    {
        for (bool grew = true; grew;) {
            grew = false;
            for (const auto& [id, deleted] : state.deletes) {
                for (const auto& [x, ties] : group(deleted)) {
                    if (!counts(deleted, x) || x.table == "signage_sends") {
                        continue;
                    }
                    if (!worked_.contains({id, x}) && (by_work(x) || by_what_is_in_it(id, deleted, x))) {
                        worked_.insert({id, x});
                        ++decided[by_work(x) ? 1 : 5];
                        grew = true;
                    }
                    if (rescued(id, x)) {
                        continue;
                    }
                    const int item = worked_.contains({id, x})                    ? 1
                                     : by_owner(id, deleted, ties)                  ? 2
                                     : by_name(id, deleted, x) || by_entry(deleted, x) ? 3
                                     : by_what_it_files(id, deleted, x)             ? 4
                                                                                    : 0;
                    if (item != 0) {
                        rescued_[id].insert(x);
                        decided[item] += item == 1 ? 0 : 1;
                        grew = true;
                    }
                }
            }
        }
    }

    [[nodiscard]] StateView view() const
    {
        StateView out;
        out.rescued = rescued_;
        for (const auto& [id, record] : state_.records) {
            out.records[id].alive = alive(id);
            for (const auto& ref : db::owner_references(id.table)) {
                out.records[id].owners[std::string(ref.field)] = owner_read(id, ref);
            }
        }
        for (auto& [id, record] : out.records) {
            if (record.alive && record.owners.contains("parent_id") && smallest_of_a_circle(id)) {
                record.cut_from = std::exchange(record.owners["parent_id"], std::nullopt);
            }
        }
        for (auto& [id, record] : out.records) {
            record.shown = shown(out, id);
        }
        return out;
    }

    /// How many rescues each of the five rules gave first.
    std::map<int, int> decided;

private:
    static std::map<RecordId, sync::Ties> group(const sync::Delete& deleted)
    {
        std::map<RecordId, sync::Ties> out;
        for (const auto& [number, part] : deleted.parts_here) {
            out.insert(part.records.begin(), part.records.end());
        }
        return out;
    }

    [[nodiscard]] bool rescued(const FileId& id, const RecordId& x) const
    {
        const auto it = rescued_.find(id);
        return it != rescued_.end() && it->second.contains(x);
    }

    [[nodiscard]] bool exists(const RecordId& x) const
    {
        const auto it = state_.records.find(x);
        return it != state_.records.end() && !it->second.last_creates.empty();
    }

    [[nodiscard]] bool counts(const sync::Delete& deleted, const RecordId& x) const
    {
        if (static_cast<int>(deleted.parts_here.size()) != deleted.parts || !state_.records.contains(x)) {
            return false;
        }
        for (const auto& [number, part] : deleted.parts_here) {
            if (!part.records.contains(x)) {
                continue;
            }
            for (const auto& [machine, n] : state_.records.at(x).last_creates) {
                if (x.table != "signage_sends" && saw(state_.contexts.at({machine, n}), part.file)) {
                    return false;
                }
            }
            return true;
        }
        return false;
    }

    [[nodiscard]] std::vector<const sync::Delete*> against(const RecordId& x) const
    {
        std::vector<const sync::Delete*> out;
        for (const auto& [id, deleted] : state_.deletes) {
            if (counts(deleted, x)) {
                out.push_back(&deleted);
            }
        }
        return out;
    }

    [[nodiscard]] bool alive(const RecordId& x) const
    {
        return exists(x) && std::ranges::all_of(state_.deletes, [&](const auto& d) {
                   return !counts(d.second, x) || rescued(d.first, x);
               });
    }

    // 1
    [[nodiscard]] bool by_work(const RecordId& x) const
    {
        const auto& record = state_.records.at(x);
        return exists(x) && std::ranges::any_of(record.touches, [&](const auto& touch) {
                   return std::ranges::none_of(against(x), [&](const sync::Delete* d) {
                       const bool had_it = std::ranges::any_of(record.first_creates, [&](const auto& create) {
                           return saw(d->seen, {create.first, create.second});
                       });
                       return had_it && saw(d->seen, {touch.first, touch.second});
                   });
               });
    }

    // 2
    [[nodiscard]] bool by_owner(const FileId& id, const sync::Delete&, const sync::Ties& ties) const
    {
        return std::ranges::any_of(ties.owners, [&](const auto& owner) { return rescued(id, owner.second); });
    }

    // 3, by the delete's ties
    [[nodiscard]] bool by_name(const FileId& id, const sync::Delete& deleted, const RecordId& x) const
    {
        return std::ranges::any_of(group(deleted), [&](const auto& y) {
            return y.second.names.contains(x) && counts(deleted, y.first) && rescued(id, y.first) && alive(y.first);
        });
    }

    // 3, by an entry's key
    [[nodiscard]] bool by_entry(const sync::Delete& deleted, const RecordId& x) const
    {
        return std::ranges::any_of(state_.records, [&](const auto& entry) {
            return key_names(entry.first, false).contains(x) && alive(entry.first)
                   && std::ranges::any_of(entry.second.touches, [&](const auto& touch) {
                          return !saw(deleted.seen, {touch.first, touch.second});
                      });
        });
    }

    // 4
    [[nodiscard]] bool by_what_it_files(const FileId& id, const sync::Delete& deleted, const RecordId& x) const
    {
        const auto taken = group(deleted);
        auto names = key_names(x, true);
        std::erase_if(names, [&](const RecordId& named) { return !taken.contains(named); });
        return !names.empty()
               && std::ranges::all_of(names, [&](const RecordId& named) { return rescued(id, named); });
    }

    // 5
    [[nodiscard]] bool by_what_is_in_it(const FileId& id, const sync::Delete& deleted, const RecordId& x) const
    {
        if (!exists(x)) {
            return false;
        }
        for (const auto& [via_id, via] : state_.deletes) {
            if (!counts(via, x)) {
                continue;
            }
            for (const auto& [y, ties] : group(via)) {
                if (!worked_.contains({via_id, y})) {
                    continue;
                }
                for (const auto& ref : db::owner_references(y.table)) {
                    const auto writes = kept(y, std::string(ref.field));
                    const auto into_x = [&](const sync::FieldWrite& w) {
                        return ref.target == x.table && w.value == x.key;
                    };
                    const bool knew_all = !writes.empty() && std::ranges::all_of(writes, [&](const auto& w) {
                        return into_x(w) && saw(via.seen, w.by.file);
                    });
                    const bool saw_none = std::ranges::none_of(
                        writes, [&](const auto& w) { return saw(deleted.seen, w.by.file); });
                    if (knew_all && (via_id == id || saw_none)) {
                        return true;
                    }
                    const bool all_deleted_there = std::ranges::all_of(writes, [&](const auto& w) {
                        if (!w.value.is_string()) {
                            return false;
                        }
                        const RecordId owner{std::string(ref.target), w.value.template get<std::string>()};
                        return std::ranges::any_of(against(owner), [&](const sync::Delete* d) {
                            return saw(d->seen, w.by.file);
                        });
                    });
                    if (writes.size() >= 2 && all_deleted_there) {
                        const auto later = *std::ranges::max_element(writes, {}, &sync::FieldWrite::by);
                        if (into_x(later) && saw(via.seen, later.by.file)
                            && (via_id == id || !saw(deleted.seen, later.by.file))) {
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    }

    /// What an entry's key names, its owner only if ``with_owner``.
    static std::set<RecordId> key_names(const RecordId& id, bool with_owner)
    {
        const auto slash = id.key.find('/');
        const auto first = id.key.substr(0, slash);
        const auto rest = slash == std::string::npos ? std::string() : id.key.substr(slash + 1);
        std::set<RecordId> out;
        if (id.table == "image_folder_items") {
            out = {{"image_folders", first}, {"image_files", rest}};
        } else if (id.table == "signage_routes") {
            out = {{"signage_programs", first}};
        }
        std::erase_if(out, [&](const RecordId& r) {
            return !with_owner && (r.table == "image_folders" || r.table == "signage_programs");
        });
        return out;
    }

    [[nodiscard]] std::vector<sync::FieldWrite> kept(const RecordId& id, const std::string& field) const
    {
        std::vector<sync::FieldWrite> out;
        const auto& owners = state_.records.at(id).owners;
        if (!owners.contains(field)) {
            return out;
        }
        for (const auto& [machine, w] : owners.at(field)) {
            if (std::ranges::none_of(owners.at(field), [&](const auto& other) {
                    return other.first != machine && saw(state_.contexts.at(other.second.by.file), w.by.file);
                })) {
                out.push_back(w);
            }
        }
        return out;
    }

    [[nodiscard]] std::optional<std::string> owner_read(const RecordId& id, const db::SyncReference& ref) const
    {
        auto writes = kept(id, std::string(ref.field));
        if (writes.empty()) {
            return std::nullopt;
        }
        auto living = writes;
        std::erase_if(living, [&](const auto& w) {
            return w.value.is_string() && !alive({std::string(ref.target), w.value.template get<std::string>()});
        });
        const auto& from = living.empty() ? writes : living;
        const auto read = *std::ranges::max_element(from, {}, &sync::FieldWrite::by);
        return read.value.is_string() ? std::optional(read.value.get<std::string>()) : std::nullopt;
    }

    [[nodiscard]] bool smallest_of_a_circle(const RecordId& id) const
    {
        const auto parent_of = [&](const std::string& key) {
            return owner_read({id.table, key}, *db::column_reference(id.table, "parent_id"));
        };
        std::set<std::string> passed;
        for (auto at = parent_of(id.key); at && alive({id.table, *at}) && passed.insert(*at).second;
             at = parent_of(*at)) {
            if (*at == id.key) {
                return *passed.begin() == id.key;
            }
        }
        return false;
    }

    static bool shown(const StateView& view, const RecordId& id)
    {
        const auto it = view.records.find(id);
        if (it == view.records.end() || !it->second.alive) {
            return false;
        }
        for (const auto& ref : db::owner_references(id.table)) {
            const auto& owner = it->second.owners.at(std::string(ref.field));
            if (owner ? !shown(view, {std::string(ref.target), *owner}) : ref.required) {
                return false;
            }
        }
        const auto names = key_names(id, false);
        return std::ranges::all_of(
            names, [&](const RecordId& named) { return named.table != "image_files" || shown(view, named); });
    }

    const ReplicatedState& state_;
    std::map<FileId, std::set<RecordId>> rescued_;
    /// Rescued by 1 or 5, by delete and record.
    std::set<std::pair<FileId, RecordId>> worked_;
};

}  // namespace

// ---- Deletes against edits and uses --------------------------------------------

TEST_CASE("A service renamed while another deletes it stays, with every change made to it", "[sync][rules]")
{
    Church c;
    c.church.create(service('1'), {{"name", "Sabbath"}, {"time", "10:00"}});
    c.begin();
    c.church.remove({service('1')});
    c.church.send();
    c.laptop.write(service('1'), "name", "Easter");
    c.laptop.send();
    c.office.write(service('1'), "time", "11:00");
    c.office.send();
    CHECK_FALSE(c.church.shows(service('1')));

    CHECK(c.sync().shows(service('1')));
    CHECK(read(c.church, service('1'), "name") == "Easter");
    CHECK(read(c.church, service('1'), "time") == "11:00");
    // A field nothing wrote reads as what the schema starts it with.
    CHECK(sync::read_field(c.church.state(), c.church.view(), service('1'), "location") == std::nullopt);
}

TEST_CASE("A delete by someone who knew of every edit holds, whoever else deletes it", "[sync][rules]")
{
    Church c;
    c.church.create(song('1'), {{"title", "Hope"}});
    c.begin();
    c.laptop.write(song('1'), "title", "Hope 2");
    c.laptop.send();

    SECTION("an edit, then two deletes, one without knowing of it")
    {
        c.office.remove({song('1')});
        c.office.send();
        c.laptop.remove({song('1')});
        c.laptop.send();
        CHECK_FALSE(c.sync().shows(song('1')));
    }
    SECTION("one of the deletes alone, without knowing of the edit")
    {
        c.office.remove({song('1')});
        c.office.send();
        CHECK(c.sync().shows(song('1')));
    }
    SECTION("each deleter edited it first, without the other's edit")
    {
        c.office.write(song('1'), "lyrics", "[V1]");
        c.office.send();
        c.office.remove({song('1')});
        c.office.send();
        c.laptop.remove({song('1')});
        c.laptop.send();
        CHECK_FALSE(c.sync().shows(song('1')));
    }
    SECTION("the deleter had another's edit, which reaches a third after the delete")
    {
        c.office.write(song('1'), "lyrics", "[V1]");
        c.office.send();
        c.laptop.take(c.office);
        c.laptop.remove({song('1')});
        c.laptop.send();
        c.church.take(c.laptop);
        CHECK_FALSE(c.church.shows(song('1')));
        CHECK_FALSE(c.sync().shows(song('1')));
    }
}

TEST_CASE("An edit made after a delete that was beaten keeps the record", "[sync][rules]")
{
    Church c;
    c.church.create(song('1'), {{"title", "Hope"}});
    c.begin();
    c.laptop.write(song('1'), "title", "Hope 2");
    c.laptop.send();
    c.office.remove({song('1')});
    c.office.send();
    c.church.take(c.laptop);
    c.church.take(c.office);
    // The church has the edit and the delete, and sees the song; the laptop
    // deletes it knowing of its own edit alone.
    REQUIRE(c.church.shows(song('1')));
    c.laptop.remove({song('1')});
    c.laptop.send();
    c.church.write(song('1'), "lyrics", "[V1]");
    c.church.send();
    CHECK(c.sync().shows(song('1')));
}

TEST_CASE("Two folders each moved into and deleted by one user leave nothing hidden", "[sync][rules]")
{
    Church c;
    for (const char f : {'1', '2', '3'}) {
        c.church.create(folder(f), {{"parent_id", nullptr}});
    }
    c.church.create(document('1'), {{"folder_id", folder('1').key}});
    c.begin();
    c.laptop.write(document('1'), "folder_id", folder('2').key);
    c.laptop.send();
    c.laptop.remove({folder('2')});
    c.laptop.send();
    c.office.write(document('1'), "folder_id", folder('3').key);
    c.office.send();
    c.office.remove({folder('3')});
    c.office.send();
    const auto& view = c.sync();
    CHECK(view.shows(folder('1')));
    CHECK_FALSE(alive(view, folder('2')));
    CHECK_FALSE(alive(view, folder('3')));
    CHECK_FALSE(alive(view, document('1')));
}

TEST_CASE("A song given a theme while another deletes it stays; a theme of another's keeps nothing", "[sync][rules]")
{
    Church c;
    c.church.create(song('1'), {{"title", "Hope"}});
    c.church.create(song('2'), {{"title", "Joy"}});
    c.church.create(profile('1'), {{"data", themes({song('1'), song('2')})}});
    c.church.create(profile('2'), {{"data", themes({})}});
    c.begin();

    SECTION("a use")
    {
        c.church.remove({song('1')});
        c.church.send();
        c.laptop.write(profile('2'), "data", themes({song('1')}));
        c.laptop.send();
        CHECK(c.sync().shows(song('1')));
        CHECK(read_json(c.church, profile('1'), "data") == json::parse(themes({song('1'), song('2')}).get<std::string>()));

        // Kept for good, though nothing names it later.
        c.laptop.write(profile('2'), "data", themes({}));
        c.laptop.remove({profile('1')});
        c.laptop.send();
        CHECK(c.sync().shows(song('1')));
        // Until someone who knows of the use deletes it.
        c.church.remove({song('1')});
        c.church.send();
        CHECK_FALSE(c.sync().shows(song('1')));
    }
    SECTION("no use: another song's theme changed beside its own")
    {
        c.church.remove({song('1')});
        c.church.send();
        auto data = json::parse(themes({song('1'), song('2')}).get<std::string>());
        data["songs"][song('2').key] = {{"main", "t2"}};
        c.laptop.write(profile('1'), "data", data.dump());
        c.laptop.send();
        CHECK_FALSE(c.sync().shows(song('1')));
        // The profile names it still, and reads as if it did not.
        CHECK(read_json(c.office, profile('1'), "data").at("songs") == json{{song('2').key, {{"main", "t2"}}}});
        CHECK(c.office.state().values.at(profile('1')).fields.at("data").value == data.dump());
    }
    SECTION("no use: its words put in a service")
    {
        c.church.remove({song('1')});
        c.church.send();
        c.laptop.create(service('1'), {{"name", "Sabbath"}});
        c.laptop.create(row('1'), {{"service_id", service('1').key}, {"data", playing({}, "Hope")}});
        c.laptop.send();
        const auto& view = c.sync();
        CHECK_FALSE(view.shows(song('1')));
        CHECK(view.shows(row('1')));
    }
    SECTION("the deleter knew of the use")
    {
        c.laptop.write(profile('2'), "data", themes({song('1')}));
        c.laptop.send();
        c.sync();
        c.church.remove({song('1')});
        c.church.send();
        CHECK_FALSE(c.sync().shows(song('1')));
    }
    SECTION("used elsewhere, then deleted by its user, over an unaware delete")
    {
        c.laptop.write(profile('2'), "data", themes({song('1')}));
        c.laptop.send();
        c.office.remove({song('1')});
        c.office.send();
        c.laptop.remove({song('1')});
        c.laptop.send();
        CHECK_FALSE(c.sync().shows(song('1')));
        CHECK(read_json(c.church, profile('2'), "data").at("songs") == json::object());
    }
}

TEST_CASE("A delete by someone who never had the record beats none of its work", "[sync][rules]")
{
    Church c;
    c.church.create(folder('1'), {{"parent_id", nullptr}});
    c.begin();
    c.laptop.create(document('1'), {{"folder_id", nullptr}});
    c.laptop.send();
    c.office.take(c.laptop);
    c.office.write(document('1'), "folder_id", folder('1').key);
    c.office.send();
    // The church has the document's move but not the document, and deletes the
    // folder it is to be in.
    c.church.take(c.office);
    REQUIRE(c.church.state().records.contains(document('1')));
    REQUIRE_FALSE(c.church.state().records.at(document('1')).exists());
    REQUIRE(c.church.view().records.at(document('1')).owners.at("folder_id") == folder('1').key);
    c.church.remove({folder('1')});
    c.church.send();
    // Nothing it holds shows, so nothing comes back yet.
    CHECK_FALSE(c.church.shows(folder('1')));
    CHECK(c.church.view().rescued.empty());
    // Its maker deletes the document without knowing of the move.
    c.laptop.remove({document('1')});
    c.laptop.send();

    // Of the two deletes, only the maker's was of a document its user had.
    const auto& view = c.sync();
    CHECK(view.shows(document('1')));
    CHECK(view.shows(folder('1')));
}

TEST_CASE("A delete between one computer's two creates of an entry had seen one", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(picture('a'));
    c.church.create(filed('1', 'a'));
    c.begin();
    c.laptop.remove({filed('1', 'a')});
    c.laptop.send();
    // Taken out and filed again on the church's computer, without the laptop's.
    c.church.remove({filed('1', 'a')});
    c.church.send();
    c.church.create(filed('1', 'a'));
    c.church.send();
    // The filing is work the laptop did not know of.
    CHECK(c.sync().shows(filed('1', 'a')));
    // One who knew of both creates takes it out for good.
    c.office.remove({filed('1', 'a')});
    c.office.send();
    CHECK_FALSE(c.sync().shows(filed('1', 'a')));
}

TEST_CASE("An informed delete between two creates holds against the first's work", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(picture('a'));
    c.church.create(filed('1', 'a'));
    c.begin();
    c.laptop.write(filed('1', 'a'), "sort_order", 1);
    c.laptop.send();
    // Knowing of the first create and of the laptop's work.
    c.office.take(c.laptop);
    c.office.remove({filed('1', 'a')});
    c.office.send();
    // Taken out, filed again and taken out again, knowing of neither.
    c.church.remove({filed('1', 'a')});
    c.church.send();
    c.church.create(filed('1', 'a'));
    c.church.send();
    c.church.remove({filed('1', 'a')});
    c.church.send();
    CHECK_FALSE(alive(c.sync(), filed('1', 'a')));
}

TEST_CASE("A record added again starts again", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(album('2'), {{"parent_id", nullptr}});
    c.church.create(picture('a'));
    c.church.create(filed('1', 'a'));
    c.begin();
    c.church.create(filed('2', 'a'));
    c.church.remove({filed('1', 'a')}, true);
    c.church.send();
    const auto& moved = c.sync();
    CHECK_FALSE(moved.shows(filed('1', 'a')));
    CHECK(moved.shows(filed('2', 'a')));

    c.laptop.create(filed('1', 'a'));
    c.laptop.remove({filed('2', 'a')}, true);
    c.laptop.send();
    const auto& back = c.sync();
    CHECK(back.shows(filed('1', 'a')));
    CHECK_FALSE(back.shows(filed('2', 'a')));
}

TEST_CASE("A computer that joins from another's state has what its later files bring back", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}, {"name", "Easter"}});
    for (const char p : {'a', 'b'}) {
        c.church.create(picture(p));
        c.church.create(filed('1', p));
    }
    c.begin();
    c.laptop.write(album('1'), "name", "Easter 2026");
    c.laptop.send();
    c.church.remove({album('1')});
    c.church.send();

    // The snapshot has the delete; the rename is an old file that comes late.
    auto state = c.church.state();
    CHECK_FALSE(view_of(state).shows(album('1')));
    join(state, changes_of(c.laptop.sent().front().front()));
    const auto view = view_of(state);
    CHECK(view.shows(album('1')));
    CHECK(view.shows(filed('1', 'a')));
    CHECK(view.shows(filed('1', 'b')));
    c.sync();
    CHECK(state == c.office.state());
}

TEST_CASE("A Bible renamed while another deletes it stays, with its verses", "[sync][rules]")
{
    const RecordId bible{"bibles", uid('1')};
    const json verses = {{"columns", {"book"}}, {"rows", json::array({json::array({"Genesis"})})}};
    Church c;
    c.church.create(bible, {{"name", "KJV"}, {"verses", verses}});
    c.begin();
    c.church.remove({bible});
    c.church.send();
    c.laptop.write(bible, "name", "KJV 1769");
    c.laptop.send();
    CHECK(c.sync().shows(bible));
    CHECK(read(c.church, bible, "name") == "KJV 1769");
    CHECK(c.church.state().contents.at(read(c.church, bible, "verses").get<std::string>()) == verses.dump());
}

// ---- What comes back with what ----------------------------------------------------

TEST_CASE("An edit inside nested folders brings the folders back, with all they held", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(album('2'), {{"parent_id", album('1').key}});
    c.church.create(album('3'), {{"parent_id", album('2').key}});
    c.church.create(album('4'), {{"parent_id", album('2').key}});
    c.church.create(picture('a'));
    c.church.create(filed('4', 'a'));
    c.begin();
    c.church.remove({album('1'), picture('a')});
    c.church.send();

    SECTION("a folder renamed")
    {
        c.laptop.write(album('3'), "name", "Easter");
        c.laptop.send();
        const auto& view = c.sync();
        for (const char a : {'1', '2', '3', '4'}) {
            CHECK(view.shows(album(a)));
        }
        CHECK(view.shows(filed('4', 'a')));
        CHECK(view.shows(picture('a')));
    }
    SECTION("a folder moved out of them: only what is in it")
    {
        c.laptop.write(album('4'), "parent_id", nullptr);
        c.laptop.send();
        const auto& view = c.sync();
        CHECK(view.shows(filed('4', 'a')));
        CHECK(view.records.at(album('4')).owners.at("parent_id") == std::nullopt);
        for (const char a : {'1', '2', '3'}) {
            CHECK_FALSE(alive(view, album(a)));
        }
    }
    SECTION("a folder made in one of them")
    {
        c.laptop.create(album('5'), {{"parent_id", album('2').key}});
        c.laptop.send();
        const auto& view = c.sync();
        for (const char a : {'1', '2', '3', '4', '5'}) {
            CHECK(view.shows(album(a)));
        }
    }
}

TEST_CASE("A folder something is moved into while another deletes it comes back", "[sync][rules]")
{
    Church c;
    c.church.create(folder('1'), {{"parent_id", nullptr}});
    c.church.create(folder('2'), {{"parent_id", folder('1').key}});
    c.church.create(folder('3'), {{"parent_id", nullptr}});
    c.church.create(document('1'), {{"folder_id", folder('3').key}});
    c.begin();
    c.laptop.write(document('1'), "folder_id", folder('2').key);
    c.laptop.send();

    SECTION("by one who did not know of the move")
    {
        c.church.remove({folder('1')});
        c.church.send();
        const auto& view = c.sync();
        CHECK(view.shows(folder('1')));
        CHECK(view.shows(folder('2')));
        CHECK(view.shows(document('1')));
    }
    SECTION("not by one who did")
    {
        c.church.take(c.laptop);
        c.church.remove({folder('1')});
        c.church.send();
        const auto& view = c.sync();
        CHECK_FALSE(alive(view, folder('1')));
        CHECK_FALSE(alive(view, document('1')));
    }
}

TEST_CASE("An album comes back with its pictures, but for one another took away", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    for (const char p : {'a', 'b'}) {
        c.church.create(picture(p));
        c.church.create(filed('1', p));
    }
    c.begin();
    // The app takes the files filed nowhere else with the album.
    c.laptop.remove({album('1'), picture('a'), picture('b')});
    c.laptop.send();

    SECTION("a file deleted from the library")
    {
        c.church.remove({picture('b'), filed('1', 'b')});
        c.church.send();
    }
    SECTION("a picture taken out of the album, which is work on the album")
    {
        c.church.remove({filed('1', 'b')});
        c.church.send();
    }
    c.office.write(album('1'), "name", "Easter");
    c.office.send();
    const auto& view = c.sync();
    CHECK(view.shows(album('1')));
    CHECK(view.shows(filed('1', 'a')));
    CHECK(view.shows(picture('a')));
    // Back from the album's delete with it, and still gone by its own; so it
    // brings its file back from neither.
    CHECK(view.rescued.at({"laptop", 1}).contains(filed('1', 'b')));
    CHECK_FALSE(alive(view, filed('1', 'b')));
    CHECK_FALSE(alive(view, picture('b')));
}

TEST_CASE("Taking a picture out of an album another deletes keeps the album", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    for (const char p : {'a', 'b'}) {
        c.church.create(picture(p));
        c.church.create(filed('1', p));
    }
    c.begin();
    c.laptop.remove({album('1')});
    c.laptop.send();
    c.church.remove({filed('1', 'b')});
    c.church.send();
    const auto& view = c.sync();
    CHECK(view.shows(album('1')));
    CHECK(view.shows(filed('1', 'a')));
    CHECK_FALSE(view.shows(filed('1', 'b')));
}

TEST_CASE("A style profile brings back the songs it named, not they it", "[sync][rules]")
{
    Church c;
    c.church.create(song('1'), {{"title", "Hope"}});
    c.church.create(profile('1'), {{"name", "Sabbath"}, {"data", themes({song('1')})}});
    c.begin();
    c.church.remove({profile('1'), song('1')});
    c.church.send();

    SECTION("the profile renamed, then deleted knowing of it: the song goes too")
    {
        c.laptop.write(profile('1'), "name", "Easter");
        c.laptop.send();
        const auto& back = c.sync();
        CHECK(back.shows(profile('1')));
        CHECK(back.shows(song('1')));
        c.laptop.remove({profile('1')});
        c.laptop.send();
        const auto& gone = c.sync();
        CHECK_FALSE(alive(gone, profile('1')));
        CHECK_FALSE(alive(gone, song('1')));
    }
    SECTION("the song renamed")
    {
        c.laptop.write(song('1'), "title", "Hope 2");
        c.laptop.send();
        const auto& view = c.sync();
        CHECK(view.shows(song('1')));
        CHECK_FALSE(alive(view, profile('1')));
    }
}

TEST_CASE("A picture used comes back filed in the albums that stayed, not in one deleted", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(album('2'), {{"parent_id", nullptr}});
    c.church.create(picture('a'), {{"display_name", "Lilies"}});
    c.church.create(filed('1', 'a'));
    c.church.create(filed('2', 'a'));
    c.begin();
    c.church.remove({picture('a'), filed('1', 'a'), filed('2', 'a'), album('2')});
    c.church.send();
    c.laptop.write(picture('a'), "display_name", "Lily");
    c.laptop.send();
    const auto& view = c.sync();
    CHECK(view.shows(picture('a')));
    CHECK(view.shows(filed('1', 'a')));
    CHECK_FALSE(alive(view, album('2')));
    CHECK_FALSE(alive(view, filed('2', 'a')));
}

TEST_CASE("An entry whose file was added again waits for no more of its delete", "[sync][rules]")
{
    // Taken with its file. The file was then added again, so the delete is
    // over for the file: it is back by its own create, not from the delete,
    // and does not file itself in the album again.
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(picture('a'));
    c.church.create(filed('1', 'a'));
    c.begin();
    c.church.remove({picture('a'), filed('1', 'a')});
    c.church.send();
    c.sync();
    c.laptop.create(picture('a'));
    c.laptop.send();
    const auto& view = c.sync();
    CHECK(view.shows(picture('a')));
    CHECK_FALSE(alive(view, filed('1', 'a')));
}

TEST_CASE("An entry kept by work brings back its file, whichever delete took it", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(picture('a'));
    c.church.create(filed('1', 'a'), {{"sort_order", 0}});
    c.begin();
    c.church.remove({album('1')});
    c.church.send();
    c.office.remove({picture('a'), filed('1', 'a')});
    c.office.send();

    SECTION("work neither deleter knew of")
    {
        c.laptop.write(filed('1', 'a'), "sort_order", 1);
        c.laptop.send();
        const auto& view = c.sync();
        CHECK(view.shows(filed('1', 'a')));
        CHECK(view.shows(picture('a')));
        CHECK(view.shows(album('1')));
    }
    SECTION("none")
    {
        const auto& view = c.sync();
        CHECK_FALSE(alive(view, filed('1', 'a')));
        CHECK_FALSE(alive(view, picture('a')));
    }
}

TEST_CASE("An entry worked on brings its file back from a delete made without knowing of the entry", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(picture('a'));
    c.begin();
    SECTION("another took the entry with the file, knowing of the filing")
    {
        c.laptop.create(filed('1', 'a'), {{"sort_order", 0}});
        c.laptop.send();
        c.office.take(c.laptop);
        c.office.remove({picture('a'), filed('1', 'a')});
        c.office.send();
        c.church.remove({picture('a')});
        c.church.send();
        c.laptop.write(filed('1', 'a'), "sort_order", 1);
        c.laptop.send();
        CHECK(c.sync().shows(picture('a')));
        CHECK(c.church.shows(filed('1', 'a')));
    }
    SECTION("no delete took the entry, and its file says nothing of a use")
    {
        FileChanges filing;
        filing.file = {"laptop", 1};
        filing.counter = 2;
        filing.seen = {{"church", 1}};
        filing.records[filed('1', 'a')].created = true;
        c.office.remove({picture('a')});
        c.office.send();
        auto state = c.office.state();
        CHECK_FALSE(alive(view_of(state), picture('a')));
        join(state, changes_of(filing));
        CHECK(view_of(state).shows(filed('1', 'a')));
    }
}

TEST_CASE("A file deleted by one who had all of its entry's work stays deleted, and hides the entry", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(picture('a'));
    c.church.create(filed('1', 'a'), {{"sort_order", 0}});
    c.begin();
    // The office's screen does not show the entry, so its delete leaves it out.
    c.office.remove({picture('a')});
    c.office.send();
    const auto& hidden = c.sync();
    CHECK(alive(hidden, filed('1', 'a')));
    CHECK_FALSE(hidden.shows(filed('1', 'a')));
    CHECK_FALSE(alive(hidden, picture('a')));

    // Someone adds the file again: the entry shows again.
    c.church.create(picture('a'));
    c.church.send();
    CHECK(c.sync().shows(filed('1', 'a')));
}

TEST_CASE("An entry brings its file back only once its create is here", "[sync][rules]")
{
    Church c;
    c.church.create(album('1'), {{"parent_id", nullptr}});
    c.church.create(picture('a'));
    c.begin();
    c.office.create(filed('1', 'a'), {{"sort_order", 0}});
    c.office.send();
    c.laptop.take(c.office);
    c.laptop.write(filed('1', 'a'), "sort_order", 1);
    c.laptop.send();
    c.church.remove({picture('a')});
    c.church.send();
    c.church.take(c.laptop);
    CHECK_FALSE(c.church.shows(picture('a')));
    const auto& view = c.sync();
    CHECK(view.shows(picture('a')));
    CHECK(view.shows(filed('1', 'a')));
}

TEST_CASE("A signage machine forgotten leaves its routes, and comes back by none", "[sync][rules]")
{
    const RecordId program{"signage_programs", uid('1')};
    const RecordId first{"signage_outputs", uid('1')};
    const RecordId second{"signage_outputs", uid('2')};
    const RecordId machine{"signage_machines", "machine-1"};
    const RecordId left{"signage_destinations", "machine-1/left"};
    const RecordId right{"signage_destinations", "machine-1/right"};
    const RecordId to_left{"signage_routes", program.key + "/machine-1/left"};
    const RecordId to_right{"signage_routes", program.key + "/machine-1/right"};
    const RecordId source{"signage_sources", program.key + "/machine-1/camera"};
    const RecordId send{"signage_sends", uid('1')};
    Church c;
    c.church.create(program);
    c.church.create(first, {{"program_id", program.key}});
    c.church.create(second, {{"program_id", program.key}});

    SECTION("forgotten")
    {
        c.church.create(machine, {{"name", "Lobby"}});
        c.church.create(left);
        c.church.create(right);
        c.church.create(to_left, {{"output_id", first.key}});
        c.church.create(source);
        c.church.create(send, {{"send", "sealed"}});
        c.begin();
        c.church.remove({machine, left, right, send});
        c.church.send();
        SECTION("while another routes to it")
        {
            c.laptop.write(to_left, "output_id", second.key);
            c.laptop.create(to_right, {{"output_id", first.key}});
            c.laptop.send();
            const auto& view = c.sync();
            for (const auto& id : {to_left, to_right, source}) {
                CHECK(view.shows(id));
            }
            for (const auto& id : {machine, left, right, send}) {
                CHECK_FALSE(alive(view, id));
            }
        }
        SECTION("while another writes down what it says")
        {
            c.laptop.write(machine, "name", "Lobby TV");
            c.laptop.send();
            const auto& view = c.sync();
            CHECK(view.shows(machine));
            CHECK(view.shows(to_left));
            CHECK_FALSE(alive(view, left));
        }
        SECTION("while another, who had all that was done in it, deletes the program")
        {
            c.office.remove({program});
            c.office.send();
            const auto& view = c.sync();
            for (const auto& id : {program, first, to_left, source}) {
                CHECK_FALSE(alive(view, id));
            }
        }
    }
    SECTION("never recorded")
    {
        c.begin();
        c.laptop.create(left);
        c.laptop.create(to_left, {{"output_id", first.key}});
        c.laptop.send();
        CHECK(c.sync().shows(left));
        CHECK(c.church.shows(to_left));
    }
}

TEST_CASE("A signage route is shown with both its program and its output", "[sync][rules]")
{
    const RecordId program{"signage_programs", uid('1')};
    const RecordId output{"signage_outputs", uid('1')};
    const RecordId route{"signage_routes", program.key + "/machine-1/left"};
    const RecordId of_none{"signage_routes", uid('9') + "/machine-1/left"};
    Church c;
    c.church.create(program);
    c.church.create(output, {{"program_id", program.key}});
    c.church.create(route, {{"output_id", output.key}});
    c.church.create(of_none, {{"output_id", output.key}});
    c.begin();
    CHECK(c.church.shows(route));
    CHECK(alive(c.church.view(), of_none));
    CHECK_FALSE(c.church.shows(of_none));
    c.church.write(route, "output_id", uid('9'));
    c.church.send();
    CHECK_FALSE(c.sync().shows(route));
    c.church.write(route, "output_id", output.key);
    c.church.send();
    CHECK(c.sync().shows(route));
    c.laptop.remove({output});
    c.laptop.send();
    const auto& view = c.sync();
    CHECK(view.shows(program));
    CHECK_FALSE(alive(view, route));
}

TEST_CASE("A record that cannot be without an owner waits for it to be written", "[sync][rules]")
{
    Church c;
    c.church.create(service('1'));
    c.church.create(row('1'), {{"data", playing({})}});
    c.begin();
    CHECK(alive(c.church.view(), row('1')));
    CHECK_FALSE(c.church.shows(row('1')));
    c.church.write(row('1'), "service_id", service('1').key);
    c.church.send();
    CHECK(c.sync().shows(row('1')));
}

// ---- What comes back by work done in it ------------------------------------------------

/// Three folders at the top, a document in the first.
static Church with_folders()
{
    Church c;
    for (const char f : {'1', '2', '3'}) {
        c.church.create(folder(f), {{"parent_id", nullptr}});
    }
    c.church.create(document('1'), {{"folder_id", folder('1').key}, {"name", "Sermon"}});
    c.begin();
    return c;
}

TEST_CASE("A document moved into two folders at once reads the one that is left", "[sync][rules]")
{
    auto c = with_folders();
    c.laptop.write(document('1'), "folder_id", folder('2').key);
    c.laptop.send();
    c.office.write(document('1'), "folder_id", folder('3').key);
    c.office.send();
    c.church.take(c.laptop);
    c.church.take(c.office);
    // Both left: the later move, the office's (of two as late, the greater id).
    CHECK(read(c.church, document('1'), "folder_id") == folder('3').key);

    c.office.remove({folder('3')});
    c.office.send();
    const auto& view = c.sync();
    CHECK(view.shows(document('1')));
    CHECK(read(c.church, document('1'), "folder_id") == folder('2').key);
    CHECK_FALSE(alive(view, folder('3')));
}

TEST_CASE("The top is always there to be moved to", "[sync][rules]")
{
    auto c = with_folders();
    c.laptop.write(document('1'), "folder_id", nullptr);
    c.laptop.send();
    c.office.write(document('1'), "folder_id", folder('3').key);
    c.office.send();
    c.office.remove({folder('3')});
    c.office.send();
    const auto& view = c.sync();
    CHECK(view.shows(document('1')));
    CHECK(read(c.church, document('1'), "folder_id") == nullptr);
}

TEST_CASE("A document deleted without knowing of another's move stays, and reads the later move", "[sync][rules]")
{
    auto c = with_folders();
    c.laptop.write(document('1'), "folder_id", folder('2').key);
    c.laptop.send();
    c.office.write(document('1'), "folder_id", folder('3').key);
    c.office.send();
    c.office.remove({document('1')});
    c.office.send();
    CHECK(c.sync().shows(document('1')));
    CHECK(read(c.church, document('1'), "folder_id") == folder('3').key);
}

TEST_CASE("Work on a document brings back the folder it was moved to", "[sync][rules]")
{
    auto c = with_folders();
    SECTION("deleted by one who knew it there")
    {
        c.church.write(document('1'), "folder_id", folder('2').key);
        c.church.send();
    }
    SECTION("and deleted before that by one who did not")
    {
        c.church.write(document('1'), "folder_id", folder('2').key);
        c.church.send();
        c.laptop.remove({folder('2')});
        c.laptop.send();
    }
    c.office.take(c.church);
    c.office.create(document('2'), {{"folder_id", folder('2').key}});
    c.office.send();
    c.office.remove({folder('2')});
    c.office.send();
    // Neither the move nor the delete had reached whoever renames it.
    Computer pi("pi");
    pi.take(c.church, 1);
    pi.write(document('1'), "name", "Sermon 2");
    pi.send();
    const auto& view = sync_all({&c.church, &c.laptop, &c.office, &pi});
    CHECK(view.shows(document('1')));
    CHECK(view.shows(folder('2')));
    // With what the same delete took.
    CHECK(view.shows(document('2')));

    // One who has all of it deletes the folder again.
    c.laptop.remove({folder('2')});
    c.laptop.send();
    const auto& gone = sync_all({&c.church, &c.laptop, &c.office, &pi});
    CHECK_FALSE(alive(gone, folder('2')));
    CHECK_FALSE(alive(gone, document('1')));
}

TEST_CASE("A folder is not kept by a document moved out of it at the same time", "[sync][rules]")
{
    auto c = with_folders();
    c.church.write(document('1'), "folder_id", folder('2').key);
    c.church.send();
    c.office.take(c.church);
    c.office.remove({folder('2')});
    c.office.send();
    Computer pi("pi");
    pi.take(c.church, 1);
    pi.write(document('1'), "name", "Sermon 2");
    pi.send();
    c.laptop.take(c.church);
    c.laptop.take(c.office);
    c.laptop.take(pi);
    REQUIRE(c.laptop.shows(folder('2')));

    SECTION("moved without knowing it was there")
    {
        pi.write(document('1'), "folder_id", folder('3').key);
        pi.send();
        const auto& view = sync_all({&c.church, &c.laptop, &c.office, &pi});
        CHECK_FALSE(alive(view, folder('2')));
        CHECK(read(c.church, document('1'), "folder_id") == folder('3').key);
    }
    SECTION("moved by one who saw it there, brought back")
    {
        c.laptop.write(document('1'), "folder_id", folder('3').key);
        c.laptop.send();
        CHECK_FALSE(c.laptop.shows(folder('2')));
        const auto& view = sync_all({&c.church, &c.laptop, &c.office, &pi});
        CHECK_FALSE(alive(view, folder('2')));
        CHECK(view.shows(document('1')));
    }
    SECTION("but by work done in it once it was back")
    {
        c.laptop.create(document('2'), {{"folder_id", folder('2').key}});
        c.laptop.send();
        pi.write(document('1'), "folder_id", folder('3').key);
        pi.send();
        const auto& view = sync_all({&c.church, &c.laptop, &c.office, &pi});
        CHECK(view.shows(folder('2')));
        CHECK(view.shows(document('2')));
    }
}

TEST_CASE("Of two folders a document was moved into and deleted with, the later move's comes back", "[sync][rules]")
{
    auto c = with_folders();
    c.laptop.write(document('1'), "folder_id", folder('2').key);
    c.laptop.send();
    c.office.write(document('1'), "folder_id", folder('3').key);
    c.office.send();
    c.laptop.remove({folder('2')});
    c.laptop.send();
    c.office.remove({folder('3')});
    c.office.send();
    c.church.write(document('1'), "name", "Sermon 2");
    c.church.send();
    const auto& view = c.sync();
    CHECK(view.shows(document('1')));
    CHECK(read(c.church, document('1'), "folder_id") == folder('3').key);
    CHECK(view.shows(folder('3')));
    CHECK_FALSE(alive(view, folder('2')));
}

TEST_CASE("The later move's folder comes back from one who deleted it knowing of the earlier move alone",
          "[sync][rules]")
{
    auto c = with_folders();
    c.laptop.write(document('1'), "folder_id", folder('2').key);
    c.laptop.send();
    c.office.write(document('1'), "folder_id", folder('3').key);
    c.office.send();
    c.church.take(c.laptop);
    c.church.remove({folder('3')});
    c.church.send();
    c.laptop.remove({folder('2')});
    c.laptop.send();
    c.office.remove({folder('3')});
    c.office.send();
    Computer pi("pi");
    pi.take(c.church, 1);
    pi.write(document('1'), "name", "Sermon 2");
    pi.send();
    const auto& view = sync_all({&c.church, &c.laptop, &c.office, &pi});
    CHECK(view.shows(document('1')));
    CHECK(view.shows(folder('3')));
    CHECK_FALSE(alive(view, folder('2')));
}

TEST_CASE("A folder deleted with a document moved into another at once stays deleted", "[sync][rules]")
{
    auto c = with_folders();
    c.laptop.write(document('1'), "folder_id", folder('2').key);
    c.laptop.send();
    c.office.write(document('1'), "folder_id", folder('3').key);
    c.office.send();
    Computer pi("pi");
    pi.take(c.church);
    c.church.take(c.laptop);
    c.church.take(c.office);
    c.church.remove({folder('3')});
    c.church.send();
    pi.write(document('1'), "name", "Sermon 2");
    pi.send();
    const auto& view = sync_all({&c.church, &c.laptop, &c.office, &pi});
    CHECK(view.shows(document('1')));
    CHECK(read(c.church, document('1'), "folder_id") == folder('2').key);
    CHECK_FALSE(alive(view, folder('3')));
}

TEST_CASE("A document brings its folder back from no delete made without knowing of its move there", "[sync][rules]")
{
    auto c = with_folders();
    Computer pi("pi");
    pi.take(c.church);
    pi.write(document('1'), "name", "Sermon 2");
    pi.send();
    // All of it, then a delete of ``going`` that leaves out what was in it: no
    // computer makes one, but it tells the deletes before it apart.
    const auto after_folder_alone = [&](const FileId& file, const sync::FileCounts& seen, const RecordId& going) {
        sync_all({&c.church, &c.laptop, &c.office, &pi});
        FileChanges last;
        last.file = file;
        last.counter = c.church.state().greatest_counter + 1;
        last.seen = seen;
        last.deleted.emplace();
        last.deleted->first = file;
        last.deleted->seen = seen;
        last.deleted->records[going];
        auto state = c.church.state();
        join(state, changes_of(last));
        return view_of(state);
    };
    SECTION("moved there, away, and there again")
    {
        c.church.write(document('1'), "folder_id", folder('2').key);
        c.church.send();
        c.office.take(c.church);
        c.office.remove({folder('2')});
        c.office.send();
        c.church.write(document('1'), "folder_id", nullptr);
        c.church.send();
        c.church.write(document('1'), "folder_id", folder('2').key);
        c.church.send();
        // The laptop knew of that.
        c.laptop.take(c.church);
        c.laptop.remove({document('1')});
        c.laptop.send();
        const auto view = after_folder_alone({"laptop", 2}, {{"church", 4}}, folder('2'));
        CHECK(view.rescued.at({"office", 1}) == std::set<RecordId>{document('1')});
        CHECK_FALSE(alive(view, folder('2')));
    }
    SECTION("the later of two moves at once")
    {
        c.laptop.write(document('1'), "folder_id", folder('2').key);
        c.laptop.send();
        c.office.write(document('1'), "folder_id", folder('3').key);
        c.office.send();
        c.laptop.remove({folder('2'), folder('3')});
        c.laptop.send();
        c.office.remove({document('1')});
        c.office.send();
        const auto view = after_folder_alone({"office", 3}, {{"church", 1}}, folder('3'));
        CHECK(view.rescued.at({"laptop", 2}) == std::set<RecordId>{document('1')});
        CHECK_FALSE(alive(view, folder('3')));
    }
}

TEST_CASE("A folder kept by work in a circle's folder is not kept from one who knew of it", "[sync][rules]")
{
    // 1 and 2 are moved into each other, and 1 is shown at the top.
    Church c;
    c.church.create(folder('1'), {{"parent_id", nullptr}});
    c.church.create(folder('2'), {{"parent_id", nullptr}});
    c.church.create(document('1'), {{"folder_id", folder('1').key}, {"name", "Sermon"}});
    c.begin();
    c.church.write(folder('1'), "parent_id", folder('2').key);
    c.church.send();
    c.laptop.write(folder('2'), "parent_id", folder('1').key);
    c.laptop.send();
    c.sync();
    // All of it deleted, while the document is worked on: it all comes back.
    c.office.remove({folder('1')});
    c.office.send();
    c.church.write(document('1'), "name", "Sermon 2");
    c.church.send();
    REQUIRE(c.sync().shows(folder('2')));
    // 2 deleted then, by someone who had seen 1 moved into it: 1 stays.
    c.laptop.remove({folder('2')});
    c.laptop.send();
    const auto& view = c.sync();
    CHECK(alive(view, folder('1')));
    CHECK_FALSE(alive(view, folder('2')));
    // Shown at the top again, with that written down.
    c.laptop.write_cut(folder('1'));
    c.laptop.send();
    CHECK(c.sync().shows(document('1')));
    CHECK_FALSE(alive(c.church.view(), folder('2')));
}

TEST_CASE("A record that is back only as another names it brings no owner back", "[sync][rules]")
{
    Church c;
    c.church.create(service('1'));
    c.church.create(service('2'));

    SECTION("named by a row moved to another service")
    {
        c.church.create(row('2'), {{"service_id", service('1').key}, {"data", playing({})}});
        c.church.create(row('1'), {{"service_id", service('1').key}, {"data", playing({row('2')})}});
        c.begin();
        c.church.remove({service('1')});
        c.church.send();
        c.laptop.write(row('1'), "service_id", service('2').key);
        c.laptop.send();
        const auto& view = c.sync();
        CHECK(view.shows(row('1')));
        CHECK_FALSE(alive(view, service('1')));
        // Alive, with no service to be shown in.
        CHECK(alive(view, row('2')));
        CHECK_FALSE(view.shows(row('2')));
        CHECK(read_json(c.church, row('1'), "data") == json{{"text", "Welcome"}});
    }
    SECTION("named across services")
    {
        c.church.create(row('2'), {{"service_id", service('2').key}, {"data", playing({})}});
        c.church.create(row('1'), {{"service_id", service('1').key}, {"data", playing({row('2')})}});
        c.begin();
        c.church.remove({service('1'), service('2')});
        c.church.send();
        c.laptop.write(row('1'), "data", playing({row('2')}, "Welcome all"));
        c.laptop.send();
        const auto& view = c.sync();
        CHECK(view.shows(service('1')));
        CHECK(view.shows(row('1')));
        CHECK(alive(view, row('2')));
        CHECK_FALSE(alive(view, service('2')));
    }
}

// ---- A delete in several files --------------------------------------------------------------

TEST_CASE("A delete in two files deletes nothing until both are here", "[sync][rules]")
{
    auto c = with_folders();
    c.church.create(document('2'), {{"folder_id", folder('1').key}});
    c.church.create(document('3'), {{"folder_id", folder('1').key}});
    c.begin();
    c.church.remove({folder('1')});
    c.church.send(true);
    const auto files = c.church.sent().back();
    REQUIRE(files.size() == 2);

    auto state = c.laptop.state();
    join(state, changes_of(files.back()));
    CHECK(view_of(state) == view_of(c.laptop.state()));
    join(state, changes_of(files.front()));
    CHECK_FALSE(view_of(state).shows(folder('1')));

    SECTION("a document edited: all of it comes back")
    {
        c.laptop.write(document('3'), "name", "Sermon 3");
        c.laptop.send();
        const auto& view = c.sync();
        CHECK(view.shows(folder('1')));
        for (const char d : {'1', '2', '3'}) {
            CHECK(view.shows(document(d)));
        }
    }
    SECTION("a document moved out: only that")
    {
        c.laptop.write(document('3'), "folder_id", folder('2').key);
        c.laptop.send();
        const auto& view = c.sync();
        CHECK_FALSE(alive(view, folder('1')));
        CHECK_FALSE(alive(view, document('1')));
        CHECK(view.shows(document('3')));
    }
}

TEST_CASE("Taking a folder out of another keeps that from a delete made without knowing of it", "[sync][rules]")
{
    Church c;
    c.church.create(folder('1'), {{"parent_id", nullptr}});
    c.church.create(folder('2'), {{"parent_id", folder('1').key}});
    c.church.create(document('1'), {{"folder_id", folder('2').key}});
    c.church.create(document('2'), {{"folder_id", folder('1').key}});
    c.begin();
    c.church.remove({folder('2')});
    c.church.send(true);
    c.laptop.remove({folder('1')});
    c.laptop.send();
    const auto& view = c.sync();
    CHECK(view.shows(folder('1')));
    CHECK(view.shows(document('2')));
    CHECK_FALSE(alive(view, folder('2')));
    CHECK_FALSE(alive(view, document('1')));
}

// ---- Folders in a circle ---------------------------------------------------------------------

TEST_CASE("Two folders moved into each other are cut at the smaller uid, until the circle opens", "[sync][rules]")
{
    Church c;
    c.church.create(folder('1'), {{"parent_id", nullptr}});
    c.church.create(folder('2'), {{"parent_id", nullptr}});
    c.church.create(document('1'), {{"folder_id", folder('1').key}});
    c.church.create(document('2'), {{"folder_id", folder('2').key}});
    c.begin();
    c.church.write(folder('1'), "parent_id", folder('2').key);
    c.church.send();
    c.laptop.write(folder('2'), "parent_id", folder('1').key);
    c.laptop.send();
    const auto& circle = c.sync();
    CHECK(circle.records.at(folder('1')).owners.at("parent_id") == std::nullopt);
    CHECK(circle.records.at(folder('1')).cut_from == folder('2').key);
    CHECK(circle.records.at(folder('2')).owners.at("parent_id") == folder('1').key);
    CHECK(circle.records.at(folder('2')).cut_from == std::nullopt);
    CHECK(circle.shows(document('1')));
    CHECK(circle.shows(document('2')));

    SECTION("the other folder moved to the top")
    {
        c.church.write(folder('2'), "parent_id", nullptr);
        c.church.send();
        CHECK(c.sync().records.at(folder('1')).owners.at("parent_id") == folder('2').key);
    }
    SECTION("moved to the top with the cut written down, which is no work on the folder cut")
    {
        c.church.write(folder('2'), "parent_id", nullptr);
        c.church.write_cut(folder('1'));
        c.church.send();
        CHECK(c.church.view().records.at(folder('1')).cut_from == std::nullopt);
        c.office.remove({folder('1')});
        c.office.send();
        const auto& view = c.sync();
        CHECK_FALSE(alive(view, folder('1')));
        CHECK_FALSE(alive(view, document('1')));
        CHECK(view.shows(folder('2')));
        CHECK(view.shows(document('2')));
    }
    SECTION("the other folder deleted: the one at the top is not in it")
    {
        c.church.remove({folder('2')});
        c.church.write_cut(folder('1'));
        c.church.send();
        const auto& view = c.sync();
        CHECK(view.shows(folder('1')));
        CHECK(view.shows(document('1')));
        CHECK_FALSE(alive(view, folder('2')));
        CHECK_FALSE(alive(view, document('2')));
    }
}

TEST_CASE("A circle of three folders is made by the third move", "[sync][rules]")
{
    Church c;
    for (const char f : {'1', '2', '3'}) {
        c.church.create(folder(f), {{"parent_id", nullptr}});
    }
    c.begin();
    c.church.write(folder('1'), "parent_id", folder('2').key);
    c.church.send();
    c.laptop.write(folder('2'), "parent_id", folder('3').key);
    c.laptop.send();
    c.office.write(folder('3'), "parent_id", folder('1').key);
    c.office.send();
    c.church.take(c.laptop);
    CHECK(c.church.view().records.at(folder('1')).owners.at("parent_id") == folder('2').key);
    CHECK(c.church.view().records.at(folder('3')).owners.at("parent_id") == std::nullopt);
    const auto& view = c.sync();
    CHECK(view.records.at(folder('1')).cut_from == folder('2').key);
    CHECK(view.records.at(folder('2')).owners.at("parent_id") == folder('3').key);
    CHECK(view.records.at(folder('3')).owners.at("parent_id") == folder('1').key);
    CHECK(view.shows(folder('2')));
}

// ---- What a record reads ------------------------------------------------------------------------

TEST_CASE("Nothing shows of a record until its create is here", "[sync][rules]")
{
    Church c;
    c.church.create(service('1'));
    c.church.create(row('1'), {{"service_id", service('1').key}, {"data", playing({})}, {"item_type", "text"}});
    c.church.send();
    c.laptop.take(c.church);
    c.laptop.write(row('1'), "data", playing({}, "Hope"));
    c.laptop.send();
    c.office.take(c.laptop);
    CHECK_FALSE(alive(c.office.view(), row('1')));
    CHECK_FALSE(c.office.shows(service('1')));
    CHECK(c.sync().shows(row('1')));
    CHECK(read_json(c.office, row('1'), "data").at("text") == "Hope");
    CHECK(read(c.office, row('1'), "item_type") == "text");
}

TEST_CASE("A name of what is not here reads as none, and is read once it is", "[sync][rules]")
{
    Church c;
    c.church.create(profile('1'), {{"data", themes({})}});
    c.begin();
    c.laptop.create(song('1'));
    c.laptop.send();
    c.office.take(c.laptop);
    c.office.write(profile('1'), "data", themes({song('1')}));
    c.office.send();
    c.church.take(c.office);
    CHECK(read_json(c.church, profile('1'), "data") == json::parse(themes({}).get<std::string>()));
    c.church.take(c.laptop);
    CHECK(read(c.church, profile('1'), "data") == themes({song('1')}));
}

TEST_CASE("A row's actions play the rows shown of those they name", "[sync][rules]")
{
    Church c;
    c.church.create(service('1'));
    for (const char r : {'2', '3'}) {
        c.church.create(row(r), {{"service_id", service('1').key}, {"data", playing({})}});
    }
    c.church.create(row('1'), {{"service_id", service('1').key}, {"data", playing({row('2'), row('3')})}});
    c.begin();
    c.church.remove({row('2')});
    c.church.send();
    c.laptop.write(row('1'), "data", playing({row('2'), row('3')}, "Welcome all"));
    c.laptop.send();
    CHECK_FALSE(c.sync().shows(row('2')));
    CHECK(read(c.church, row('1'), "data") == playing({row('3')}, "Welcome all"));

    // With none of them left it has no actions, as one that never did.
    c.church.remove({row('3')});
    c.church.send();
    c.sync();
    CHECK(read(c.church, row('1'), "data") == playing({}, "Welcome all"));
    CHECK(c.church.state().values.at(row('1')).fields.at("data").value
          == playing({row('2'), row('3')}, "Welcome all"));
}

TEST_CASE("References in JSON are read by how they are kept", "[sync][rules]")
{
    const auto none = [](const RecordId&) { return false; };
    const auto all = [](const RecordId&) { return true; };
    const RecordId active{"app_settings", "active_profile_id"};
    const json named = json(profile('1').key).dump();
    CHECK(sync::without_names(active, "value", named, none) == "null");
    CHECK(sync::without_names(active, "value", named, all) == named);
    CHECK(sync::without_names({"app_settings", "songs_sort"}, "value", named, none) == named);
    CHECK(sync::without_names(active, "other", named, none) == named);

    // An action that names no record stays.
    const json plays{{"play", row('2').key}};
    const json clears{{"clear", "main"}};
    CHECK(sync::without_names(row('1'), "data", json{{"actions", json::array({plays, clears})}}.dump(), none)
          == json{{"actions", json::array({clears})}}.dump());
    // Themes for no song are an object still.
    CHECK(sync::without_names(profile('1'), "data", themes({song('1')}), none) == themes({}));

    // What holds no reference is as it was written, to the byte.
    const json spaced = "{ \"text\" : \"Welcome\" }";
    CHECK(sync::without_names(row('1'), "data", spaced, none) == spaced);
    for (const json& odd : {json("not JSON"), json("[1, 2]"), json(std::string(300, '[')), json(7), json(nullptr)}) {
        CHECK(sync::without_names(row('1'), "data", odd, none) == odd);
        CHECK(sync::without_names(profile('1'), "data", odd, none) == odd);
    }
}

TEST_CASE("Words added and removed at once are neither lost nor kept too long", "[sync][rules]")
{
    const auto topics = [](const Computer& computer) { return read_json(computer, song('1'), "topics"); };
    Church c;
    c.church.create(song('1'));
    c.church.add_words(song('1'), "topics", {"a", "b"});
    c.church.order_words(song('1'), "topics", {"a", "b"});
    c.begin();

    SECTION("removed by one who knew of one add of two")
    {
        c.church.add_words(song('1'), "topics", {"x"});
        c.church.send();
        c.laptop.take(c.church);
        c.laptop.remove_words(song('1'), "topics", {"x"});
        c.laptop.send();
        CHECK(topics(c.laptop) == json{"a", "b"});
        c.office.add_words(song('1'), "topics", {"x"});
        c.office.send();
        c.sync();
        CHECK(topics(c.church) == json{"a", "b", "x"});
    }
    SECTION("reordered while one is removed")
    {
        c.church.remove_words(song('1'), "topics", {"a"});
        c.church.send();
        c.laptop.order_words(song('1'), "topics", {"b", "a"});
        c.laptop.send();
        CHECK(topics(c.laptop) == json{"b", "a"});
        c.sync();
        CHECK(topics(c.church) == json::array({"b"}));
    }
    SECTION("each adding one")
    {
        for (auto* computer : {&c.church, &c.laptop, &c.office}) {
            const std::string word = computer == &c.church ? "z" : computer == &c.laptop ? "y" : "x";
            computer->add_words(song('1'), "topics", {word});
            computer->order_words(song('1'), "topics", {word, "b", "a"});
            computer->send();
        }
        c.sync();
        CHECK(topics(c.church) == json{"a", "b", "x", "y", "z"});
    }
    SECTION("all removed")
    {
        c.church.remove_words(song('1'), "topics", {"a", "b"});
        c.church.send();
        CHECK(topics(c.church) == json::array());
    }
    CHECK(sync::read_field(c.church.state(), c.church.view(), song('1'), "tags") == std::nullopt);
}

TEST_CASE("Words are in the order last written only when it lists them all, each once", "[sync][rules]")
{
    const auto read = [](const std::vector<std::string>& order) {
        sync::WordList list;
        list.words["a"].added["church"] = 1;
        list.words["b"].added["church"] = 1;
        list.words["gone"] = {.added = {{"church", 1}}, .removed = {{"church", 1}}};
        list.order = sync::WordOrder{order, {}};
        return sync::read_words(list);
    };
    using Words = std::vector<std::string>;
    CHECK(read({"b", "a"}) == Words{"b", "a"});
    CHECK(read({"b"}) == Words{"a", "b"});
    CHECK(read({"b", "b"}) == Words{"a", "b"});
    CHECK(read({"b", "a", "a"}) == Words{"a", "b"});
    CHECK(read({"b", "a", "gone"}) == Words{"a", "b"});
    CHECK(read({}) == Words{"a", "b"});
    CHECK(sync::words_in(R"(["b", "a", "b", 5, "a"])") == Words{"b", "a"});
}

TEST_CASE("Very many words are read in one pass", "[sync][rules]")
{
    // Looked through for each word, a list this long takes many minutes.
    constexpr int k_words = 400000;
    auto listed = json::array();
    sync::WordList list;
    list.order.emplace();
    for (int i = 0; i < k_words; ++i) {
        listed.push_back(std::to_string(i));
        list.words[std::to_string(i)].added["church"] = 1;
        list.order->words.push_back(std::to_string(k_words - 1 - i));
    }
    const auto start = std::chrono::steady_clock::now();
    CHECK(sync::words_in(listed.dump()).size() == k_words);
    CHECK((sync::read_words(list) == list.order->words));
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::minutes(1));
}

TEST_CASE("A record whose values were not read is judged, and not read", "[sync][rules]")
{
    Church c;
    c.church.create(document('1'), {{"name", "Sermon"}, {"folder_id", nullptr}});
    c.church.send();
    auto state = c.church.state();
    state.values.clear();
    const auto view = view_of(state);
    CHECK(view == c.church.view());
    CHECK(sync::read_field(state, view, document('1'), "folder_id") == json(nullptr));
    CHECK_THROWS_AS(sync::read_field(state, view, document('1'), "name"), std::logic_error);
}

TEST_CASE("A Send deleted holds nothing, in whatever order that comes", "[sync][rules]")
{
    const RecordId send{"signage_sends", uid('1')};
    Church c;
    c.church.create(send, {{"send", "sealed"}, {"edition", "{}"}});
    c.church.create(song('1'), {{"title", "Hope"}});
    c.church.send();
    c.laptop.take(c.church);
    c.laptop.remove({send, song('1')});
    c.laptop.send(true);
    CHECK(c.laptop.state().values.at(send) == sync::RecordValues{});
    // Any other record keeps what it held, for it may come back.
    CHECK(read(c.laptop, song('1'), "title") == "Hope");

    // A delete half here takes nothing.
    auto state = c.church.state();
    for (const auto& file : c.laptop.sent().front()) {
        CHECK_FALSE(state.values.at(send).fields.empty());
        join(state, changes_of(file));
        drop_values_past_rescue(state);
    }
    CHECK(state == c.laptop.state());

    // The Send after its delete.
    ReplicatedState late;
    for (const auto* files : {&c.laptop.sent().front(), &c.church.sent().front()}) {
        for (const auto& file : *files) {
            join(late, changes_of(file));
            drop_values_past_rescue(late);
        }
    }
    CHECK(late == state);
}

TEST_CASE("A Send deleted is not shown, whatever else is said of it", "[sync][rules]")
{
    const RecordId send{"signage_sends", uid('1')};
    const RecordId named_by{"services", uid('2')};
    const auto file = [](const std::string& machine, std::int64_t sequence, std::int64_t counter,
                         sync::FileCounts seen = {}) {
        FileChanges out;
        out.file = {machine, sequence};
        out.last = sequence;
        out.counter = counter;
        out.seen = std::move(seen);
        return out;
    };
    const auto creates = [&](FileChanges& in, const std::string& edition) {
        in.records[send].created = true;
        in.records[send].fields["edition"].value = edition;
    };
    std::vector<FileChanges> files;
    creates(files.emplace_back(file("church", 1, 1)), "first");
    files.back().records[named_by].created = true;
    // In two parts, the Send in the second.
    for (const int part : {1, 2}) {
        auto& deletes = files.emplace_back(file("church", 1 + part, 1 + part));
        deletes.last = 3;
        deletes.deleted.emplace();
        deletes.deleted->first = {"church", 2};
        deletes.deleted->part = part;
        deletes.deleted->parts = 2;
    }
    files[1].deleted->records[named_by].names = {send};
    files[2].deleted->records[send];

    SECTION("a create by one who saw the delete")
    {
        creates(files.emplace_back(file("laptop", 1, 4, {{"church", 3}})), "again");
    }
    SECTION("a create that says less, by one who saw the delete")
    {
        files.emplace_back(file("laptop", 1, 4, {{"church", 3}})).records[send].created = true;
    }
    SECTION("a create and a use by those who did not")
    {
        creates(files.emplace_back(file("laptop", 1, 9)), "another");
        files.emplace_back(file("office", 1, 8, {{"church", 1}})).records[send].touched = true;
    }
    SECTION("an edit of what the delete says named it")
    {
        files.emplace_back(file("laptop", 1, 9, {{"church", 1}})).records[named_by].fields["name"].value = "Lobby";
    }

    // In every order each computer's files may come in, and however many are
    // folded in before what is past rescue is dropped.
    std::vector<std::size_t> order(files.size());
    std::ranges::generate(order, [n = std::size_t{0}]() mutable { return n++; });
    std::optional<ReplicatedState> first;
    int orders = 0;
    do {
        std::map<std::string, std::int64_t> here;
        if (!std::ranges::all_of(order, [&](std::size_t at) {
                const auto& [machine, sequence] = files[at].file;
                return ++here[machine] == sequence;
            })) {
            continue;
        }
        ++orders;
        for (unsigned batches = 0; batches < 1U << files.size(); ++batches) {
            ReplicatedState state;
            for (std::size_t i = 0; i < order.size(); ++i) {
                join(state, changes_of(files[order[i]]));
                if (i + 1 == order.size() || (batches >> i & 1U) != 0) {
                    drop_values_past_rescue(state);
                }
            }
            const auto view = view_of(state);
            REQUIRE_FALSE(alive(view, send));
            REQUIRE_FALSE(view.shows(send));
            REQUIRE(state.values.at(send) == sync::RecordValues{});
            REQUIRE(PlainRules(state).view() == view);
            REQUIRE(state == first.value_or(state));
            first = std::move(state);
        }
    } while (std::ranges::next_permutation(order).found);
    CHECK(orders > 1);
}

// ---- Random histories -------------------------------------------------------------------------------

TEST_CASE("On random histories the rules answer as they are stated", "[sync][rules]")
{
    std::map<int, int> decided;
    int hidden = 0;
    int cut = 0;
    int crossed = 0;
    const auto check = [&](const ReplicatedState& state, const StateView& view) {
        const PlainRules plain(state);
        REQUIRE(plain.view() == view);
        for (const auto& [item, times] : plain.decided) {
            decided[item] += times;
        }
        for (const auto& [id, record] : view.records) {
            hidden += record.alive && !record.shown ? 1 : 0;
            cut += record.cut_from ? 1 : 0;
            for (const auto& [field, writes] : state.records.at(id).owners) {
                crossed += kept_owner_writes(state, state.records.at(id), field).size() > 1 ? 1 : 0;
            }
        }
    };
    for (unsigned seed = 0; seed < 60; ++seed) {
        CAPTURE(seed);
        const auto sent = test::random_history(
            seed, 60, [&](const Computer& computer) { check(computer.state(), computer.view()); });
        // And as a computer holds them that gets them in another order.
        test::Dice dice(seed);
        ReplicatedState state;
        test::in_mixed_order(sent, dice, [&](const std::vector<FileChanges>& files) {
            for (const auto& file : files) {
                join(state, changes_of(file));
                drop_values_past_rescue(state);
            }
            check(state, view_of(state));
        });
    }
    // The histories come by all of it.
    for (const int item : {1, 2, 3, 4, 5}) {
        INFO("rule " << item);
        CHECK(decided[item] > 0);
    }
    CHECK(hidden > 0);
    CHECK(cut > 0);
    CHECK(crossed > 0);
}

TEST_CASE("Hidden entries are put back in a list as if each were looked for from its start", "[sync][rules]")
{
    const RecordId row{"service_items", uid('9')};
    const auto entry_of = [](std::size_t n) {
        return n < 3 ? json{{"play", uid(static_cast<char>('1' + n))}} : json{{"clear", n == 3 ? "main" : "stage"}};
    };
    const auto is_back = [](const RecordId& id) { return id.key != uid('1'); };
    test::Dice dice(1);
    std::size_t put_back = 0;
    for (int round = 0; round < 2000; ++round) {
        json now = json::array();
        json old = json::array();
        for (auto* list : {&now, &old}) {
            for (auto n = dice.below(9); n > 0; --n) {
                list->push_back(entry_of(dice.below(5)));
            }
        }
        const auto given = json{{"actions", now}}.dump();
        const auto from = json{{"actions", old}}.dump();
        CAPTURE(given, from);

        auto expected = now;
        std::ptrdiff_t next = 0;
        std::map<json, std::ptrdiff_t> met;
        for (const auto& entry : old) {
            auto at = expected.begin();
            for (auto passed = met[entry]++; at != expected.end() && (*at != entry || passed-- > 0); ++at) {
            }
            if (at != expected.end()) {
                next = at - expected.begin() + 1;
            } else if (entry.contains("play") && is_back({"service_items", entry.at("play").get<std::string>()})) {
                expected.insert(expected.begin() + next++, entry);
                ++put_back;
            }
        }
        const auto out = sync::with_names(row, "data", given, from, is_back);
        CHECK(json::parse(out.get<std::string>()).at("actions") == expected);
    }
    CHECK(put_back > 0);
}
