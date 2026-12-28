// The fault store's own tests: over a real ``FolderStore``, each fault fails
// a call as the folder does when the disk under it does, in its words.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "fault_store.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QScopeGuard>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <fstream>
#include <unistd.h>
#endif

namespace {

using seventhslide::sync::EntryName;
using seventhslide::sync::FolderStore;
using seventhslide::sync::Numbered;
using seventhslide::sync::SnapshotName;
using seventhslide::test::Damage;
using seventhslide::test::denied;
using seventhslide::test::Fault;
using seventhslide::test::FaultPlan;
using seventhslide::test::FaultStore;
using seventhslide::test::StoreOp;
using seventhslide::test::StoreRole;
using seventhslide::test::wait_until;

std::string file_name(std::int64_t n)
{
    return seventhslide::test::numbered_file_name(n);
}

/// The church's member list entry ``n``.
EntryName entry(std::int64_t n) { return {"church", n, seventhslide::crypto::sha256_hex(std::to_string(n))}; }

/// What a call came to: "returned", "returned true" or "returned false",
/// or what it threw and its words.
template <class F>
std::string outcome(F&& f)
{
    try {
        if constexpr (std::is_same_v<decltype(f()), bool>) {
            return f() ? "returned true" : "returned false";
        } else {
            (void)f();
            return "returned";
        }
    } catch (const seventhslide::sync::StoreUnreadable& e) {
        return std::string("StoreUnreadable: ") + e.what();
    } catch (const seventhslide::sync::AlreadyThere& e) {
        return std::string("AlreadyThere: ") + e.what();
    } catch (const std::runtime_error& e) {
        return std::string("runtime_error: ") + e.what();
    }
}

/// A library's folder with a file of each kind, and a fault store over it.
struct Folder {
    seventhslide::test::TempDir dir;
    std::filesystem::path root{dir.path / "sync"};
    std::shared_ptr<FolderStore> folder{std::make_shared<FolderStore>(root)};
    std::shared_ptr<FaultPlan> plan{std::make_shared<FaultPlan>()};
    FaultStore store{folder, plan};
    std::string part_text{"a part of a snapshot"};
    std::string part{seventhslide::crypto::sha256_hex(part_text)};
    std::string other_part_text{"another part"};
    std::string other_part{seventhslide::crypto::sha256_hex(other_part_text)};
    std::string key{std::string(64, 'a')};
    SnapshotName snapshot{"church", 2};

    Folder()
    {
        folder->write(Numbered::Changes, "church", 1, "change one");
        folder->write(Numbered::Changes, "church", 2, "change two");
        folder->write_entry(entry(1), "entry one");
        folder->write(Numbered::Log, "church", 1, "message one");
        folder->write_snapshot(snapshot, "an index");
        folder->write_part(part, part_text);
        folder->write_admin_key(key, "a locked key");
    }

    [[nodiscard]] std::filesystem::path numbered(const char* kind, std::int64_t n) const
    {
        return root / kind / "church" / file_name(n);
    }
    [[nodiscard]] std::filesystem::path entry_file(std::int64_t n) const
    {
        return root / "members" / "church" / seventhslide::test::entry_file_name(n, entry(n).digest);
    }
    [[nodiscard]] std::filesystem::path index_file() const
    {
        return root / "snapshot_index" / "church" / file_name(2);
    }
    [[nodiscard]] std::filesystem::path part_file(const std::string& sha256) const
    {
        return root / "snapshot_parts" / (sha256 + ".json");
    }
    [[nodiscard]] std::filesystem::path key_file(const std::string& fingerprint) const
    {
        return root / "admin_keys" / (fingerprint + ".json");
    }
    /// The last call the plan saw.
    [[nodiscard]] seventhslide::test::Call last() const { return plan->calls_made().back(); }
};

bool there(const std::filesystem::path& file)
{
    std::error_code ec;
    return std::filesystem::exists(file, ec);
}

}  // namespace

