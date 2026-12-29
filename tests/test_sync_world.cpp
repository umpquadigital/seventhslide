// Worlds of computers syncing over the real connections (sync_world.hpp):
// the script a seed draws, the judge on states made by hand, two worlds
// written by hand that must end in step, and, hidden, many seeded worlds.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/link.hpp>
#include <seventhslide/link/peer.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/sync_pass.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "fault_store.hpp"
#include "random_edits.hpp"
#include "sync_world.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QDateTime>
#include <QObject>

#include <algorithm>
#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace seventhslide::test::world;
using seventhslide::db::Database;
using seventhslide::sync::FolderStore;
using seventhslide::test::Call;
using seventhslide::test::Fault;
using seventhslide::test::StoreOp;
using seventhslide::test::StoreRole;
using seventhslide::test::scaled;
using seventhslide::test::wait_until;
namespace order = seventhslide::test::order;

namespace {

// ---- States made by hand ----

/// A time ``ms`` after a fixed start.
Time at(int ms)
{
    static const auto start = std::chrono::steady_clock::now();
    return start + std::chrono::milliseconds(ms);
}

/// Where computer ``name`` keeps the library's store.
std::filesystem::path store_of(const std::string& name)
{
    return seventhslide::library::sync_root("/world/" + name + "/library-1");
}

/// Three live members in step: the founder (m0) wrote two change files,
/// node1 (m1) one, node2 (m2) none; each holds every file, whole.
WorldState in_step()
{
    WorldState s;
    for (const auto& [name, machine] : std::vector<std::pair<std::string, std::string>>{
             {"founder", "m0"}, {"node1", "m1"}, {"node2", "m2"}}) {
        NodeRead n;
        n.name = name;
        n.machine = machine;
        n.holds = true;
        n.live = true;
        n.joined = true;
        n.words = "Up to date.";
        n.applied = {{"m0", 2}, {"m1", 1}};
        for (const auto* path : {"changes/m0/1", "changes/m0/2", "changes/m1/1", "members/m0/1", "members/m1/1",
                                 "members/m2/1", "log/m0/1", "admin_keys/ab12"}) {
            n.store.files[path] = true;
        }
        order::LibraryState library;
        library.values[{order::Aspect::Rows, "songs", "1"}] = "Amazing Grace";
        n.library = library;
        s.nodes.push_back(n);
        Life life;
        life.name = name;
        life.hello = "hello-" + name;
        life.machines = {machine};
        s.lives.push_back(life);
        s.listed[machine] = {false, seventhslide::sync::k_all_files, true};
    }
    return s;
}

/// A call of a store that ended, at ``ms``.
Call call(StoreOp op, const std::string& path, const std::string& node, int ms, std::optional<Fault> fault = {},
          StoreRole role = StoreRole::Library)
{
    Call c;
    c.op = op;
    c.path = path;
    c.root = store_of(node);
    c.store = role;
    c.begun = at(ms);
    c.ended = at(ms + 1);
    c.over = true;
    c.fault = fault;
    if (fault == Fault::Vanished) {
        c.threw = "gone";
    }
    return c;
}

/// ``in_step``, but the founder applied a third change file it wrote,
/// which node1 got too, and no store holds it now: node1 and node2 lack
/// it, with nothing else wrong.
WorldState third_gone()
{
    auto s = in_step();
    s.nodes[0].applied["m0"] = 3;
    s.lives[0].calls.push_back(call(StoreOp::Write, "changes/m0/3", "founder", 10));
    s.lives[1].calls.push_back(call(StoreOp::Write, "changes/m0/3", "node1", 20, {}, StoreRole::Link));
    return s;
}

bool finds(const std::vector<Finding>& findings, Cause cause, const std::string& node, const std::string& what = {})
{
    return std::ranges::any_of(findings, [&](const Finding& f) {
        return f.cause == cause && f.node == node && (what.empty() || f.what == what);
    });
}

std::string said(const std::vector<Finding>& findings)
{
    std::string out;
    for (const auto& f : findings) {
        out += cause_name(f.cause) + " (" + f.node + " " + f.what + ": " + f.detail + ")"
               + (f.explained ? " explained" : "") + "\n";
    }
    return out.empty() ? "nothing" : out;
}

/// How a finding seen in ``rounds`` (of ``count`` rounds) and, or not, in
/// the drop is classed.
Judged seen_in(const std::set<int>& rounds, bool drop, int count = 3)
{
    const Finding f{Cause::StoresDiffer, "node1", "changes/m0/2", "", false};
    std::vector<std::vector<Finding>> all(static_cast<std::size_t>(count));
    for (const int r : rounds) {
        all[static_cast<std::size_t>(r)].push_back(f);
    }
    const auto judged = classify(all, drop ? std::vector<Finding>{f} : std::vector<Finding>{});
    REQUIRE(judged.size() == 1);
    return judged.front();
}

/// A world's library report, in words.
std::string described(const seventhslide::link::LibrarySync::Report& r)
{
    std::ostringstream out;
    out << "arrived " << r.arrived << ", shared " << r.shared << ", holds {";
    for (const auto& [m, n] : r.held) {
        out << " " << m << ":" << n;
    }
    out << " }, files applied " << r.files_applied << ", waits for " << r.waits.size() << ", refused "
        << r.refused.size() << ", problem \"" << r.problem << "\", last sync "
        << r.last_sync.toString(Qt::ISODateWithMs).toStdString();
    return out.str();
}

}  // namespace

