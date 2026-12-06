// The arrival-order test's own parts (sync_order.hpp): the scripts it feeds
// fresh computers, and how it compares their libraries.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "sync_order.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <variant>
#include <vector>

namespace {

namespace order = seventhslide::test::order;
using seventhslide::sync::SnapshotName;

/// Made-up files of three computers, two snapshots written while they were
/// made and the final one: names and labels only, all a script is made of.
order::Archive made_up_archive()
{
    order::Archive archive;
    const std::map<std::string, std::int64_t> last = {{"a", 5}, {"b", 4}, {"c", 6}};
    for (const auto& [machine, files] : last) {
        for (std::int64_t n = 1; n <= files; ++n) {
            archive.files[{machine, n}] = {};
        }
    }
    const auto snapshot = [&](const std::string& machine, std::map<std::string, std::int64_t> files, bool mid) {
        std::int64_t total = 0;
        for (const auto& [m, n] : files) {
            total += n;
        }
        archive.snapshots.push_back({{machine, total}, "", {}, std::move(files), mid, !mid});
    };
    snapshot("a", {{"a", 2}, {"b", 1}, {"c", 2}}, true);
    snapshot("b", {{"a", 3}, {"b", 2}, {"c", 4}}, true);
    snapshot("c", last, false);
    return archive;
}

/// ``script`` made for holder ``h`` from draw ``seed``.
order::Script script_of(const order::Archive& archive, unsigned seed, int h)
{
    std::seed_seq seq{seed, static_cast<unsigned>(h)};
    std::mt19937 rng(seq);
    return order::make_script(archive, order::holder_kind(h), rng);
}

/// The first key of ``table`` that ``state`` holds in ``aspect``.
std::string first_key(const order::LibraryState& state, order::Aspect aspect, const std::string& table)
{
    const auto it = std::ranges::find_if(state.values, [&](const auto& e) {
        return e.first.aspect == aspect && e.first.table == table;
    });
    return it != state.values.end() ? it->first.key : std::string();
}

/// A holder of ``archive``'s files of ``library``, all at once, then changed
/// by ``change``: what it holds.
order::LibraryState fed(const order::Archive& archive, std::string_view library,
                        const std::function<void(seventhslide::db::Database&)>& change = {})
{
    order::Holder holder("holder");
    order::Script script;
    script.arrivals.emplace_back(order::Sync{false});
    (void)order::run_script(holder, archive, script, library);
    if (change) {
        change(holder.db);
    }
    return order::state_of(holder.db);
}

}  // namespace

