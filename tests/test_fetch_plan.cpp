// What a connection is asked for next (fetch_plan.hpp): worked out from what
// it has, what is here and the fetch table alone. Plain C++, no connection.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/link/fetch_plan.hpp>
#include <seventhslide/link/library_store.hpp>

#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using seventhslide::link::FetchTable;
using seventhslide::link::Have;
using seventhslide::link::k_want_batch;
using seventhslide::link::SnapshotCounts;
using seventhslide::link::StoreView;
using seventhslide::link::WantPlan;
using Said = FetchTable::Said;
using Stage = FetchTable::Stage;

namespace {

const std::string k_lib = "lib";
const FetchTable::Time k_start{};
const char k_one_peer = 'a';
const char k_other_peer = 'b';
const FetchTable::Owner k_one = &k_one_peer;
const FetchTable::Owner k_other = &k_other_peer;

using Entries = std::vector<std::string>;
using Files = std::vector<std::pair<std::string, std::int64_t>>;

/// ``machine``'s files numbered ``from`` to ``to``.
Files run(const std::string& machine, std::int64_t from, std::int64_t to)
{
    Files out;
    for (auto n = from; n <= to; ++n) {
        out.emplace_back(machine, n);
    }
    return out;
}

Files operator+(Files a, const Files& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

std::shared_ptr<const std::vector<std::int64_t>> numbers(std::vector<std::int64_t> n)
{
    return std::make_shared<const std::vector<std::int64_t>>(std::move(n));
}

/// ``machine``'s snapshot of ``files``.
SnapshotCounts snapshot_of(const std::string& machine, const std::map<std::string, std::int64_t>& files)
{
    SnapshotCounts out;
    out.name.machine = machine;
    for (const auto& [of, count] : files) {
        out.name.files += count;
        out.files[of] = count;
    }
    return out;
}

struct Flags {
    bool log_only = false;
    bool members_only = false;
    bool admin_keys = false;
    bool coming = false;
};

/// One end asking another (``k_one``): what the other end has, what is
/// here, what is fetched, and what the gate lets in.
struct Ask {
    FetchTable table;
    Have there;
    /// The member list entries it named that this computer lacked.
    Entries entries;
    StoreView here;
    /// Change files the gate does not let in yet, by computer: from this
    /// number on.
    std::map<std::string, std::int64_t> gate_stops;
    int gate_asked = 0;

    WantPlan plan(Flags flags = {})
    {
        return seventhslide::link::plan({.table = table,
                                         .library = k_lib,
                                         .by = k_one,
                                         .there = there,
                                         .here = here,
                                         .may_count =
                                             [this](const std::string& machine, std::int64_t n) {
                                                 ++gate_asked;
                                                 const auto it = gate_stops.find(machine);
                                                 return it == gate_stops.end() || n < it->second;
                                             },
                                         .entries = entries,
                                         .log_only = flags.log_only,
                                         .members_only = flags.members_only,
                                         .admin_keys = flags.admin_keys,
                                         .coming = flags.coming});
    }
};

}  // namespace

TEST_CASE("Every numbered file missing here is asked for, gaps too, but those let go of", "[link][fetchplan]")
{
    Ask a;
    a.there.changes = {{"church", 6}, {"office", 2}};
    a.there.log = {{"church", 3}};
    a.entries = {"e1", "e2"};
    a.here.changes = {{"church", numbers({1, 3})}};
    a.here.log = {{"church", numbers({2})}};
    SECTION("all of them")
    {
        const auto p = a.plan();
        CHECK(p.log == Files{{"church", 1}, {"church", 3}});
        CHECK(p.members == a.entries);
        CHECK(p.held_up.empty());
        CHECK(p.changes == Files{{"church", 2}, {"church", 4}, {"church", 5}, {"church", 6}} + run("office", 1, 2));
        CHECK(p.admin_keys.empty());
        CHECK_FALSE(p.snapshot);
    }
    SECTION("let go of there: not to be had from it")
    {
        a.there.dropped = {{"church", 4}};
        CHECK(a.plan().changes == run("church", 5, 6) + run("office", 1, 2));
    }
    SECTION("let go of here: not wanted")
    {
        a.here.dropped = {{"church", 5}};
        CHECK(a.plan().changes == run("church", 6, 6) + run("office", 1, 2));
    }
    SECTION("the gate stops a computer's later files, and no other's")
    {
        a.gate_stops = {{"church", 5}};
        CHECK(a.plan().changes == Files{{"church", 2}, {"church", 4}} + run("office", 1, 2));
    }
}

TEST_CASE("What is fetched already, here or over another connection, is not asked for", "[link][fetchplan]")
{
    Ask a;
    a.there.changes = {{"church", 4}};
    REQUIRE(a.table.claim(k_lib, "change/church/1", k_other, k_start));
    REQUIRE(a.table.claim(k_lib, "change/church/2", k_one, k_start, Stage::Held));
    CHECK(a.plan().changes == run("church", 3, 4));
    // Whether one is still to come is another question: it is.
    CHECK(a.plan({.coming = true}).changes == run("church", 1, 1));
}

TEST_CASE("What a connection said of a file holds back what is asked of it, each by its rule", "[link][fetchplan]")
{
    Ask a;
    a.there.changes = {{"church", 4}, {"office", 1}};
    SECTION("said missing: nothing more of that computer's, until some of it comes, and then not that one")
    {
        a.table.say(k_lib, k_one, "change/church/2", Said::Missing);
        CHECK(a.plan().changes == run("office", 1, 1));
        a.table.came(k_lib, k_one, "change/church/");
        CHECK(a.plan().changes == Files{{"church", 1}, {"church", 3}, {"church", 4}} + run("office", 1, 1));
        // Said by one connection: another is asked as before.
        CHECK(seventhslide::link::plan({.table = a.table,
                                        .library = k_lib,
                                        .by = k_other,
                                        .there = a.there,
                                        .here = a.here,
                                        .may_count = [](const std::string&, std::int64_t) { return true; }})
                  .changes
              == run("church", 1, 4) + run("office", 1, 1));
    }
    SECTION("refused, or not let in yet: nothing more of that computer's")
    {
        a.table.came(k_lib, k_one, "change/church/");
        a.table.say(k_lib, k_one, "change/church/2", GENERATE(Said::Refused, Said::NotYet));
        CHECK(a.plan().changes == run("office", 1, 1));
        CHECK(a.plan({.coming = true}).changes == run("office", 1, 1));
    }
    SECTION("a log entry not let in yet: none after it")
    {
        a.there.log = {{"church", 3}};
        a.table.say(k_lib, k_one, "log/church/1", Said::NotYet);
        CHECK(a.plan().log.empty());
    }
    SECTION("not kept here: that one alone, as change files are kept out of turn; an entry holds back the rest")
    {
        a.entries = {"e1", "e2", "e3"};
        a.table.not_kept(k_lib, "change/church/2", "the disk is full", k_start);
        a.table.not_kept(k_lib, "member/e2", "the disk is full", k_start);
        const auto p = a.plan();
        CHECK(p.changes == Files{{"church", 1}, {"church", 3}, {"church", 4}} + run("office", 1, 1));
        CHECK(p.members == Entries{"e1"});
        CHECK(p.held_up == "e2");
    }
    SECTION("an entry another connection fetches holds back those after it, which may rest on it")
    {
        a.entries = {"e1", "e2", "e3"};
        REQUIRE(a.table.claim(k_lib, "member/e2", k_other, k_start));
        CHECK(a.plan().members == Entries{"e1"});
        CHECK(a.plan().held_up == "e2");
        REQUIRE(a.table.claim(k_lib, "member/e1", k_one, k_start));
        CHECK(a.plan().members.empty());
        CHECK(a.plan().held_up == "e1");
    }
}

TEST_CASE("A connection is asked a batch of numbered files at a time, the shared log in the room the others leave",
          "[link][fetchplan]")
{
    Ask a;
    a.there.log = {{"church", 1000}};
    a.there.snapshots = {snapshot_of("office", {{"church", 5}})};
    for (int n = 0; n < 100; ++n) {
        a.entries.push_back("e" + std::to_string(n));
    }
    a.there.changes = {{"church", 10}};
    a.there.admin_keys = {"aa", "bb"};
    a.here.admin_keys = {"aa"};
    const auto p = a.plan({.admin_keys = true});
    CHECK(p.members == a.entries);
    CHECK(p.changes == run("church", 1, 10));
    CHECK(p.snapshot);
    CHECK(p.log == run("church", 1, k_want_batch - 110));
    // Admin keys are counted apart.
    CHECK(p.admin_keys == std::vector<std::string>{"bb"});
    CHECK(a.plan().admin_keys.empty());
    // A change file is still to come all the same.
    CHECK(a.plan({.coming = true}).changes == run("church", 1, 1));
}

TEST_CASE("Halted, only the shared log is asked for; at a signage machine, only the member list", "[link][fetchplan]")
{
    Ask a;
    a.there.log = {{"church", 1}};
    a.entries = {"e1"};
    a.there.changes = {{"church", 1}};
    a.there.snapshots = {snapshot_of("church", {{"church", 1}})};
    a.there.admin_keys = {"aa"};
    const auto halted = a.plan({.log_only = true, .admin_keys = true});
    CHECK(halted.log == run("church", 1, 1));
    CHECK(halted.members.empty());
    CHECK(halted.changes.empty());
    CHECK(halted.admin_keys.empty());
    CHECK_FALSE(halted.snapshot);
    const auto signage = a.plan({.members_only = true});
    CHECK(signage.log.empty());
    CHECK(signage.members == a.entries);
    CHECK(signage.changes.empty());
    CHECK_FALSE(signage.snapshot);
    CHECK(a.plan({.log_only = true, .members_only = true}).empty());
    CHECK(a.gate_asked == 0);
}

TEST_CASE("Of the snapshots that hold a file those here do not, the newest that may be asked for is, one at a time",
          "[link][fetchplan]")
{
    Ask a;
    const auto old = snapshot_of("church", {{"church", 10}});
    const auto newer = snapshot_of("office", {{"church", 5}, {"office", 15}});
    const auto newest = snapshot_of("church", {{"church", 30}});
    a.there.snapshots = {old, newest, newer};
    CHECK(a.plan().snapshot == newest.name);
    SECTION("one said missing is passed over for the next newest")
    {
        a.table.say(k_lib, k_one, "snapshot/church/30", Said::Missing);
        CHECK(a.plan().snapshot == newer.name);
    }
    SECTION("none, while another connection fetches the newest")
    {
        REQUIRE(a.table.claim(k_lib, "snapshot/church/30", k_other, k_start));
        CHECK_FALSE(a.plan().snapshot);
        CHECK(a.plan({.coming = true}).snapshot == newest.name);
    }
    SECTION("none, while one is fetched over this connection")
    {
        REQUIRE(a.table.claim(k_lib, "snapshot/office/20", k_one, k_start, Stage::Held));
        CHECK_FALSE(a.plan().snapshot);
    }
    SECTION("an older one, when the newest here lacks a file it holds")
    {
        a.here.snapshots = {newest};
        a.here.in_snapshots = newest.files;
        CHECK(a.plan().snapshot == newer.name);
    }
    SECTION("none, when those here hold all of it together")
    {
        a.here.snapshots = {newest, newer};
        a.here.in_snapshots = {{"church", 30}, {"office", 15}};
        CHECK_FALSE(a.plan().snapshot);
        CHECK(a.plan({.coming = true}).empty());
    }
    SECTION("one here already is not, though none may join by it")
    {
        a.here.snapshots = {newest, newer};
        CHECK(a.plan().snapshot == old.name);
        a.there.snapshots = {newest, newer};
        CHECK_FALSE(a.plan().snapshot);
    }
}

TEST_CASE("Whether a change file is still to come looks no further than the first", "[link][fetchplan]")
{
    Ask a;
    a.there.changes = {{"church", 3}, {"office", 2}};
    a.here.changes = {{"church", numbers({1, 2, 3})}};
    CHECK(a.plan({.coming = true}).changes == run("office", 1, 1));
    CHECK(a.gate_asked == 1);
    a.gate_stops = {{"office", 1}};
    CHECK(a.plan({.coming = true}).changes.empty());
}

TEST_CASE("Admin keys missing here are asked for once each, a batch at a time", "[link][fetchplan]")
{
    Ask a;
    a.here.admin_keys = {"aa"};
    a.there.admin_keys = {"aa", "bb", "bb", "cc"};
    CHECK(a.plan({.admin_keys = true}).admin_keys == std::vector<std::string>{"bb", "cc"});
    CHECK(a.plan().admin_keys.empty());
    a.there.admin_keys.clear();
    for (int i = 0; i < k_want_batch + 1; ++i) {
        a.there.admin_keys.push_back("key" + std::to_string(i));
    }
    CHECK(std::ssize(a.plan({.admin_keys = true}).admin_keys) == k_want_batch);
}

TEST_CASE("While the folder here cannot be listed, nothing is planned but the member list", "[link][fetchplan]")
{
    Ask a;
    a.there.log = {{"church", 1}};
    a.entries = {"e1"};
    a.there.changes = {{"church", 1}};
    a.here.unlisted = "cannot list";
    CHECK_THROWS_AS(a.plan(), seventhslide::sync::StoreUnreadable);
    CHECK_THROWS_AS(a.plan({.coming = true}), seventhslide::sync::StoreUnreadable);
    CHECK(a.plan({.members_only = true}).members == a.entries);
}