TEST_CASE("A world's script is the seed's alone", "[world]")
{
    const WorldConfig config;
    const auto a = make_script(17, config);
    CHECK(to_string(a) == to_string(make_script(17, config)));
    CHECK(to_string(a) != to_string(make_script(18, config)));
    CHECK(edit_seed(17, 3) == edit_seed(17, 3));
    CHECK(edit_seed(17, 3) != edit_seed(17, 4));
    CHECK(edit_seed(17, 3) != edit_seed(18, 3));

    std::set<EventKind> kinds;
    for (unsigned seed = 1; seed <= 40; ++seed) {
        const auto s = make_script(seed, config);
        INFO(to_string(s));
        CHECK(s.nodes >= 3);
        CHECK(s.nodes <= 5);
        CHECK(s.snapshot_after >= 2);
        CHECK(s.snapshot_after <= 6);
        REQUIRE(static_cast<int>(s.events.size()) >= config.events);
        for (std::size_t i = 0; i < s.events.size(); ++i) {
            const auto& e = s.events[i];
            kinds.insert(e.kind);
            CHECK(std::set<int>{0, 30, 200, 1000}.contains(e.gap_ms));
            CHECK_FALSE(e.wait);
            const auto stops = [](const Event& one) {
                return one.kind == EventKind::Fault
                       && (one.fault == FaultKind::LandedThenFails || one.fault == FaultKind::StopsAtCall);
            };
            if (stops(e)) {
                // The process stopped: the next event starts it again.
                REQUIRE(i + 1 < s.events.size());
                CHECK(s.events[i + 1].kind == EventKind::Restart);
                CHECK(s.events[i + 1].target == -1);
            } else if (i == 0 || !stops(s.events[i - 1])) {
                CHECK(e.target >= 0);
            }
            if (e.kind == EventKind::Fault) {
                CHECK(e.chance >= 1);
                CHECK(e.chance <= 100);
                CHECK(e.lasting >= 1);
                CHECK(e.lasting <= 3);
            }
        }
    }
    CHECK(kinds.size() == 17);

    WorldConfig calm;
    calm.nodes = 4;
    calm.faults = false;
    calm.events = 25;
    for (unsigned seed = 1; seed <= 20; ++seed) {
        const auto s = make_script(seed, calm);
        CHECK(s.nodes == 4);
        CHECK(s.events.size() == 25);
        CHECK(std::ranges::none_of(
            s.events, [](const Event& e) { return e.kind == EventKind::Fault || e.kind == EventKind::Heal; }));
    }
}