TEST_CASE("A replay script brings every change file once, and a snapshot only when it is newer than the store's",
          "[sync]")
{
    const auto archive = made_up_archive();
    const auto& mid = archive.snapshots[1];
    const auto& final = archive.snapshots[2];
    // A store takes only a snapshot newer than all it has.
    CHECK(order::stores({}, mid.name));
    CHECK(order::stores({archive.snapshots[0].name}, mid.name));
    CHECK_FALSE(order::stores({final.name}, mid.name));
    CHECK_FALSE(order::stores({mid.name}, mid.name));

    int older_brought = 0;  // snapshots a script brings that a store passes over
    for (unsigned seed = 0; seed < 200; ++seed) {
        for (int h = 0; h < 8; ++h) {
            CAPTURE(seed, h);
            const auto script = script_of(archive, seed, h);
            CHECK(script == script_of(archive, seed, h));
            REQUIRE(!script.arrivals.empty());
            CHECK(std::holds_alternative<order::Sync>(script.arrivals.back()));

            const auto* join = script.join ? archive.snapshot(*script.join) : nullptr;
            CHECK((join != nullptr) == script.join.has_value());
            std::map<order::FileName, int> brought;
            int files_brought = 0;
            std::vector<SnapshotName> there;
            if (script.join) {
                there.push_back(*script.join);
            }
            for (const auto& a : script.arrivals) {
                if (const auto* f = std::get_if<order::FileName>(&a)) {
                    ++brought[*f];
                    ++files_brought;
                } else if (const auto* name = std::get_if<SnapshotName>(&a)) {
                    CHECK(archive.snapshot(*name) != nullptr);
                    if (order::stores(there, *name)) {
                        there.push_back(*name);
                    } else {
                        ++older_brought;
                    }
                }
            }
            for (const auto& [name, file] : archive.files) {
                CAPTURE(name.machine, name.sequence);
                CHECK(brought[name] <= 1);
                if (join == nullptr || !order::holds(*join, name)) {
                    CHECK(brought[name] == 1);
                }
            }

            switch (order::holder_kind(h)) {
            case order::HolderKind::AtOnce:
                CHECK_FALSE(script.join);
                CHECK(script.arrivals.size() == archive.files.size() + 1);
                break;
            case order::HolderKind::MidSnapshot:
                CHECK(script.join == mid.name);
                break;
            case order::HolderKind::JoinsFinal:
                CHECK(script.join == final.name);
                CHECK(files_brought == 0);
                break;
            case order::HolderKind::CatchUp: {
                // Every file but the machine's from ``from`` on, cut by syncs
                // that may not catch up; the snapshot holding ``from``; a
                // sync that may; the rest.
                REQUIRE(script.catch_up);
                const auto& plan = *script.catch_up;
                const auto* s = archive.snapshot(plan.snapshot);
                REQUIRE(s != nullptr);
                CHECK(s->mid_history);
                CHECK_FALSE(script.join);
                CHECK(plan.from >= 1);
                CHECK(order::holds(*s, {plan.machine, plan.from}));
                const auto at = std::ranges::find(script.arrivals, order::Arrival(plan.snapshot));
                REQUIRE(at != script.arrivals.end());
                REQUIRE(at != script.arrivals.begin());
                REQUIRE(std::next(at) != script.arrivals.end());
                CHECK(*std::prev(at) == order::Arrival(order::Sync{false}));
                CHECK(*std::next(at) == order::Arrival(order::Sync{true}));
                for (auto it = script.arrivals.begin(); it != script.arrivals.end(); ++it) {
                    const auto* f = std::get_if<order::FileName>(&*it);
                    const bool later = f != nullptr && f->machine == plan.machine && f->sequence >= plan.from;
                    if (it < at) {
                        CHECK_FALSE(later);
                        CHECK(*it != order::Arrival(order::Sync{true}));
                    } else if (f != nullptr) {
                        CHECK(later);
                    }
                }
                break;
            }
            default:
                break;
            }
        }
    }
    CHECK(older_brought > 0);
}