TEST_CASE("A fault store fails each call as the folder would", "[sync][faults]")
{
    Folder f;
    auto& store = f.store;
    const auto unlisted = [&](const std::filesystem::path& folder) {
        return "StoreUnreadable: A sync folder could not be read: " + folder.string() + " (" + denied() + ")";
    };

    SECTION("with no rule, each call is the folder's, named as the folder names its files")
    {
        CHECK(store.machines(Numbered::Changes) == std::vector<std::string>{"church"});
        CHECK(store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2});
        CHECK(store.read_entry(entry(1)) == "entry one");
        CHECK(store.dropped_through("church") == 0);
        CHECK(store.read_snapshot(f.snapshot) == "an index");
        CHECK(store.keep_part(f.part));
        CHECK(store.read_part(f.part) == f.part_text);
        CHECK(store.read_admin_key(f.key) == "a locked key");
        std::vector<std::string> paths;
        for (const auto& call : f.plan->calls_made()) {
            paths.push_back(call.path);
            CHECK(call.root == f.root);
            CHECK(call.store == StoreRole::Link);
            CHECK(call.window_thread);
            CHECK(call.over);
            CHECK(call.threw.empty());
            CHECK_FALSE(call.fault.has_value());
        }
        CHECK(paths
              == std::vector<std::string>{"changes/", "changes/church/", "members/church/1", "changes/church/dropped",
                                          "snapshot_index/church/2", "snapshot_parts/" + f.part,
                                          "snapshot_parts/" + f.part, "admin_keys/" + f.key});
        CHECK(f.plan->calls(StoreOp::Read, "members/") == 1);
        CHECK(f.plan->done(StoreOp::Read, "changes/") == 0);
        CHECK(f.plan->fired() == 0);
    }
    SECTION("Unreadable: listings and reads throw the folder's words; a change file's write, of its dropped; "
            "other writes fail, removes answer false, KeepPart too")
    {
        const int rule = f.plan->add({.fault = Fault::Unreadable});
        CHECK(outcome([&] { return store.machines(Numbered::Changes); }) == unlisted(f.root / "changes"));
        CHECK(outcome([&] { return store.entries(); }) == unlisted(f.root / "members"));
        CHECK(outcome([&] { return store.snapshots(); }) == unlisted(f.root / "snapshot_index"));
        CHECK(outcome([&] { return store.parts(); }) == unlisted(f.root / "snapshot_parts"));
        CHECK(outcome([&] { return store.admin_keys(); }) == unlisted(f.root / "admin_keys"));
        CHECK(outcome([&] { return store.read(Numbered::Log, "church", 1); })
              == "StoreUnreadable: A shared log entry could not be read: " + f.numbered("log", 1).string());
        CHECK(outcome([&] { return store.read_snapshot(f.snapshot); })
              == "StoreUnreadable: A sync snapshot could not be read: " + f.index_file().string());
        CHECK(outcome([&] { return store.read_part(f.part); })
              == "StoreUnreadable: A snapshot's part could not be read: " + f.part_file(f.part).string());
        CHECK(outcome([&] { return store.read_admin_key(f.key); })
              == "StoreUnreadable: A sync locked admin key could not be read: " + f.key_file(f.key).string());
        const auto dropped = "StoreUnreadable: How far a sync folder's change files were let go of could not be read: "
                             + (f.root / "changes" / "church" / "dropped").string();
        CHECK(outcome([&] { return store.dropped_through("church"); }) == dropped);
        CHECK(outcome([&] { store.drop_changes_through("church", 1); }) == dropped);
        CHECK(outcome([&] { return store.keep_part(f.part); }) == "returned false");
        // A write: a change file's reads ``dropped`` first; any other fails,
        // there already or not, as the folder cannot be looked in.
        CHECK(outcome([&] { store.write(Numbered::Changes, "church", 3, "change three"); }) == dropped);
        CHECK(outcome([&] { store.write_entry(entry(2), "entry two"); })
              == "runtime_error: A sync member list entry could not be written: "
                     + f.entry_file(2).string());
        CHECK(outcome([&] { store.write_entry(entry(1), "entry one"); })
              == "runtime_error: A sync member list entry could not be written: "
                     + f.entry_file(1).string());
        CHECK(outcome([&] { store.write_checked_part(f.part, f.part_text); })
              == "runtime_error: A snapshot's part could not be written: " + f.part_file(f.part).string());
        CHECK(outcome([&] { return store.remove_snapshot(f.snapshot); }) == "returned false");
        CHECK(outcome([&] { store.set_aside_part(f.part); }) == "returned");
        // The files themselves are as they were.
        CHECK_FALSE(there(f.numbered("changes", 3)));
        CHECK_FALSE(there(f.entry_file(2)));
        for (const auto& file : {f.numbered("changes", 1), f.index_file(), f.part_file(f.part)}) {
            CHECK(there(file));
        }
        CHECK(f.folder->read(Numbered::Log, "church", 1) == "message one");
        CHECK(f.plan->fired(rule) == 18);
        CHECK(f.plan->touched().empty());
    }
    SECTION("WriteFails: nothing lands; a remove answers false and a set-aside leaves the file")
    {
        f.plan->add({.fault = Fault::WriteFails});
        CHECK(outcome([&] { store.write(Numbered::Changes, "church", 3, "change three"); })
              == "runtime_error: A sync change file could not be written: " + f.numbered("changes", 3).string());
        CHECK(outcome([&] { store.write_entry(entry(2), "entry two"); })
              == "runtime_error: A sync member list entry could not be written: "
                     + f.entry_file(2).string());
        CHECK(outcome([&] { store.write(Numbered::Log, "church", 2, "message two"); })
              == "runtime_error: A shared log entry could not be written: " + f.numbered("log", 2).string());
        CHECK(outcome([&] { store.write_snapshot({"church", 3}, "an index"); })
              == "runtime_error: A sync snapshot could not be written: "
                     + (f.root / "snapshot_index" / "church" / file_name(3)).string());
        CHECK(outcome([&] { store.write_part(f.other_part, f.other_part_text); })
              == "runtime_error: A snapshot's part could not be written: " + f.part_file(f.other_part).string());
        CHECK(outcome([&] { store.write_checked_part(f.other_part, f.other_part_text); })
              == "runtime_error: A snapshot's part could not be written: " + f.part_file(f.other_part).string());
        const std::string other_key(64, 'b');
        CHECK(outcome([&] { store.write_admin_key(other_key, "another key"); })
              == "runtime_error: A sync locked admin key could not be written: " + f.key_file(other_key).string());
        for (const auto& file : {f.numbered("changes", 3), f.entry_file(2), f.numbered("log", 2),
                                 f.part_file(f.other_part), f.key_file(other_key)}) {
            CHECK_FALSE(there(file));
        }
        CHECK(outcome([&] { store.drop_changes_through("church", 1); })
              == "runtime_error: A sync folder could not note the files it let go of: "
                     + (f.root / "changes" / "church").string());
        CHECK(f.folder->dropped_through("church") == 0);
        CHECK(outcome([&] { return store.remove_snapshot(f.snapshot); }) == "returned false");
        CHECK(outcome([&] {
                  return store.remove_part(f.part, std::filesystem::file_time_type::clock::now() + std::chrono::hours(1));
              })
              == "returned false");
        CHECK(outcome([&] { store.set_aside(Numbered::Changes, "church", 1); }) == "returned");
        CHECK(f.last().still_there == std::vector<std::string>{"changes/church/1"});
        CHECK(outcome([&] { store.set_aside_snapshot(f.snapshot); }) == "returned");
        CHECK(outcome([&] { store.set_aside_part(f.part); }) == "returned");
        CHECK(f.last().still_there == std::vector<std::string>{"snapshot_parts/" + f.part});
        for (const auto& file : {f.numbered("changes", 1), f.index_file(), f.part_file(f.part)}) {
            CHECK(there(file));
        }
        // Not its to fail: what is read.
        CHECK(store.read(Numbered::Changes, "church", 1) == "change one");
    }
    SECTION("WriteFails lets the folder answer what it answers without writing, and is not spent on it")
    {
        const int rule = f.plan->add({.times = 1, .fault = Fault::WriteFails});
        CHECK(outcome([&] { store.write_entry(entry(1), "entry one"); })
              == "AlreadyThere: A sync member list entry is there already: " + f.entry_file(1).string());
        CHECK(outcome([&] { store.write_snapshot(f.snapshot, "an index"); })
              == "AlreadyThere: A sync snapshot is there already: " + f.index_file().string());
        CHECK(outcome([&] { store.write_admin_key(f.key, "a locked key"); })
              == "AlreadyThere: A sync locked admin key is there already: " + f.key_file(f.key).string());
        CHECK(outcome([&] { store.write_checked_part(f.part, f.part_text); }) == "returned");
        f.folder->drop_changes_through("church", 1);
        CHECK(outcome([&] { store.write(Numbered::Changes, "church", 1, "change one"); })
              == "AlreadyThere: A sync change file this computer let go of is not taken again: "
                     + f.numbered("changes", 1).string());
        // Not there: gone, as asked.
        CHECK(outcome([&] { return store.remove_snapshot({"church", 9}); }) == "returned true");
        CHECK(outcome([&] {
                  return store.remove_part(f.other_part,
                                           std::filesystem::file_time_type::clock::now() + std::chrono::hours(1));
              })
              == "returned true");
        CHECK(outcome([&] { store.set_aside_entry(entry(9)); }) == "returned");
        CHECK(f.plan->fired(rule) == 0);
        for (const auto& call : f.plan->calls_made()) {
            CHECK_FALSE(call.fault.has_value());
        }
        // The first write the folder would make is the one it fails.
        CHECK(outcome([&] { store.write_entry(entry(2), "entry two"); })
              == "runtime_error: A sync member list entry could not be written: "
                     + f.entry_file(2).string());
        CHECK(f.plan->fired(rule) == 1);
    }
    SECTION("WriteFails: skip counts what the folder answers, and what a before hook leaves is the folder's")
    {
        const int rule = f.plan->add({.ops = {StoreOp::Write}, .skip = 1, .times = 1, .fault = Fault::WriteFails});
        CHECK(outcome([&] { store.write_entry(entry(1), "again"); }).starts_with("AlreadyThere"));
        CHECK(outcome([&] { store.write_entry(entry(5), "five"); }).starts_with("runtime_error"));
        CHECK(outcome([&] { store.write_entry(entry(6), "six"); }) == "returned");
        CHECK(f.plan->fired(rule) == 1);
        f.plan->remove(rule);
        // Another writer puts the file there as the call begins.
        f.plan->add({.ops = {StoreOp::Write}, .before = [&](StoreOp, const std::string&) {
                         f.folder->write_entry(entry(7), "seven, by another");
                     }});
        f.plan->add({.ops = {StoreOp::Write}, .fault = Fault::WriteFails});
        CHECK(outcome([&] { store.write_entry(entry(7), "seven"); })
              == "AlreadyThere: A sync member list entry is there already: " + f.entry_file(7).string());
        CHECK(f.folder->read_entry(entry(7)) == "seven, by another");
    }
    SECTION("a call the folder refuses for what it was given meets no fault")
    {
        const int rule = f.plan->add({.fault = Fault::Unreadable});
        CHECK_THROWS_AS(store.read(Numbered::Changes, "Not a machine", 1), std::invalid_argument);
        CHECK_THROWS_AS(store.read(Numbered::Changes, "church", 0), std::invalid_argument);
        CHECK_THROWS_AS(store.read_part("not a part"), std::invalid_argument);
        CHECK_THROWS_AS(store.read_admin_key("not a key"), std::invalid_argument);
        CHECK_THROWS_AS(store.read_snapshot({"church", -1}), std::invalid_argument);
        f.plan->remove(rule);
        const int writes = f.plan->add({.fault = Fault::WriteFails});
        CHECK_THROWS_AS(store.write_part(f.other_part, "not its bytes"), std::invalid_argument);
        CHECK(f.plan->fired() == 0);
        CHECK(f.plan->fired(writes) == 0);
        CHECK(f.last().threw == "invalid_argument");
    }
    SECTION("LandedThenFails: the write lands, then throws; of a drop, the mark lands and no file goes")
    {
        const int rule = f.plan->add({.ops = {StoreOp::Write}, .fault = Fault::LandedThenFails});
        CHECK(outcome([&] { store.write(Numbered::Changes, "church", 3, "change three"); })
              == "runtime_error: A sync change file could not be written: " + f.numbered("changes", 3).string());
        CHECK(f.folder->read(Numbered::Changes, "church", 3) == "change three");
        f.plan->remove(rule);
        f.plan->add({.ops = {StoreOp::DropChangesThrough}, .fault = Fault::LandedThenFails});
        CHECK(outcome([&] { store.drop_changes_through("church", 2); }) == unlisted(f.root / "changes" / "church"));
        const auto call = f.last();
        CHECK(call.op == StoreOp::DropChangesThrough);
        CHECK(call.path == "changes/church/dropped");
        CHECK(call.through == 2);
        CHECK(call.threw == "StoreUnreadable");
        CHECK(call.still_there == std::vector<std::string>{"changes/church/1", "changes/church/2"});
        CHECK(f.folder->dropped_through("church") == 2);
        CHECK(f.folder->sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2, 3});
    }
    SECTION("Vanished, Damaged and MisRead change the disk or the read, and are touched")
    {
        // Vanished: gone from the disk, then read by the folder.
        const int vanished =
            f.plan->add({.ops = {StoreOp::Read}, .under = "changes/church/1", .fault = Fault::Vanished});
        CHECK(outcome([&] { return store.read(Numbered::Changes, "church", 1); })
              == "StoreUnreadable: A sync change file could not be read: " + f.numbered("changes", 1).string());
        CHECK_FALSE(there(f.numbered("changes", 1)));
        // Not there now: the folder's own answer, and nothing touched.
        CHECK(outcome([&] { return store.read(Numbered::Changes, "church", 1); })
              == "StoreUnreadable: A sync change file could not be read: " + f.numbered("changes", 1).string());
        CHECK(f.plan->fired(vanished) == 1);
        // Of a set-aside, the move fails and the file goes anyway.
        f.plan->add({.ops = {StoreOp::SetAsidePart}, .fault = Fault::Vanished});
        CHECK(outcome([&] { store.set_aside_part(f.part); }) == "returned");
        CHECK_FALSE(there(f.part_file(f.part)));
        CHECK_FALSE(there(f.root / "damaged" / ("part-" + f.part)));
        CHECK(f.last().still_there.empty());
        // Damaged: one letter changed on the disk, for good, the length kept.
        const int damaged = f.plan->add({.ops = {StoreOp::ReadSnapshot}, .fault = Fault::Damaged});
        CHECK(store.read_snapshot(f.snapshot) == "an iodex");
        f.plan->remove(damaged);
        CHECK(store.read_snapshot(f.snapshot) == "an iodex");
        CHECK(std::filesystem::file_size(f.index_file()) == 8);
        // MisRead: this read alone, ended with its rule; here cut short.
        f.plan->add({.ops = {StoreOp::ReadAdminKey}, .times = 1, .fault = Fault::MisRead, .damage = Damage::Cut});
        CHECK(store.read_admin_key(f.key) == "a lock");
        CHECK(store.read_admin_key(f.key) == "a locked key");
        CHECK(f.folder->read_admin_key(f.key) == "a locked key");
        // Of JSON, a letter or digit of its longest string value changes to
        // another of its kind, not one of a key or an escape: it still parses.
        f.folder->write(Numbered::Log, "church", 2, R"({"text":"a\nbc","sha":"0f9","say":"\n\n"})");
        f.plan->add({.ops = {StoreOp::Read}, .under = "log/church/2", .times = 1, .fault = Fault::MisRead});
        CHECK(store.read(Numbered::Log, "church", 2) == R"({"text":"a\ncc","sha":"0f9","say":"\n\n"})");
        f.folder->write(Numbered::Log, "church", 3, R"({"sha":"0f9e"})");
        f.plan->add({.ops = {StoreOp::Read}, .under = "log/church/3", .times = 1, .fault = Fault::MisRead});
        CHECK(store.read(Numbered::Log, "church", 3) == R"({"sha":"0f8e"})");
        const auto touched = f.plan->touched();
        REQUIRE(touched.size() == 6);
        const std::vector<std::pair<std::string, Fault>> expected{{"changes/church/1", Fault::Vanished},
                                                                  {"snapshot_parts/" + f.part, Fault::Vanished},
                                                                  {"snapshot_index/church/2", Fault::Damaged},
                                                                  {"admin_keys/" + f.key, Fault::MisRead},
                                                                  {"log/church/2", Fault::MisRead},
                                                                  {"log/church/3", Fault::MisRead}};
        for (std::size_t i = 0; i < expected.size(); ++i) {
            CHECK(touched[i].path == expected[i].first);
            CHECK(touched[i].fault == expected[i].second);
            CHECK(touched[i].root == f.root);
            CHECK(touched[i].store == StoreRole::Link);
        }
        CHECK(touched[0].op == StoreOp::Read);
        CHECK(touched[1].op == StoreOp::SetAsidePart);
    }
    SECTION("skip, times and each_path count the calls a rule matches")
    {
        const int rule = f.plan->add({.ops = {StoreOp::Read},
                                      .under = "changes/church/",
                                      .skip = 1,
                                      .times = 1,
                                      .each_path = true,
                                      .fault = Fault::Unreadable});
        std::vector<bool> failed;
        for (const std::int64_t n : {1, 1, 1, 2, 2, 2}) {
            failed.push_back(outcome([&] { return store.read(Numbered::Changes, "church", n); })
                                 .starts_with("StoreUnreadable"));
        }
        CHECK(failed == std::vector<bool>{false, true, false, false, true, false});
        CHECK(f.plan->fired(rule) == 2);
        const int once = f.plan->add({.ops = {StoreOp::Read}, .under = "members/", .skip = 2, .times = 1,
                                      .fault = Fault::Unreadable});
        failed.clear();
        for (int i = 0; i < 4; ++i) {
            failed.push_back(outcome([&] { return store.read_entry(entry(1)); })
                                 .starts_with("StoreUnreadable"));
        }
        CHECK(failed == std::vector<bool>{false, false, true, false});
        CHECK(f.plan->fired(once) == 1);
        CHECK(f.plan->fired() == 3);
        // A path is under a folder, or is the path named, whole.
        f.folder->write(Numbered::Log, "church", 10, "message ten");
        const int one = f.plan->add({.ops = {StoreOp::Read}, .under = "log/church/1", .fault = Fault::Unreadable});
        CHECK(store.read(Numbered::Log, "church", 10) == "message ten");
        CHECK_THROWS_AS(store.read(Numbered::Log, "church", 1), seventhslide::sync::StoreUnreadable);
        CHECK(f.plan->fired(one) == 1);
        CHECK(f.plan->calls(StoreOp::Read, "log/church/1") == 1);
        CHECK(f.plan->calls(StoreOp::Read, "log/church/") == 2);
    }
    SECTION("a rule fails only the stores it names")
    {
        FaultStore library(f.folder, f.plan, StoreRole::Library);
        const int rule = f.plan->add(
            {.ops = {StoreOp::Read}, .stores = {StoreRole::Library}, .fault = Fault::Unreadable});
        CHECK(store.read(Numbered::Changes, "church", 1) == "change one");
        CHECK_THROWS_AS(library.read(Numbered::Changes, "church", 1), seventhslide::sync::StoreUnreadable);
        CHECK(f.plan->fired(rule) == 1);
        const auto calls = f.plan->calls_made();
        REQUIRE(calls.size() == 2);
        CHECK(calls[0].store == StoreRole::Link);
        CHECK(calls[1].store == StoreRole::Library);
        CHECK(calls[1].rule == rule);
    }
    SECTION("the trace keeps each call's outcome, a drop's number and what stayed, and the store's folder")
    {
        f.plan->add({.ops = {StoreOp::Write}, .under = "members/", .times = 1, .fault = Fault::WriteFails});
        CHECK_THROWS(store.write_entry(entry(2), "entry two"));
        auto call = f.last();
        CHECK(call.threw == "runtime_error");
        CHECK(call.message == "A sync member list entry could not be written: " + f.entry_file(2).string());
        CHECK(call.fault == Fault::WriteFails);
        CHECK_THROWS_AS(store.write(Numbered::Changes, "church", 1, "again"), seventhslide::sync::AlreadyThere);
        CHECK(f.last().threw == "AlreadyThere");
        CHECK_FALSE(f.last().fault.has_value());
        CHECK(store.keep_part(f.part));
        CHECK(f.last().answer == true);
        store.drop_changes_through("church", 1);
        call = f.last();
        CHECK(call.through == 1);
        CHECK(call.threw.empty());
        CHECK(call.still_there.empty());
        CHECK(call.root == f.root);
        CHECK(call.ended >= call.begun);
        const auto trace = f.plan->trace();
        CHECK(trace.find("WriteFails") != std::string::npos);
        CHECK(trace.find("threw AlreadyThere") != std::string::npos);
        CHECK(trace.find("DropChangesThrough changes/church/dropped (" + f.root.string() + ") through 1")
              != std::string::npos);
    }
    SECTION("add refuses a fault the folder cannot give")
    {
        CHECK_THROWS_AS(f.plan->add({.ops = {StoreOp::Machines}, .fault = Fault::WriteFails}), std::invalid_argument);
        CHECK_THROWS_AS(f.plan->add({.ops = {StoreOp::Write}, .fault = Fault::Vanished}), std::invalid_argument);
        CHECK_THROWS_AS(f.plan->add({.ops = {StoreOp::Parts}, .fault = Fault::Damaged}), std::invalid_argument);
        CHECK_THROWS_AS(f.plan->add({.ops = {StoreOp::RemovePart}, .fault = Fault::LandedThenFails}),
                        std::invalid_argument);
        CHECK_THROWS_AS(f.plan->add({.ops = {StoreOp::Read}, .fault = Fault::WriteFails}), std::invalid_argument);
        CHECK_NOTHROW(f.plan->add({.ops = {StoreOp::Write}, .under = "members/", .fault = Fault::Unreadable}));
        CHECK_NOTHROW(f.plan->add({.ops = {StoreOp::RemovePart}, .fault = Fault::Unreadable}));
        CHECK_NOTHROW(f.plan->add({.ops = {StoreOp::Machines}, .fault = Fault::Held}));
    }
    SECTION("unlistable fails every call under its folder, and no other")
    {
        auto none = seventhslide::test::unlistable(*f.plan, "members/");
        CHECK(outcome([&] { return store.entries(); }) == unlisted(f.root / "members"));
        CHECK(outcome([&] { return store.read_entry(entry(1)); })
              == "StoreUnreadable: A sync member list entry could not be read: " + f.entry_file(1).string());
        CHECK(outcome([&] { store.write_entry(entry(2), "entry two"); })
              == "runtime_error: A sync member list entry could not be written: "
                     + f.entry_file(2).string());
        CHECK(outcome([&] { store.set_aside_entry(entry(1)); }) == "returned");
        CHECK(there(f.entry_file(1)));
        CHECK(store.machines(Numbered::Changes) == std::vector<std::string>{"church"});
        CHECK(store.read(Numbered::Changes, "church", 1) == "change one");
        none.end();
        CHECK(store.read_entry(entry(1)) == "entry one");
        // A change folder's: its writes and drops read ``dropped`` first.
        const auto changes = seventhslide::test::unlistable(*f.plan, "changes/church/");
        const auto dropped = "StoreUnreadable: How far a sync folder's change files were let go of could not be read: "
                             + (f.root / "changes" / "church" / "dropped").string();
        CHECK(outcome([&] { store.write(Numbered::Changes, "church", 3, "change three"); }) == dropped);
        CHECK(outcome([&] { store.drop_changes_through("church", 1); }) == dropped);
        CHECK(outcome([&] { return store.dropped_through("church"); }) == dropped);
        CHECK(store.machines(Numbered::Changes) == std::vector<std::string>{"church"});
    }
    SECTION("unlistable on a folder of snapshot_index fails its listing as the listing reaches it")
    {
        f.folder->write_snapshot({"annex", 1}, "the annex's index");
        {
            const auto church = seventhslide::test::unlistable(*f.plan, "snapshot_index/church/");
            CHECK(outcome([&] { return store.snapshots(); }) == unlisted(f.root / "snapshot_index" / "church"));
            CHECK(outcome([&] { return store.read_snapshot({"annex", 1}); }) == "returned");
            CHECK(outcome([&] { store.write_snapshot({"church", 3}, "an index"); })
                  == "runtime_error: A sync snapshot could not be written: "
                         + (f.root / "snapshot_index" / "church" / file_name(3)).string());
        }
        {
            const auto index = seventhslide::test::unlistable(*f.plan, "snapshot_index/");
            CHECK(outcome([&] { return store.snapshots(); }) == unlisted(f.root / "snapshot_index"));
        }
        // One not there is not reached.
        const auto pew = seventhslide::test::unlistable(*f.plan, "snapshot_index/pew/");
        CHECK(store.snapshots().size() == 2);
    }
}