TEST_CASE("The judge finds each cause", "[world]")
{
    SECTION("a state in step finds nothing")
    {
        const auto s = in_step();
        INFO(said(judge(s)));
        CHECK(judge(s).empty());
        CHECK(lost_to_fault(s).empty());
    }
    SECTION("a store lacking a counted file another holds, above what it let go of")
    {
        auto s = in_step();
        s.nodes[2].store.files.erase("changes/m0/2");
        INFO(said(judge(s)));
        CHECK(finds(judge(s), Cause::StoresDiffer, "node2", "changes/m0/2"));
        s.nodes[2].store.dropped_through["m0"] = 2;
        CHECK(judge(s).empty());
        // A copy not whole is not held.
        s = in_step();
        s.nodes[1].store.files["log/m0/1"] = false;
        CHECK(finds(judge(s), Cause::StoresDiffer, "node1", "log/m0/1"));
        // But for a change file it had applied, or a locked admin key, damaged on its
        // disk since.
        for (const auto* path : {"admin_keys/ab12", "changes/m0/2"}) {
            s = in_step();
            s.nodes[1].store.files[path] = false;
            CHECK(finds(judge(s), Cause::StoresDiffer, "node1", path));
            seventhslide::test::Touched damaged;
            damaged.path = path;
            damaged.fault = Fault::Damaged;
            s.lives[1].touched.push_back(damaged);
            if (path == std::string_view("admin_keys/ab12")) {
                // The admin's work there is to say so.
                CHECK(finds(judge(s), Cause::StoresDiffer, "node1", path));
                s.nodes[1].store.says_key_damaged = true;
                // And another is to have it whole.
                auto alone = s;
                for (auto& n : alone.nodes) {
                    if (n.name != "node1") {
                        n.store.files.erase(path);
                    }
                }
                CHECK(finds(judge(alone), Cause::StoresDiffer, "node1", path));
            }
            CHECK(judge(s).empty());
        }
        s.nodes[1].applied["m0"] = 1;
        CHECK(finds(judge(s), Cause::StoresDiffer, "node1", "changes/m0/2"));
        // A removed computer's files past what it keeps are not judged.
        s = in_step();
        s.nodes[0].store.files["changes/m1/2"] = true;
        CHECK(finds(judge(s), Cause::StoresDiffer, "node1", "changes/m1/2"));
        s.listed["m1"].files_kept = 1;
        CHECK_FALSE(finds(judge(s), Cause::StoresDiffer, "node1"));
        // A snapshot counts while its writer may write; a log entry while its
        // computer may, under any machine id it held.
        s = in_step();
        s.nodes[0].store.files["snapshot_index/m9/3"] = true;
        s.nodes[0].store.files["log/m9/1"] = true;
        s.listed["m9"] = {false, seventhslide::sync::k_all_files, true};
        CHECK(finds(judge(s), Cause::StoresDiffer, "node1", "snapshot_index/m9/3"));
        CHECK(finds(judge(s), Cause::StoresDiffer, "node2", "log/m9/1"));
        s.listed["m9"].removed = true;
        INFO(said(judge(s)));
        CHECK(judge(s).empty());
        s.lives[2].machines.push_back("m9");
        CHECK(finds(judge(s), Cause::StoresDiffer, "node1", "log/m9/1"));
        CHECK_FALSE(finds(judge(s), Cause::StoresDiffer, "node1", "snapshot_index/m9/3"));
    }
    SECTION("what a viewer, and a computer with a snapshot as good, does without")
    {
        auto s = in_step();
        s.nodes[2].store.files.erase("admin_keys/ab12");
        CHECK(finds(judge(s), Cause::StoresDiffer, "node2", "admin_keys/ab12"));
        s.listed["m2"].editor = false;
        INFO(said(judge(s)));
        CHECK(judge(s).empty());
        s = in_step();
        s.nodes[0].store.files["snapshot_index/m1/3"] = true;
        s.nodes[0].store.snapshot_files["snapshot_index/m1/3"] = {{"m0", 2}, {"m1", 1}};
        for (const int i : {1, 2}) {
            s.nodes[i].store.files["snapshot_index/m0/3"] = true;
            s.nodes[i].store.snapshot_files["snapshot_index/m0/3"] = {{"m0", 2}, {"m1", 1}};
        }
        INFO(said(judge(s)));
        CHECK(judge(s).empty());
        s.nodes[2].store.snapshot_files["snapshot_index/m0/3"] = {{"m0", 3}};
        CHECK(finds(judge(s), Cause::StoresDiffer, "node2", "snapshot_index/m1/3"));
        CHECK_FALSE(finds(judge(s), Cause::StoresDiffer, "node1"));
        // One that lacks a part, or whose writer is removed, is not as good.
        s.nodes[2] = s.nodes[1];
        s.nodes[2].name = "node2";
        s.nodes[2].machine = "m2";
        CHECK(judge(s).empty());
        s.nodes[2].store.snapshot_parts["snapshot_index/m0/3"] = {"5e1f"};
        CHECK(finds(judge(s), Cause::StoresDiffer, "node2", "snapshot_index/m1/3"));
        CHECK_FALSE(finds(judge(s), Cause::StoresDiffer, "node1"));
        s.nodes[2].store.files["snapshot_parts/5e1f"] = true;
        CHECK_FALSE(finds(judge(s), Cause::StoresDiffer, "node2"));
        s.listed["m0"].removed = true;
        CHECK(finds(judge(s), Cause::StoresDiffer, "node2", "snapshot_index/m1/3"));
    }
    SECTION("what an editor held is not held by all")
    {
        auto s = in_step();
        s.kept = {{"m0", 2}, {"m1", 1}};
        s.songs = {{"song", {"edit 4 of node1", {"m1"}, "Edit 4"}}};
        for (auto& n : s.nodes) {
            n.songs = {{"song", "Edit 4"}};
        }
        INFO(said(judge(s)));
        CHECK(judge(s).empty());
        s.nodes[2].songs.clear();
        CHECK(finds(judge(s), Cause::Lost, "node2", "edit 4 of node1"));
        s.nodes[2].songs = {{"song", "Edit 3"}};
        CHECK(finds(judge(s), Cause::Lost, "node2", "edit 4 of node1"));
        s.songs["song"].title.clear();  // it may not have been sent
        CHECK(judge(s).empty());
        s.nodes[2].songs = {{"song", "Edit 4"}};
        // Lost by all alike: nothing differs, and it is found all the same.
        s.kept["m1"] = 2;
        for (const auto* node : {"founder", "node1", "node2"}) {
            CHECK(finds(judge(s), Cause::Lost, node, "m1"));
            CHECK_FALSE(finds(judge(s), Cause::AppliedDiffer, node));
        }
        // But not what the founder's list says does not count.
        s.listed["m1"].files_kept = 1;
        CHECK_FALSE(finds(judge(s), Cause::Lost, "node2"));
    }
    SECTION("a computer that waits, or says nothing of it, or never comes to rest")
    {
        auto s = in_step();
        s.nodes[1].words = "Waiting for 4 media file(s).";
        s.nodes[1].missing = {"images/a.png"};
        CHECK(judge(s).empty());
        s.nodes[2].media = {"images/a.png"};
        CHECK(finds(judge(s), Cause::Waits, "node1", "images/a.png"));
        s.nodes[1].words = "Waiting for the other computers.";
        CHECK(finds(judge(s), Cause::Waits, "node1"));
        s = in_step();
        s.silent["node2"] = "Up to date.";
        CHECK(finds(judge(s), Cause::Waits, "node2", "said nothing"));
        s = in_step();
        s.never_still["founder"] = "a sync every look";
        CHECK(finds(judge(s), Cause::NeverStill, "founder"));
    }
    SECTION("a signage machine with another list, or more than the list")
    {
        auto s = in_step();
        for (auto& n : s.nodes) {
            n.store.entries = {{"one", "m0/1"}, {"two", "m2/1"}};
        }
        auto& sign = s.nodes[2];
        sign.list_only = true;
        sign.joined = false;
        std::erase_if(sign.store.files, [](const auto& file) { return !file.first.starts_with("members/"); });
        INFO(said(judge(s)));
        CHECK(judge(s).empty());
        sign.more_than_the_list = true;
        CHECK(finds(judge(s), Cause::ListWrong, "node2", "more than the list"));
        sign.more_than_the_list = false;
        sign.store.entries.erase("two");
        CHECK(finds(judge(s), Cause::ListWrong, "node2", "another list"));
    }
    SECTION("change files every store let go of, applied by none of its snapshots")
    {
        auto s = in_step();
        for (auto& n : s.nodes) {
            n.store.files.erase("changes/m0/1");
            n.store.files.erase("changes/m0/2");
            n.store.dropped_through["m0"] = 2;
        }
        s.nodes[2].applied["m0"] = 1;
        auto found = judge(s);
        INFO(said(found));
        CHECK(finds(found, Cause::LetGoNeeded, "node2", "changes/m0/2"));
        // Not said again as files applied that differ.
        CHECK_FALSE(finds(found, Cause::AppliedDiffer, "node2"));
        s.nodes[2].store.snapshot_files["snapshot_index/m0/3"] = {{"m0", 2}, {"m1", 1}};
        CHECK(judge(s).empty() == false);  // applied still differs
        CHECK_FALSE(finds(judge(s), Cause::LetGoNeeded, "node2"));
    }
    SECTION("files applied that differ, or left to send, apply or wait on")
    {
        auto s = in_step();
        s.nodes[2].applied["m0"] = 1;
        CHECK(finds(judge(s), Cause::AppliedDiffer, "node2", "m0"));
        s = in_step();
        s.nodes[1].unsent = true;
        CHECK(finds(judge(s), Cause::AppliedDiffer, "node1", "unsent"));
        s = in_step();
        s.nodes[1].refused = {"m0"};
        CHECK(finds(judge(s), Cause::AppliedDiffer, "node1", "refused"));
        s = in_step();
        s.nodes[1].waits = {"m0"};
        CHECK(finds(judge(s), Cause::AppliedDiffer, "node1", "waits"));
        // Only once the stores are alike.
        s.nodes[0].store.files.erase("log/m0/1");
        CHECK_FALSE(finds(judge(s), Cause::AppliedDiffer, "node1"));
    }
    SECTION("a member not joined")
    {
        auto s = in_step();
        s.nodes[2].joined = false;
        CHECK(finds(judge(s), Cause::NotJoined, "node2"));
    }
    SECTION("records that differ, the counter never compared")
    {
        auto s = in_step();
        s.nodes[2].library->values[{order::Aspect::Rows, "songs", "1"}] = "Amazing grace";
        CHECK(finds(judge(s), Cause::RecordsDiffer, "node2"));
        s = in_step();
        s.nodes[2].state.records[{"songs", "1"}].touches = {{"m0", 1}};
        CHECK(finds(judge(s), Cause::RecordsDiffer, "node2", "state"));
        // Each two compared, not only each against the first.
        s = in_step();
        s.nodes[1].library->values[{order::Aspect::Rows, "songs", "1"}] = "Amazing grace";
        CHECK(finds(judge(s), Cause::RecordsDiffer, "node1"));
        CHECK(finds(judge(s), Cause::RecordsDiffer, "node2"));
        s = in_step();
        s.nodes[0].library->values[{order::Aspect::Counter, "-", "-"}] = "42";
        s.nodes[1].library->values[{order::Aspect::Counter, "-", "-"}] = "41";
        s.nodes[2].library->values[{order::Aspect::Counter, "-", "-"}] = "40";
        // What the judge is given does differ: in the counter alone.
        REQUIRE(order::compare(*s.nodes[0].library, *s.nodes[1].library).size() == 1);
        INFO(said(judge(s)));
        CHECK(judge(s).empty());
    }
    SECTION("trouble, a problem or a library not held, after the heal")
    {
        auto s = in_step();
        s.nodes[1].trouble = "A change file could not be kept";
        CHECK(finds(judge(s), Cause::TroubleLeft, "node1"));
        s = in_step();
        s.nodes[1].problem = "The member list could not be read";
        CHECK(finds(judge(s), Cause::TroubleLeft, "node1"));
        s = in_step();
        s.nodes[2].live = false;
        s.nodes[2].holds = false;
        s.nodes[2].not_held = true;
        CHECK(finds(judge(s), Cause::TroubleLeft, "node2"));
    }
    SECTION("what was thrown, and a world never quiet")
    {
        auto s = in_step();
        s.thrown.push_back({7, "A sync folder could not be read"});
        CHECK(finds(judge(s), Cause::ThrownOutOfLoop, "", "event 7"));
        s = in_step();
        s.never_quiet["node1"] = "link (1 peer(s): hello-node2)";
        CHECK(finds(judge(s), Cause::NeverQuiet, "node1"));
    }
    SECTION("the founder's list unreadable, so nobody is live")
    {
        auto s = in_step();
        s.list_unreadable = "This library's list of computers can't be read on this computer now.";
        s.listed.clear();
        for (auto& n : s.nodes) {
            n.live = false;
        }
        INFO(said(judge(s)));
        CHECK(finds(judge(s), Cause::FounderListUnreadable, "founder"));
        CHECK_FALSE(judge(s).front().explained);
        // Its disk lost an entry: explained once no other computer has it whole.
        seventhslide::test::Touched lost;
        lost.path = "members/m0/9";
        lost.fault = Fault::Damaged;
        s.lives[0].touched.push_back(lost);
        s.nodes[0].store.unreadable = s.list_unreadable;
        CHECK(judge(s).front().explained);
        s.nodes[1].store.files[lost.path] = true;
        CHECK_FALSE(judge(s).front().explained);
        // Nor where another's cannot be read either: it may have it.
        s.nodes[1].store.files.erase(lost.path);
        s.nodes[1].store.unreadable = "Permission denied";
        CHECK_FALSE(judge(s).front().explained);
    }
    SECTION("a computer that holds the library and is not on the founder's list")
    {
        auto s = in_step();
        s.nodes[2].live = false;
        s.nodes[2].unlisted = true;
        CHECK(finds(judge(s), Cause::NotJoined, "node2"));
        CHECK_FALSE(judge(s).front().explained);
        // Its disk lost the entry it joined by.
        seventhslide::test::Touched lost;
        lost.path = "members/m2/1";
        lost.fault = Fault::Damaged;
        s.never_quiet["node2"] = "no ready connection to a live member";
        CHECK_FALSE(judge(s).front().explained);
        s.lives[2].touched.push_back(lost);
        CHECK(std::ranges::all_of(judge(s), &Finding::explained));
        s.never_quiet["node2"] = "the library";
        CHECK_FALSE(std::ranges::all_of(judge(s), &Finding::explained));
    }
    SECTION("told to join again for nothing, or without a snapshot and not saying why")
    {
        auto s = in_step();
        s.told_wrongly["node1"] = "put back";
        CHECK(finds(judge(s), Cause::Waits, "node1", "told to join again"));
        s = in_step();
        s.nodes[0].words = "Waiting for 1 media file(s).";
        CHECK(judge(s).empty());
        s.nodes[0].snapshot_problem = "No snapshot could be written.";
        CHECK(finds(judge(s), Cause::Waits, "founder", "no snapshot"));
    }
    SECTION("a connection closed on a store's error")
    {
        auto s = in_step();
        s.lives[2].closes = {"dropped", "A change file could not be read: /world/node2/x"};
        CHECK(finds(judge(s), Cause::ClosedOnStore, "node2"));
        s.lives[2].closes = {"dropped", "No answer in time"};
        CHECK(judge(s).empty());
    }
    SECTION("a Bad refusal of what an honest member wrote")
    {
        auto s = in_step();
        s.lives[1].refusals.push_back({at(100), "change/m0/2", "hello-founder"});
        CHECK(finds(judge(s), Cause::RefusedHonest, "node1", "changes/m0/2"));
        const auto touched = [&](StoreRole role, Fault fault, int ms) {
            auto t = s;
            t.lives[0].touched.push_back({store_of("founder"), "changes/m0/2", StoreOp::Read, fault, role, at(ms)});
            return judge(t);
        };
        // A short read the founder's link sent: not the gate's fault.
        CHECK(touched(StoreRole::Link, Fault::MisRead, 50).empty());
        CHECK(touched(StoreRole::Link, Fault::Vanished, 50).empty());
        // A short read on the library's thread does not change what the link
        // sent; a file damaged on the disk does, whoever read it.
        CHECK(finds(touched(StoreRole::Library, Fault::MisRead, 50), Cause::RefusedHonest, "node1"));
        CHECK(touched(StoreRole::Library, Fault::Damaged, 50).empty());
        // Only before the refusal, on the same connection.
        CHECK(finds(touched(StoreRole::Link, Fault::MisRead, 150), Cause::RefusedHonest, "node1"));
        s.lives[1].closed_at.push_back(at(75));
        CHECK(finds(touched(StoreRole::Link, Fault::MisRead, 50), Cause::RefusedHonest, "node1"));
        CHECK(touched(StoreRole::Link, Fault::Damaged, 50).empty());
        s.lives[1].closed_at.clear();
        // Of a writer not on the list: not judged.
        s = in_step();
        s.lives[1].refusals.push_back({at(100), "change/m9/1", "hello-founder"});
        CHECK(judge(s).empty());
        // The log of one that is a viewer now is refused by right, its changes
        // from before are not.
        s = in_step();
        s.lives[1].refusals.push_back({at(100), "log/m0/1", "hello-founder"});
        CHECK(finds(judge(s), Cause::RefusedHonest, "node1", "log/m0/1"));
        s.listed["m0"].editor = false;
        CHECK_FALSE(finds(judge(s), Cause::RefusedHonest, "node1"));
        s.lives[1].refusals.push_back({at(100), "change/m0/2", "hello-founder"});
        CHECK(finds(judge(s), Cause::RefusedHonest, "node1", "changes/m0/2"));
        // What one made an editor on the way wrote may come before the list that says so,
        // but is refused for nothing else.
        s = in_step();
        s.made_editors.insert("m0");
        s.lives[1].refusals.push_back({at(100), "log/m0/1", "hello-founder",
                                       "A shared log entry was refused: it is from a computer that may not write to "
                                       "this library."});
        s.lives[1].refusals.push_back({at(100), "snapshot/m0/3", "hello-founder",
                                       "A sync snapshot was refused: it is from a computer that may not write "
                                       "snapshots of this library."});
        CHECK(judge(s).empty());
        s.lives[1].refusals.front().why = "A shared log entry was refused: it belongs to another library.";
        CHECK(finds(judge(s), Cause::RefusedHonest, "node1", "log/m0/1"));
        // Every other refusal (not yet, out of order) is counted, not judged.
        s = in_step();
        s.lives[1].refused = 4;
        CHECK(judge(s).empty());
    }
    SECTION("a computer still waiting on its list is not judged, and is said; a left one is not live")
    {
        auto s = in_step();
        s.nodes[2].store.files.erase("changes/m0/2");
        s.nodes[2].joined = false;
        s.nodes[2].still_waiting_on_list = true;
        INFO(said(judge(s)));
        CHECK(judge(s).empty());
        const auto noted = notes(s);
        CHECK(std::ranges::any_of(
            noted, [](const std::string& n) { return n.starts_with("still waiting on its list in round 0: node2"); }));

        s = in_step();
        NodeRead left;
        left.name = "node3";
        s.nodes.push_back(left);
        Life life;
        life.name = "node3";
        life.hello = "hello-node3";
        life.machines = {"m3"};
        s.lives.push_back(life);
        // Its leave never reached the founder's list: said, not judged.
        s.listed["m3"] = {false, seventhslide::sync::k_all_files, true};
        s.nodes.back().leaves_lost = {"m3"};
        CHECK(judge(s).empty());
        CHECK(std::ranges::any_of(notes(s), [](const std::string& n) {
            return n == "leave that never arrived: node3 (m3)";
        }));
    }
    SECTION("files lost to faults explain what lacks them")
    {
        // Each copy of the founder's third file read gone or damaged.
        auto s = third_gone();
        s.lives[0].calls.push_back(call(StoreOp::Read, "changes/m0/3", "founder", 30, Fault::Vanished));
        s.lives[1].calls.push_back(call(StoreOp::Read, "changes/m0/3", "node1", 40, Fault::Damaged, StoreRole::Link));
        auto lost = lost_to_fault(s);
        REQUIRE(lost.size() == 1);
        CHECK(lost.front().path == "changes/m0/3");
        CHECK(lost.front().ended_by.size() == 2);
        auto found = judge(s);
        INFO(said(found));
        CHECK(finds(found, Cause::AppliedDiffer, "node1", "m0"));
        CHECK(finds(found, Cause::AppliedDiffer, "node2", "m0"));
        CHECK(std::ranges::all_of(found, [](const Finding& f) { return f.explained; }));

        // Damaged, then set aside by the engine: the fault ended it.
        s = third_gone();
        s.lives[0].calls.push_back(call(StoreOp::Read, "changes/m0/3", "founder", 30, Fault::Vanished));
        s.lives[1].calls.push_back(call(StoreOp::Read, "changes/m0/3", "node1", 40, Fault::Damaged));
        s.lives[1].calls.push_back(call(StoreOp::SetAside, "changes/m0/3", "node1", 50));
        CHECK(lost_to_fault(s).size() == 1);

        const auto product_ended = [&](const std::vector<Call>& node1) {
            auto t = third_gone();
            t.lives[0].calls.push_back(call(StoreOp::Read, "changes/m0/3", "founder", 30, Fault::Vanished));
            t.lives[1].calls.insert(t.lives[1].calls.end(), node1.begin(), node1.end());
            INFO(said(judge(t)));
            CHECK(lost_to_fault(t).empty());
            CHECK(finds(judge(t), Cause::AppliedDiffer, "node1", "m0"));
            CHECK(std::ranges::none_of(judge(t), [](const Finding& f) { return f.explained; }));
        };
        // A set-aside a fault turned into a removal.
        product_ended({call(StoreOp::SetAside, "changes/m0/3", "node1", 40, Fault::Vanished)});
        // Let go of by number.
        {
            auto drop = call(StoreOp::DropChangesThrough, "changes/m0/dropped", "node1", 40);
            drop.through = 3;
            product_ended({drop});
        }
        // A short read, then the engine set the whole copy aside.
        product_ended({call(StoreOp::Read, "changes/m0/3", "node1", 40, Fault::MisRead),
                       call(StoreOp::SetAside, "changes/m0/3", "node1", 50)});
        // Its library let go of after a leave.
        {
            auto t = third_gone();
            t.lives[0].calls.push_back(call(StoreOp::Read, "changes/m0/3", "founder", 30, Fault::Vanished));
            t.lives[1].let_go.emplace_back("/world/node1/library-1", at(40));
            CHECK(lost_to_fault(t).empty());
        }
        // A copy not whole that no Damaged touched.
        {
            auto t = third_gone();
            t.lives[0].calls.push_back(call(StoreOp::Read, "changes/m0/3", "founder", 30, Fault::Vanished));
            t.nodes[1].store.files["changes/m0/3"] = false;
            CHECK(lost_to_fault(t).empty());
        }
        // A copy no Write made.
        {
            auto t = third_gone();
            t.lives[0].calls.push_back(call(StoreOp::Read, "changes/m0/3", "founder", 30, Fault::Vanished));
            t.lives[1].calls.push_back(call(StoreOp::Read, "changes/m0/3", "node1", 40, Fault::Damaged));
            t.lives[2].calls.push_back(call(StoreOp::Read, "changes/m0/3", "node2", 50, Fault::Vanished));
            CHECK(lost_to_fault(t).empty());
        }
        // A write that failed made no copy: the other ended by a fault.
        {
            auto t = third_gone();
            t.lives[0].calls.push_back(call(StoreOp::Read, "changes/m0/3", "founder", 30, Fault::Vanished));
            t.lives[1].calls.push_back(call(StoreOp::Read, "changes/m0/3", "node1", 40, Fault::Vanished));
            auto failed = call(StoreOp::Write, "changes/m0/3", "node2", 50, Fault::WriteFails);
            failed.threw = "could not be written";
            t.lives[2].calls.push_back(failed);
            CHECK(lost_to_fault(t).size() == 1);
        }
    }
    SECTION("each rule of the rounds, and the patterns named")
    {
        CHECK(seen_in({0, 1, 2}, true).seen == Seen::End);
        CHECK(seen_in({2}, true).seen == Seen::End);
        // {0, D}
        CHECK(seen_in({0}, true).seen == Seen::AfterDrop);
        CHECK(seen_in({}, true).seen == Seen::AfterDrop);
        CHECK(seen_in({0, 1, 2}, false).seen == Seen::StallUntilReconnect);
        CHECK(seen_in({1, 2}, false).seen == Seen::StallUntilReconnect);
        CHECK(seen_in({2, 3}, false, 4).seen == Seen::StallUntilReconnect);
        // {0, 1}
        CHECK(seen_in({0, 1}, false).seen == Seen::StallUntilNudge);
        CHECK(seen_in({0}, false).seen == Seen::StallUntilNudge);
        // {1}, {0, 2}, {L}
        CHECK(seen_in({1}, false).seen == Seen::Flapping);
        CHECK(seen_in({0, 2}, false).seen == Seen::Flapping);
        CHECK(seen_in({2}, false).seen == Seen::Flapping);
        CHECK(seen_in({0, 1, 3}, false, 4).seen == Seen::Flapping);
        // From round 0, gone before L, but not in every round between.
        CHECK(seen_in({0, 2}, false, 4).seen == Seen::Flapping);
        const auto j = seen_in({0, 1}, false);
        CHECK(j.rounds == std::vector<int>{0, 1});
        CHECK_FALSE(j.in_drop);

        // A finding whose detail changes is one finding.
        const Finding a{Cause::NeverQuiet, "node1", "", "link (1 peer(s))", false};
        const Finding b{Cause::NeverQuiet, "node1", "", "the library", false};
        const auto judged = classify({{a}, {b}, {}}, {});
        REQUIRE(judged.size() == 1);
        CHECK(judged.front().seen == Seen::StallUntilNudge);
        CHECK(judged.front().finding.detail == "the library");
        // One seen nowhere is none.
        CHECK(classify({{}, {}, {}}, {}).empty());
    }
    SECTION("a library's problem said as its list unreadable, by member_list's own words")
    {
        // A real read of a list whose folder will not list.
        const seventhslide::test::TempDir dir;
        auto plan = std::make_shared<seventhslide::test::FaultPlan>();
        const auto scope = seventhslide::test::unlistable(*plan, "members/");
        const auto store = seventhslide::test::faulty(plan)(std::make_shared<FolderStore>(dir.path), StoreRole::Library);
        const auto read = seventhslide::sync::member_list(*store, "a-library");
        REQUIRE(read.now() == nullptr);
        INFO(read.unreadable());
        CHECK(list_unreadable_problem(read.unreadable()));
        CHECK_FALSE(list_unreadable_problem("A sync member list entry could not be written: members/m0/1"));
        CHECK_FALSE(list_unreadable_problem(""));
        plan->clear();
    }
    SECTION("each name a connection gives a file, as its store's path")
    {
        CHECK(store_path("change/m0/3") == "changes/m0/3");
        CHECK(store_path("member/m0/1") == "members/m0/1");
        CHECK(store_path("log/m0/2") == "log/m0/2");
        CHECK(store_path("admin_key/ab12") == "admin_keys/ab12");
        CHECK(store_path("snapshot/m0/6") == "snapshot_index/m0/6");
        CHECK(store_path("part/0a1b") == "snapshot_parts/0a1b");
        CHECK(store_path("media/x.png") == "media/x.png");
    }
}