TEST_CASE("Two libraries are compared by what differs, and where", "[sync]")
{
    using order::Aspect;
    using order::Difference;
    // A computer writes two change files: a song, a Bible with its verses
    // and a service naming them; then the song again.
    order::Holder writer("writer");
    writer.engine.set_holds_only(false);
    auto& db = writer.db;
    db.exec("INSERT INTO songs (title, lyrics) VALUES ('Amazing Grace', '[V1]\nline')");
    db.exec("INSERT INTO bibles (id, name) VALUES (1, 'King James')");
    db.exec("INSERT INTO verses (bible_id, book, chapter, verse_num, text) VALUES (1, 'John', 3, 16, 'For God')");
    db.exec("INSERT INTO services (id, name) VALUES (1, 'Sabbath')");
    db.exec(R"(INSERT INTO service_items (service_id, order_num, item_type, data, song_id)
               VALUES (1, 0, 'bible', '{"bible_id":1}', 1))");
    writer.engine.share_everything();
    REQUIRE(writer.engine.sync().changes_sent > 0);
    db.exec("UPDATE songs SET title = 'Grace'");
    REQUIRE(writer.engine.sync().changes_sent == 1);
    order::Archive archive;
    archive.harvest(writer.store);
    REQUIRE(archive.files.size() == 2);
    const auto library = seventhslide::db::library_uid(db);

    // Two holders fed the same files hold the same.
    const auto one = fed(archive, library);
    const auto song = first_key(one, Aspect::Document, "songs");
    const auto bible = first_key(one, Aspect::Document, "bibles");
    REQUIRE(!song.empty());
    REQUIRE(!bible.empty());
    CHECK(order::compare(one, fed(archive, library)).empty());

    // The last file not there: what was applied, and the song.
    auto fewer = archive;
    fewer.files.erase(std::prev(fewer.files.end()));
    const auto short_of = fed(fewer, library);
    CHECK(order::compare(one, short_of)
          == std::vector<Difference>{{Aspect::Applied, "-", "writer"},
                                     {Aspect::Document, "songs", song},
                                     {Aspect::Counter, "-", "-"}});
    // A row changed and not synced: its row, and that it is marked.
    const auto changed = fed(archive, library, [](auto& d) { d.exec("UPDATE songs SET lyrics = 'x'"); });
    CHECK(order::compare(one, changed)
          == std::vector<Difference>{{Aspect::Rows, "songs", song}, {Aspect::Marked, "songs", song}});
    // A version of a field.
    const auto versioned = fed(archive, library, [&](auto& d) {
        seventhslide::db::SyncBookkeeping book(d);
        auto copy = book.shared("songs", song);
        REQUIRE(copy);
        ++copy->versions.at("title").counter;
        book.set_shared("songs", song, *copy);
    });
    CHECK(order::compare(one, versioned) == std::vector<Difference>{{Aspect::Versions, "songs", song}});
    // A change held.
    const auto holding = fed(archive, library, [&](auto& d) {
        seventhslide::db::SyncBookkeeping(d).hold({"songs", song, "elsewhere", 7, nlohmann::json{{"made", "up"}}});
    });
    CHECK(order::compare(one, holding) == std::vector<Difference>{{Aspect::Held, "songs", song}});
    // A media file declared.
    const auto declaring = fed(archive, library, [&](auto& d) {
        seventhslide::db::SyncBookkeeping(d).set_media_digest({"images/a.png", 5, "0123", {{1, "writer"}}});
    });
    CHECK(order::compare(one, declaring) == std::vector<Difference>{{Aspect::Media, "-", "images/a.png"}});
    // A blank shared copy, only an id kept, is none.
    const auto blank = fed(archive, library, [](auto& d) {
        seventhslide::db::SyncBookkeeping(d).set_shared("songs", "0123456789abcdef0123456789abcdef", {});
    });
    CHECK(order::compare(one, blank).empty());

    // The Bible deleted on one, unsent: its item reads it as none there.
    // That is one difference, the Bible's, not one of the item's rows.
    const auto deleted = fed(archive, library, [&](auto& d) {
        d.exec("DELETE FROM bibles");
        seventhslide::db::SyncBookkeeping book(d);
        book.set_shared("bibles", bible, {std::nullopt, {{"", {99, "writer"}}}, std::nullopt});
        book.clear_marks();
    });
    REQUIRE(std::ranges::any_of(order::compare(one, deleted), [](const Difference& d) {
        return d.aspect == Aspect::Rows && d.table == "service_items";
    }));
    const auto found = order::classify({{"one", order::ActorRole::Holder, one, "", std::nullopt},
                                        {"two", order::ActorRole::Holder, deleted, "", std::nullopt}});
    REQUIRE(found.size() == 1);
    CHECK(order::finding_text(found.front()) == "order Alive bibles: {one} | {two}");

    // Two holders that differ in the song's document, and an editor that
    // deleted it: the holders' split is named (order), not the editor's own
    // delete (live), though Alive comes first.
    const auto retitled = fed(archive, library, [&](auto& d) {
        seventhslide::db::SyncBookkeeping book(d);
        auto copy = book.shared("songs", song);
        REQUIRE(copy);
        REQUIRE(copy->document);
        (*copy->document)["title"] = "Other";
        book.set_shared("songs", song, *copy);
    });
    const auto gone = fed(archive, library, [&](auto& d) {
        seventhslide::db::SyncBookkeeping(d).set_shared("songs", song,
                                                        {std::nullopt, {{"", {99, "writer"}}}, std::nullopt});
    });
    const auto split = order::classify({{"h1", order::ActorRole::Holder, one, "", std::nullopt},
                                        {"h2", order::ActorRole::Holder, retitled, "", std::nullopt},
                                        {"church", order::ActorRole::Editor, gone, "", std::nullopt}});
    REQUIRE(split.size() == 1);
    CHECK(order::finding_text(split.front()) == "order Document songs: {h1} | {h2} | {church}");
}