TEST_CASE("The same seed fails the same calls, whatever order they come in", "[sync][faults]")
{
    // Which reads fail, by path and by how many reads of it came before;
    // ``others``: another store of the plan reads each file too, first.
    const auto failing = [](std::uint64_t seed, bool backwards, bool others = false) {
        seventhslide::test::TempDir dir;
        FaultStore store(dir.path / "sync", std::make_shared<FaultPlan>(seed));
        FaultStore library(store.root(), store.shared_plan(), StoreRole::Library);
        for (std::int64_t n = 1; n <= 20; ++n) {
            store.inner().write(Numbered::Changes, "church", n, "change");
        }
        store.plan().add({.ops = {StoreOp::Read}, .chance = 0.5, .fault = Fault::Unreadable});
        std::set<std::pair<std::int64_t, int>> failed;
        for (int round = 0; round < 2; ++round) {
            for (std::int64_t i = 1; i <= 20; ++i) {
                const auto n = backwards ? 21 - i : i;
                if (others) {
                    try {
                        (void)library.read(Numbered::Changes, "church", n);
                    } catch (const seventhslide::sync::StoreUnreadable&) {
                    }
                }
                try {
                    (void)store.read(Numbered::Changes, "church", n);
                } catch (const seventhslide::sync::StoreUnreadable&) {
                    failed.emplace(n, round);
                }
            }
        }
        return failed;
    };
    const auto forwards = failing(7, false);
    CHECK(forwards == failing(7, true));
    CHECK(forwards == failing(7, false, true));
    CHECK(forwards.size() > 5);
    CHECK(forwards.size() < 35);
    CHECK(forwards != failing(8, false));
}