TEST_CASE("A small world, through a drop, a restart and failures, ends in step", "[world]")
{
    Script script;
    script.seed = 5;
    script.nodes = 3;
    script.config.nodes = 3;
    // Said before ctest's 300 s stop it, under the sanitizers too.
    script.config.deadline_ms = 200000;
    // Targets are taken among the computers each event can be done to.
    script.events = {
        {.kind = EventKind::Join, .target = 0, .wait = true},  // node1
        {.kind = EventKind::Join, .target = 0, .wait = true},  // node2
        {.kind = EventKind::Edit, .target = 0, .gap_ms = 200},
        {.kind = EventKind::Edit, .target = 1, .gap_ms = 200},
        {.kind = EventKind::Edit, .target = 2, .gap_ms = 200},
        // node1's member list cannot be listed until event 8.
        {.kind = EventKind::Fault, .target = 1, .gap_ms = 200, .lasting = 3, .fault = FaultKind::UnlistableMembers},
        {.kind = EventKind::Edit, .target = 1, .gap_ms = 200},
        // node2 cannot write a change file until event 10: neither one the
        // founder sends (event 8) nor its own (event 9).
        {.kind = EventKind::Fault,
         .target = 2,
         .gap_ms = 200,
         .lasting = 3,
         .fault = FaultKind::FolderPermission,
         .prefix = 0},
        {.kind = EventKind::Edit, .target = 0, .gap_ms = 200},
        {.kind = EventKind::Edit, .target = 2, .gap_ms = 1000},
        {.kind = EventKind::Drop, .target = 0, .gap_ms = 200},
        {.kind = EventKind::Edit, .target = 0, .gap_ms = 200},
        {.kind = EventKind::Restart, .target = 1, .gap_ms = 1000},
        {.kind = EventKind::ClockJump, .target = 2, .gap_ms = 200, .other = 0},
        {.kind = EventKind::Edit, .target = 1, .gap_ms = 200},
        {.kind = EventKind::Edit, .target = 2, .gap_ms = 200},
    };
    script.config.events = static_cast<int>(script.events.size());
    World world(script);
    world.found();
    const auto met = [&](int node, const std::function<bool(const Call&)>& matches) {
        const auto calls = world.host(node).faults().calls_made();
        return std::ranges::any_of(calls, matches);
    };
    // node1's library's own sync met the list it could not read.
    const auto list_met = [](const Call& c) {
        return c.store == StoreRole::Library && c.fault == Fault::Unreadable && c.path.starts_with("members/");
    };
    // node2's link could not keep a change file the founder sent.
    const auto keep_met = [](const Call& c) {
        return c.store == StoreRole::Link && c.op == StoreOp::Write && c.fault == Fault::WriteFails
               && c.path.starts_with("changes/") && !c.threw.empty();
    };
    for (std::size_t i = 0; i < script.events.size(); ++i) {
        REQUIRE(world.apply(i));
        // Each fault meets the code it is there for before it ends.
        if (i == 6) {
            REQUIRE(wait_until([&] { return met(1, list_met); }, world.left()));
        }
        if (i == 8) {
            REQUIRE(wait_until([&] { return met(2, keep_met); }, world.left()));
        }
    }
    const auto result = world.finish();
    std::string outcomes;
    for (const auto& o : result.outcomes) {
        outcomes += o + "\n";
    }
    INFO(outcomes);
    // Every event was done as written, and every join arrived.
    for (const auto& o : result.outcomes) {
        for (const char* not_done : {"skipped", "did not", "not arrived", "threw", "not held"}) {
            CHECK(o.find(not_done) == std::string::npos);
        }
    }
    CHECK(result.outcomes.size() == script.events.size());
    if (!result.judged.empty() || !result.thrown.empty() || !result.still_waiting_on_list.empty()) {
        FAIL(report({result}) << "\n" << result.trace);
    }
    std::cout << "A small world took " << result.took.count() << " ms\n";
}