TEST_CASE("A holder is fed its script as written, and a catch-up the script does not set up is the harness's fault",
          "[sync]")
{
    // A computer writes three change files of a song, and a snapshot after
    // the second.
    order::Holder writer("writer");
    writer.engine.set_holds_only(false);
    writer.engine.set_writes_snapshots(true);
    writer.engine.set_snapshot_after(0);
    auto& db = writer.db;
    db.exec("INSERT INTO songs (title, lyrics) VALUES ('One', '[V1]\nline')");
    writer.engine.share_everything();
    REQUIRE(writer.engine.sync().changes_sent > 0);
    db.exec("UPDATE songs SET title = 'Two'");
    REQUIRE(writer.engine.sync().changes_sent > 0);
    REQUIRE(writer.engine.snapshot());
    db.exec("UPDATE songs SET title = 'Three'");
    REQUIRE(writer.engine.sync().changes_sent > 0);
    order::Archive archive;
    archive.harvest(writer.store);
    archive.mark_mid_history();
    REQUIRE(archive.files.size() == 3);
    REQUIRE(archive.snapshots.size() == 1);
    const auto snapshot = archive.snapshots.front().name;
    REQUIRE(archive.snapshots.front().files == std::map<std::string, std::int64_t>{{"writer", 2}});
    const auto library = seventhslide::db::library_uid(db);
    using Applied = std::map<std::string, std::int64_t>;
    const order::FileName one{"writer", 1};
    const order::FileName two{"writer", 2};
    const order::FileName three{"writer", 3};
    const auto play = [&](const order::Script& script) {
        order::Holder holder("holder");
        return order::run_script(holder, archive, script, library);
    };

    // Each sync applies what came before it, and no more.
    order::Script cut;
    cut.arrivals = {one, order::Sync{false}, two, three, order::Sync{false}};
    const auto by_files = play(cut);
    CHECK(by_files.harness == "");
    CHECK(by_files.applied_at_join.empty());
    CHECK(by_files.applied_by_sync
          == std::vector<Applied>{{{"writer", 1}}, {{"writer", 3}}, {{"writer", 3}}});

    // A join starts from its snapshot.
    order::Script joining;
    joining.join = snapshot;
    joining.arrivals = {three, order::Sync{false}};
    const auto joined = play(joining);
    CHECK(joined.harness == "");
    CHECK(joined.refused.empty());
    CHECK(joined.applied_at_join == Applied{{"writer", 2}});
    CHECK(joined.applied_by_sync == std::vector<Applied>{{{"writer", 3}}, {{"writer", 3}}});

    // The catch-up construction: the files before the one caught up past,
    // the snapshot that holds it, a sync that may catch up, the rest.
    order::Script catching;
    catching.catch_up = order::CatchUpPlan{snapshot, "writer", 2};
    catching.arrivals = {one, order::Sync{false}, snapshot, order::Sync{true}, two, three, order::Sync{true}};
    const auto caught = play(catching);
    CHECK(caught.harness == "");
    CHECK(caught.refused.empty());
    CHECK(caught.caught_up);
    CHECK(caught.partial_catch_ups == 1);
    CHECK(caught.applied_by_sync.at(1) == Applied{{"writer", 2}});

    // The same without the file before: not a catch-up onto files applied,
    // whatever the engine does with it.
    auto unset = catching;
    unset.arrivals.erase(unset.arrivals.begin(), unset.arrivals.begin() + 2);
    unset.arrivals.push_back(one);
    unset.arrivals.emplace_back(order::Sync{true});
    const auto blamed = play(unset);
    CHECK(blamed.harness.starts_with("the files before the one caught up past are not all applied"));
    CHECK(blamed.refused.empty());
}