TEST_CASE("Held calls wait for the plan's turns, and Slow and Held pass the window's thread", "[sync][faults]")
{
    seventhslide::test::ensure_qt_application();
    Folder f;
    std::vector<std::thread> threads;
    const auto release = qScopeGuard([&] {
        f.plan->clear();
        for (auto& t : threads) {
            t.join();
        }
    });
    const auto in_thread = [&](std::function<void()> call) { threads.emplace_back(std::move(call)); };
    const auto finished = [&] {
        return f.plan->done(StoreOp::Read) + f.plan->done(StoreOp::ReadPart) + f.plan->done(StoreOp::ReadAdminKey);
    };

    // Two rules, one turn counter: ``let(1)`` lets one call by, of either.
    const int changes = f.plan->add({.ops = {StoreOp::Read}, .fault = Fault::Held});
    const int parts = f.plan->add({.ops = {StoreOp::ReadPart}, .fault = Fault::Held});
    in_thread([&] { (void)f.store.read(Numbered::Changes, "church", 1); });
    in_thread([&] { (void)f.store.read_part(f.part); });
    REQUIRE(wait_until([&] { return f.plan->held() == 2; }));
    CHECK(finished() == 0);
    f.plan->let(1);
    REQUIRE(wait_until([&] { return finished() == 1; }));
    CHECK(f.plan->held() == 1);
    f.plan->let(1);
    REQUIRE(wait_until([&] { return finished() == 2; }));
    CHECK(f.plan->held() == 0);
    CHECK(f.plan->fired(changes) == 1);
    CHECK(f.plan->fired(parts) == 1);
    CHECK(f.plan->passed(changes) == 0);
    CHECK(f.plan->passed(parts) == 0);

    // ``let_all`` lets those waiting now go, and no later one.
    in_thread([&] { (void)f.store.read(Numbered::Changes, "church", 2); });
    REQUIRE(wait_until([&] { return f.plan->held() == 1; }));
    f.plan->let_all();
    REQUIRE(wait_until([&] { return finished() == 3; }));
    const int keys = f.plan->add({.ops = {StoreOp::ReadAdminKey}, .fault = Fault::Held});
    in_thread([&] { (void)f.store.read_admin_key(f.key); });
    REQUIRE(wait_until([&] { return f.plan->held() == 1; }));
    CHECK(f.plan->done(StoreOp::ReadAdminKey) == 0);
    f.plan->let(1);
    REQUIRE(wait_until([&] { return finished() == 4; }));
    CHECK(f.plan->fired(keys) == 1);

    // On the window's thread nothing waits: the call passes, counted.
    CHECK(f.store.read(Numbered::Changes, "church", 1) == "change one");
    CHECK(f.plan->passed(changes) == 1);
    CHECK(f.plan->fired(changes) == 2);
    const int slow = f.plan->add(
        {.ops = {StoreOp::ReadSnapshot}, .fault = Fault::Slow, .slow = std::chrono::hours(1)});
    CHECK(f.store.read_snapshot(f.snapshot) == "an index");
    CHECK(f.plan->passed(slow) == 1);
    CHECK(f.plan->fired(slow) == 0);
    f.plan->remove(slow);
    // Off it, a Slow call waits its time.
    const int a_moment = f.plan->add(
        {.ops = {StoreOp::ReadSnapshot}, .fault = Fault::Slow, .slow = std::chrono::milliseconds(50)});
    in_thread([&] { (void)f.store.read_snapshot(f.snapshot); });
    REQUIRE(wait_until([&] { return f.plan->done(StoreOp::ReadSnapshot) == 2; }));
    CHECK(f.plan->fired(a_moment) == 1);
    CHECK(f.plan->passed(a_moment) == 0);
    const auto calls = f.plan->calls_made();
    CHECK(calls.back().ended - calls.back().begun >= std::chrono::milliseconds(50));
    CHECK_FALSE(calls.back().window_thread);
    // Every call made on the window's thread, matched by a rule or not.
    CHECK(f.plan->on_window_thread(StoreOp::Read) == 1);
    CHECK(f.plan->on_window_thread(StoreOp::ReadSnapshot) == 1);
    CHECK(f.plan->on_window_thread(StoreOp::ReadPart) == 0);
    (void)f.store.read(Numbered::Log, "church", 1);
    CHECK(f.plan->on_window_thread(StoreOp::Read) == 2);
}