TEST_CASE("Joining early, with no snapshot, after the others let go of their change files", "[world]")
{
    Script script;
    script.seed = 9;
    script.nodes = 2;
    script.config.nodes = 2;
    script.config.deadline_ms = 200000;
    // This test moves the joiner's clock itself, by a join's wait long enough
    // that time alone does not end it before the test does.
    script.config.move_join_clocks = false;
    script.config.join_wait_ms = 5000;
    // The founder lets go of what a snapshot holds after every sync, and writes
    // one once it holds what it was put online with and two edits.
    script.prune_every_sync = true;
    script.snapshot_after = 3;
    script.events = {
        {.kind = EventKind::Edit},
        {.kind = EventKind::Edit},
        {.kind = EventKind::Edit},
        {.kind = EventKind::Join},
    };
    script.config.events = static_cast<int>(script.events.size());
    World world(script);
    world.found();
    const auto uid = world.uid();
    auto& founder = world.host(0);
    auto& joiner = world.host(1);
    auto* at_founder = founder.library(uid);
    REQUIRE(at_founder != nullptr);
    REQUIRE(wait_until([&] { return at_founder->report().shared; }, world.left()));
    // Each edit sent, in a file of its own, then the founder's change files that
    // its snapshot holds let go of.
    const auto written = std::chrono::steady_clock::now();
    const auto root = *founder.root(uid);
    auto window = Database::open_file(seventhslide::library::database_file(root));
    for (std::size_t i = 0; i < 3; ++i) {
        REQUIRE(world.apply(i));
        REQUIRE(wait_until(
            [&] { return window.query_int("SELECT COUNT(*) FROM sync_outbox", 1) == 0 && !at_founder->busy(); },
            world.left()));
    }
    FolderStore store(seventhslide::library::sync_root(root));
    const auto machine = at_founder->machine();
    const auto snapshots = store.snapshots();
    REQUIRE(snapshots.size() == 1);
    const auto index = "snapshot_index/" + snapshots.front().machine + "/" + std::to_string(snapshots.front().files);
    REQUIRE(wait_until(
        [&] {
            if (store.dropped_through(machine) > 0) {
                return true;
            }
            if (!at_founder->busy()) {
                founder.node().sync_now();
            }
            return false;
        },
        world.left()));
    auto& plan = founder.faults();
    std::optional<Call> vouched;
    REQUIRE(wait_until(
        [&] {
            for (const auto& c : plan.calls_made()) {
                if (c.store == StoreRole::Link && c.op == StoreOp::ReadSnapshot && c.path == index && c.over
                    && c.begun >= written) {
                    vouched = c;
                    return true;
                }
            }
            return false;
        },
        world.left()));

    // The founder's link's reads of the snapshot wait from now on.
    const int index_held = plan.add({.ops = {StoreOp::ReadSnapshot}, .stores = {StoreRole::Link}, .fault = Fault::Held});
    const int parts_held = plan.add({.ops = {StoreOp::ReadPart}, .stores = {StoreRole::Link}, .fault = Fault::Held});
    std::optional<Time> ready_at;
    QObject::connect(&founder.node().link(), &seventhslide::link::Link::peer_ready, &founder.node(),
                     [&](seventhslide::link::Peer* peer) {
                         if (peer->machine() == joiner.hello() && !ready_at) {
                             ready_at = std::chrono::steady_clock::now();
                         }
                     });
    REQUIRE(world.apply(3));
    auto* at_joiner = joiner.library(uid);
    REQUIRE(at_joiner != nullptr);
    FolderStore at_joiner_store(seventhslide::library::sync_root(*joiner.root(uid)));
    // The joiner has the founder's list, the snapshot's read waits, and the
    // joiner has looked at its join's clock.
    const auto founded = [&] {
        try {
            return seventhslide::sync::read_members(at_joiner_store, uid).founded();
        } catch (const std::exception&) {
            return false;  // not whole yet
        }
    };
    REQUIRE(wait_until([&] { return plan.held() > 0 && joiner.join_looks() > 0 && founded(); }, world.left()));

    // The setup: what waits is the founder's read of the snapshot for the
    // joiner, which asked for it first; its list is founded; it has no
    // snapshot; the founder let go of its change files; it has not joined.
    const auto calls = plan.calls_made();
    const auto held = std::ranges::find_if(calls, [](const Call& c) { return c.fault == Fault::Held && !c.over; });
    REQUIRE(held != calls.end());
    INFO("held: " << seventhslide::test::op_name(held->op) << " " << held->path);
    CHECK(held->op == StoreOp::ReadSnapshot);
    CHECK(held->path == index);
    REQUIRE(ready_at.has_value());
    CHECK(held->begun >= *ready_at);
    // The first such line: with one joiner and one snapshot, the one this read
    // answers.
    const auto asked = world.logged([&](const std::string& line) {
        return line.starts_with("seventhslide.link: " + founder.hello() + " <- " + joiner.hello() + " want")
               && line.find("snapshots=") != std::string::npos;
    });
    REQUIRE(asked.has_value());
    CHECK(*asked <= held->begun);
    CHECK(plan.passed(index_held) == 0);
    CHECK(plan.passed(parts_held) == 0);
    REQUIRE(plan.held() > 0);
    REQUIRE(at_joiner_store.snapshots().empty());
    REQUIRE(store.dropped_through(machine) > 0);
    const auto before = described(at_joiner->report());

    // Its wait to join passes, again each time it looks. A sync may have ended before it was
    // connected to the founder: this is one after.
    const auto syncs = std::make_shared<int>(0);
    QObject::connect(at_joiner, &seventhslide::link::LibrarySync::turn_ended, [syncs] { ++*syncs; });
    int looks = joiner.join_looks();
    joiner.clock().advance(scaled(script.config.join_wait_ms));
    const bool joined = wait_until(
        [&] {
            const auto r = at_joiner->report();
            if (*syncs > 0 && r.end == seventhslide::sync::Outcome::End::Arriving) {
                return true;
            }
            if (joiner.join_looks() > looks) {
                looks = joiner.join_looks();
                joiner.clock().advance(scaled(script.config.join_wait_ms));
            }
            return false;
        },
        std::min(world.left(), scaled(60000)));
    const auto report_during = at_joiner->report();
    const auto during = described(report_during);
    const bool still_held = plan.held() > 0;
    const bool busy_during = joiner.node().link().busy();
    std::cout << "Early join, before its wait passed: " << before << "\n";
    std::cout << "Early join, while the snapshot was held: " << during << "; link busy " << busy_during
              << "; held on the thread its own read was: " << (held->thread == vouched->thread) << "\n";
    // It synced with nothing: nothing applied, not arrived, nothing wrong.
    REQUIRE(still_held);
    REQUIRE(joined);
    CHECK_FALSE(report_during.arrived);
    CHECK(report_during.files_applied == 0);
    CHECK(report_during.problem.empty());

    // Let go, settle, and judge.
    plan.remove(index_held);
    plan.remove(parts_held);
    plan.let_all();
    const auto result = world.finish();
    const auto after = described(at_joiner->report());
    std::cout << "Early join, after: " << after << "; snapshots " << at_joiner_store.snapshots().size()
              << ", took " << result.took.count() << " ms\n";
    CHECK(at_joiner->report().arrived);
    if (!result.judged.empty() || !result.thrown.empty() || !result.still_waiting_on_list.empty()) {
        FAIL(report({result}) << "\nduring: " << during << "\nafter: " << after << "\n" << result.trace);
    }
}