TEST_CASE("clear lets every held call go, and cuts every slow one short, wherever it is", "[sync][faults]")
{
    seventhslide::test::ensure_qt_application();
    Folder f;
    std::vector<std::thread> threads;
    std::atomic<bool> go{false};
    const auto release = qScopeGuard([&] {
        go = true;
        f.plan->clear();
        for (auto& t : threads) {
            t.join();
        }
    });
    // A held call still in its ``before`` as the plan is cleared, as a
    // fixture's teardown may find one, then waits for nothing.
    f.plan->add({.ops = {StoreOp::Read}, .fault = Fault::Held});
    f.plan->add({.ops = {StoreOp::Read}, .before = [&](StoreOp, const std::string&) {
                     while (!go) {
                         std::this_thread::yield();
                     }
                 }});
    threads.emplace_back([&] { (void)f.store.read(Numbered::Changes, "church", 1); });
    REQUIRE(wait_until([&] { return f.plan->calls(StoreOp::Read) == 1; }));
    CHECK(f.plan->held() == 1);
    f.plan->clear();
    CHECK(f.plan->held() == 0);
    go = true;
    CHECK(wait_until([&] { return f.plan->done(StoreOp::Read) == 1; }));
    // A slow call, a minute long, ends at clear.
    f.plan->add({.ops = {StoreOp::ReadPart}, .fault = Fault::Slow, .slow = std::chrono::minutes(1)});
    threads.emplace_back([&] { (void)f.store.read_part(f.part); });
    REQUIRE(wait_until([&] { return f.plan->calls(StoreOp::ReadPart) == 1; }));
    CHECK(f.plan->done(StoreOp::ReadPart) == 0);
    f.plan->clear();
    CHECK(wait_until([&] { return f.plan->done(StoreOp::ReadPart) == 1; }));
}

#if !defined(_WIN32)
namespace {

/// Each call of ``store`` on what is under ``under`` (``members/``,
/// ``changes/``, ``snapshot_index/church/``, ``snapshot_parts/`` or
/// ``admin_keys/``), new files and ones there already, and what each came to.
std::vector<std::string> calls_under(seventhslide::sync::SyncStore& store, const Folder& f, const std::string& under)
{
    const auto later = std::filesystem::file_time_type::clock::now() + std::chrono::hours(1);
    if (under == "members/") {
        return {
            outcome([&] { return store.entries(); }),
            outcome([&] { return store.read_entry(entry(1)); }),
            outcome([&] { store.write_entry(entry(5), "five"); }),
            outcome([&] { store.write_entry(entry(1), "one again"); }),
            outcome([&] { store.set_aside_entry(entry(1)); }),
            outcome([&] { store.set_aside_entry(entry(9)); }),
        };
    }
    if (under == "changes/") {
        const auto kind = Numbered::Changes;
        return {
            outcome([&] { return store.machines(kind); }),
            outcome([&] { return store.sequences(kind, "church"); }),
            outcome([&] { return store.read(kind, "church", 1); }),
            outcome([&] { store.write(kind, "church", 5, "five"); }),
            outcome([&] { store.write(kind, "church", 1, "one again"); }),
            outcome([&] { store.set_aside(kind, "church", 1); }),
            outcome([&] { store.set_aside(kind, "church", 9); }),
            outcome([&] { return store.dropped_through("church"); }),
            outcome([&] { store.drop_changes_through("church", 1); }),
        };
    }
    if (under == "snapshot_index/church/") {
        return {
            outcome([&] { return store.snapshots(); }),
            outcome([&] { return store.read_snapshot(f.snapshot); }),
            outcome([&] { store.write_snapshot({"church", 3}, "an index"); }),
            outcome([&] { store.write_snapshot(f.snapshot, "an index"); }),
            outcome([&] { return store.remove_snapshot(f.snapshot); }),
            outcome([&] { return store.remove_snapshot({"church", 9}); }),
            outcome([&] { store.set_aside_snapshot(f.snapshot); }),
        };
    }
    if (under == "snapshot_parts/") {
        return {
            outcome([&] { return store.parts(); }),
            outcome([&] { return store.keep_part(f.part); }),
            outcome([&] { return store.read_part(f.part); }),
            outcome([&] { store.write_part(f.other_part, f.other_part_text); }),
            outcome([&] { store.write_checked_part(f.part, f.part_text); }),
            outcome([&] { return store.remove_part(f.part, later); }),
            outcome([&] { return store.remove_part(f.other_part, later); }),
            outcome([&] { store.set_aside_part(f.part); }),
        };
    }
    const std::string other_key(64, 'b');
    return {
        outcome([&] { return store.admin_keys(); }),
        outcome([&] { return store.read_admin_key(f.key); }),
        outcome([&] { store.write_admin_key(other_key, "another key"); }),
        outcome([&] { store.write_admin_key(f.key, "a locked key"); }),
    };
}

}  // namespace