TEST_CASE("Worlds of computers, seeded", "[.world]")
{
    const auto first = static_cast<unsigned>(seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1));
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 30);
    const int cut = seventhslide::test::env_number("SEVENTHSLIDE_WORLD_EVENTS", 0);
    const int repeat = seventhslide::test::env_number("SEVENTHSLIDE_WORLD_REPEAT", 0);
    const bool trace = seventhslide::test::env_number("SEVENTHSLIDE_WORLD_TRACE", 0) == 1;
    // Given by ctest (tests/CMakeLists.txt), so a world that never ends says so
    // before ctest stops it.
    const int deadline = seventhslide::test::env_number("SEVENTHSLIDE_WORLD_DEADLINE_MS", 0);
    const auto script_of = [&](unsigned seed) {
        WorldConfig config;
        config.trace_always = trace;
        config.deadline_ms = deadline;
        auto s = make_script(seed, config);
        if (cut > 0 && static_cast<std::size_t>(cut) < s.events.size()) {
            s.events.resize(static_cast<std::size_t>(cut));
        }
        return s;
    };
    std::vector<SeedResult> results;
    for (int k = 0; k < seeds; ++k) {
        const auto seed = first + static_cast<unsigned>(k);
        const auto script = script_of(seed);
        World world(script);
        auto result = world.run();
        std::cout << "seed " << seed << ": " << result.counted().size() << " finding(s), "
                  << result.took.count() << " ms" << (result.not_judged ? ", NOT JUDGED" : "")
                  << (script.signage ? ", with a signage machine;" : ";");
        for (const auto& [kind, times] : result.done) {
            std::cout << " " << kind << " " << times;
        }
        std::cout << "\n";
        // What a seed that CI runs is there for (tests/CMakeLists.txt).
        for (const auto& kind : qEnvironmentVariable("SEVENTHSLIDE_WORLD_NEEDS").split(',', Qt::SkipEmptyParts)) {
            INFO("seed " << seed << ": " << kind.toStdString());
            CHECK(result.done[kind.toStdString()] > 0);
            CHECK_FALSE(result.not_judged);
        }
        if (!result.trace.empty()) {
            std::cout << result.trace << "\n";
        }
        std::cout.flush();
        results.push_back(std::move(result));
    }
    std::ostringstream again;
    for (const auto& r : results) {
        // A seed asked for alone is run again whatever it found.
        if (repeat <= 0 || (r.counted().empty() && seeds > 1)) {
            continue;
        }
        int failed = 0;
        for (int k = 0; k < repeat; ++k) {
            World world(script_of(r.seed));
            failed += world.run().counted().empty() ? 0 : 1;
        }
        // Before it sizes anything: with a snapshot as seldom as the app
        // writes one.
        auto usual = script_of(r.seed);
        usual.snapshot_after = 200;
        World world(usual);
        const auto at_default = world.run();
        again << "seed " << r.seed << " failed " << failed << " of " << repeat << " again; with snapshot_after "
              << usual.snapshot_after << ": " << at_default.counted().size() << " finding(s)";
        for (const auto& j : at_default.counted()) {
            again << " " << cause_name(j.finding.cause);
        }
        again << "\n";
    }
    std::ostringstream rerun;
    for (const auto& r : results) {
        if (!r.counted().empty()) {
            rerun << "seed " << r.seed << " again by itself: QT_QPA_PLATFORM=offscreen SEVENTHSLIDE_SEED=" << r.seed
                  << " SEVENTHSLIDE_SEEDS=1 build/bin/seventhslide_tests_sync \"[.world]\"\n";
        }
    }
    const auto table = report(results) + again.str() + rerun.str();
    std::cout << table;
    INFO(table);
    CHECK(std::ranges::all_of(results, [](const SeedResult& r) { return r.counted().empty(); }));
}