TEST_CASE("unlistable fails what taking a folder's permissions fails, in the same words", "[sync][faults]")
{
    namespace fs = std::filesystem;
    const auto under = GENERATE(std::string("members/"), std::string("changes/"), std::string("snapshot_index/church/"),
                                std::string("snapshot_parts/"), std::string("admin_keys/"));
    INFO(under);
    Folder f;
    const auto folder = f.root / fs::path(under).parent_path();
    std::vector<std::string> faulted;
    {
        const auto none = seventhslide::test::unlistable(*f.plan, under);
        faulted = calls_under(f.store, f, under);
    }
    fs::permissions(folder, fs::perms::none);
    const auto restore = qScopeGuard([&] { fs::permissions(folder, fs::perms::owner_all); });
    if (std::ofstream(folder / "probe").is_open() || ::geteuid() == 0) {
        SKIP("Permissions do not stop this user from reading a folder");
    }
    const auto real = calls_under(*f.folder, f, under);
    fs::permissions(folder, fs::perms::owner_all);
    CHECK(faulted == real);
    // Nothing under it went.
    const std::map<std::string, std::filesystem::path> kept{
        {"members/", f.entry_file(1)}, {"changes/", f.numbered("changes", 1)},
        {"snapshot_index/church/", f.index_file()}, {"snapshot_parts/", f.part_file(f.part)},
        {"admin_keys/", f.key_file(f.key)}};
    CHECK(there(kept.at(under)));
}

TEST_CASE("WriteFails fails what a folder that takes no new file fails, and lets it answer the rest, in its words",
          "[sync][faults]")
{
    namespace fs = std::filesystem;
    const auto under = GENERATE(std::string("members/"), std::string("changes/"), std::string("snapshot_index/church/"),
                                std::string("snapshot_parts/"), std::string("admin_keys/"));
    INFO(under);
    Folder f;
    // Of a change file, one let go of too.
    f.folder->write(Numbered::Changes, "church", 3, "change three");
    f.folder->drop_changes_through("church", 2);
    const auto folder = under == "members/" || under == "changes/" ? f.root / fs::path(under).parent_path() / "church"
                                                                   : f.root / fs::path(under).parent_path();
    const auto read_only = [&](seventhslide::sync::SyncStore& store) {
        auto out = calls_under(store, f, under);
        if (under == "changes/") {
            out.push_back(outcome([&] { store.write(Numbered::Changes, "church", 2, "two again"); }));
        }
        return out;
    };
    std::vector<std::string> faulted;
    {
        const auto takes_none = f.plan->scoped(
            {.ops = {StoreOp::Write, StoreOp::WriteSnapshot, StoreOp::WritePart, StoreOp::WriteAdminKey,
                     StoreOp::SetAside, StoreOp::SetAsideSnapshot, StoreOp::SetAsidePart, StoreOp::RemoveSnapshot,
                     StoreOp::RemovePart, StoreOp::DropChangesThrough},
             .under = under,
             .fault = Fault::WriteFails});
        faulted = read_only(f.store);
    }
    fs::permissions(folder, fs::perms::owner_read | fs::perms::owner_exec);
    const auto restore = qScopeGuard([&] { fs::permissions(folder, fs::perms::owner_all); });
    if (std::ofstream(folder / "probe").is_open() || ::geteuid() == 0) {
        SKIP("Permissions do not stop this user from writing in a folder");
    }
    const auto real = read_only(*f.folder);
    fs::permissions(folder, fs::perms::owner_all);
    CHECK(faulted == real);
}
#endif
