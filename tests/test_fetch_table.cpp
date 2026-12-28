// What this computer is fetching, across its connections (fetch_table.hpp):
// one owner and one stage per item, what each connection said of what it was
// asked, and what could not be kept here. Plain C++, no connection.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/link/fetch_table.hpp>

#include <chrono>
#include <set>
#include <string>

using seventhslide::link::FetchTable;
using Stage = FetchTable::Stage;
using Said = FetchTable::Said;
using namespace std::chrono_literals;

namespace {

const std::string k_lib = "lib";
const FetchTable::Time k_start{};
// Two connections, as owners.
const char k_one_peer = 'a';
const char k_other_peer = 'b';
const FetchTable::Owner k_one = &k_one_peer;
const FetchTable::Owner k_other = &k_other_peer;

}  // namespace

TEST_CASE("An item is fetched by one connection at a time, until it lets go", "[link][fetchtable]")
{
    FetchTable table;
    CHECK(table.empty());
    REQUIRE(table.claim(k_lib, "change/church/1", k_one, k_start));
    CHECK_FALSE(table.empty());
    CHECK(table.claim(k_lib, "change/church/1", k_one, k_start));
    CHECK_FALSE(table.claim(k_lib, "change/church/1", k_other, k_start));
    // Another library's item of the same name is another item.
    CHECK(table.claim("other", "change/church/1", k_other, k_start));
    CHECK(table.holds(k_lib, "change/church/1", k_one, Stage::Asked));

    // Only its owner lets it go.
    table.release(k_lib, "change/church/1", k_other);
    CHECK(table.claimed(k_lib, "change/church/1"));
    table.release(k_lib, "change/church/1", k_one);
    CHECK_FALSE(table.claimed(k_lib, "change/church/1"));
    CHECK(table.claim(k_lib, "change/church/1", k_other, k_start));
}

TEST_CASE("An item moves through its stages, by its owner alone", "[link][fetchtable]")
{
    FetchTable table;
    REQUIRE(table.claim(k_lib, "snapshot/church/4", k_one, k_start));
    CHECK_FALSE(table.move(k_lib, "snapshot/church/4", k_other, Stage::Arrived, k_start + 1s));
    REQUIRE(table.move(k_lib, "snapshot/church/4", k_one, Stage::Arrived, k_start + 1s));
    const auto* fetch = table.find(k_lib, "snapshot/church/4");
    REQUIRE(fetch != nullptr);
    CHECK(fetch->stage == Stage::Arrived);
    CHECK(fetch->since == k_start + 1s);
    CHECK(table.any(k_one, k_lib, "snapshot/", FetchTable::bit(Stage::Arrived)));
    CHECK_FALSE(table.any(k_one, k_lib, "snapshot/", FetchTable::bit(Stage::Asked)));
    CHECK_FALSE(table.any(k_one, k_lib, "change/"));
    CHECK_FALSE(table.move(k_lib, "snapshot/church/5", k_one, Stage::Held, k_start));

    // Written: over, whoever holds it. Only a write ends it so.
    REQUIRE(table.move(k_lib, "snapshot/church/4", k_one, Stage::Held, k_start + 2s));
    table.stored(k_lib, "snapshot/church/4");
    CHECK(table.claimed(k_lib, "snapshot/church/4"));
    REQUIRE(table.move(k_lib, "snapshot/church/4", k_one, Stage::Storing, k_start + 3s, table.link()));
    CHECK(table.holds(k_lib, "snapshot/church/4", table.link(), Stage::Storing));
    CHECK_FALSE(table.any(k_one));
    table.stored(k_lib, "snapshot/church/4");
    CHECK_FALSE(table.claimed(k_lib, "snapshot/church/4"));
    CHECK(table.empty());
}

TEST_CASE("A connection that ends lets go of all it fetched, but what is being written, which the link ends",
          "[link][fetchtable]")
{
    FetchTable table;
    REQUIRE(table.claim(k_lib, "member/laptop/1", k_one, k_start));
    REQUIRE(table.move(k_lib, "member/laptop/1", k_one, Stage::Storing, k_start));
    REQUIRE(table.claim(k_lib, "change/church/1", k_one, k_start));
    REQUIRE(table.claim(k_lib, "change/church/2", k_one, k_start));
    REQUIRE(table.move(k_lib, "change/church/2", k_one, Stage::Held, k_start));
    REQUIRE(table.claim("other", "media/song.mp3", k_one, k_start));
    REQUIRE(table.claim(k_lib, "change/church/3", k_other, k_start));
    table.say(k_lib, k_one, "change/office/1", Said::Refused);

    SECTION("everything")
    {
        CHECK(table.release_all(k_one) == std::set<std::string>{k_lib, "other"});
        CHECK_FALSE(table.claimed("other", "media/song.mp3"));
    }
    SECTION("of one library")
    {
        CHECK(table.release_all(k_one, &k_lib) == std::set<std::string>{k_lib});
        CHECK(table.holds("other", "media/song.mp3", k_one, Stage::Asked));
    }
    CHECK_FALSE(table.claimed(k_lib, "change/church/1"));
    CHECK_FALSE(table.claimed(k_lib, "change/church/2"));
    CHECK(table.holds(k_lib, "change/church/3", k_other, Stage::Asked));
    CHECK(table.holds(k_lib, "member/laptop/1", table.link(), Stage::Storing));
    // What it said goes with it.
    CHECK(table.said(k_lib, k_one, "change/office/1") == 0);
    // The write ends the last of it.
    CHECK(table.any(table.link()));
    table.stored(k_lib, "member/laptop/1");
    CHECK_FALSE(table.any(table.link()));
}

TEST_CASE("What a connection said of an item ends by its own rule", "[link][fetchtable]")
{
    FetchTable table;
    const auto missing = FetchTable::flag(Said::Missing);
    const auto unanswered = FetchTable::flag(Said::Unanswered);
    const auto refused = FetchTable::flag(Said::Refused);
    const auto not_yet = FetchTable::flag(Said::NotYet);
    table.say(k_lib, k_one, "change/church/1", Said::Missing);
    table.say(k_lib, k_one, "change/church/2", Said::Missing);
    table.say(k_lib, k_one, "change/church/2", Said::Unanswered);
    table.say(k_lib, k_one, "change/office/1", Said::Refused);
    table.say(k_lib, k_one, "log/office/1", Said::Refused);
    table.say(k_lib, k_one, "change/office/2", Said::NotYet);
    table.say(k_lib, k_one, "change/office/3", Said::Damaged);
    table.set_quiet(k_lib, k_one);
    // Said by one, not by the other.
    CHECK(table.blocked(k_lib, k_one, "change/church/1"));
    CHECK_FALSE(table.blocked(k_lib, k_other, "change/church/1"));
    CHECK(table.count(k_lib, k_one, Said::Refused) == 2);
    CHECK(table.quiet(k_lib, k_one));
    CHECK_FALSE(table.quiet(k_lib, k_other));

    SECTION("a late answer ends what was taken as missing for want of one")
    {
        table.answered_late(k_lib, k_one);
        CHECK(table.said(k_lib, k_one, "change/church/1") == missing);
        CHECK(table.said(k_lib, k_one, "change/church/2") == 0);
        CHECK_FALSE(table.quiet(k_lib, k_one));
    }
    SECTION("what it says it has ends what it said is missing, answered or not")
    {
        table.new_have(k_lib, k_one);
        CHECK(table.said(k_lib, k_one, "change/church/1") == 0);
        CHECK(table.said(k_lib, k_one, "change/church/2") == 0);
        CHECK(table.said(k_lib, k_one, "change/office/1") == refused);
        CHECK(table.said(k_lib, k_one, "change/office/2") == not_yet);
        CHECK(table.said(k_lib, k_one, "change/office/3") == FetchTable::flag(Said::Damaged));
        CHECK_FALSE(table.quiet(k_lib, k_one));
    }
    SECTION("one it says has come there now is no longer missing there, and only that one")
    {
        CHECK(table.lift(k_lib, k_one, "change/church/1", Said::Missing));
        CHECK(table.said(k_lib, k_one, "change/church/1") == 0);
        CHECK(table.said(k_lib, k_one, "change/church/2") == (missing | unanswered));
        // It was not missing there: nothing changes.
        CHECK_FALSE(table.lift(k_lib, k_one, "change/church/1", Said::Missing));
        CHECK_FALSE(table.lift(k_lib, k_one, "change/office/1", Said::Missing));
        CHECK_FALSE(table.lift(k_lib, k_other, "change/church/2", Said::Missing));
        CHECK(table.said(k_lib, k_one, "change/office/1") == refused);
    }
    SECTION("a change to the store here ends what was not let in yet")
    {
        CHECK(table.store_changed(k_lib, k_one));
        CHECK(table.said(k_lib, k_one, "change/office/2") == 0);
        CHECK_FALSE(table.store_changed(k_lib, k_one));
        CHECK_FALSE(table.store_changed(k_lib, k_other));
        CHECK(table.said(k_lib, k_one, "change/church/2") == (missing | unanswered));
    }
    SECTION("refusals are lifted by kind")
    {
        table.lift_refused(k_lib, k_one, [](const std::string& name) { return name.starts_with("log/"); });
        CHECK(table.said(k_lib, k_one, "log/office/1") == 0);
        CHECK(table.said(k_lib, k_one, "change/office/1") == refused);
        CHECK(table.count(k_lib, k_one, Said::Refused) == 1);
    }
}

TEST_CASE("What is asked of a computer in turn stops at what it cannot give", "[link][fetchtable]")
{
    FetchTable table;
    const std::string church = "change/church/";
    CHECK_FALSE(table.stopped(k_lib, k_one, church, true));

    SECTION("said missing, unless some of it came: then it is a gap")
    {
        table.say(k_lib, k_one, "change/church/3", Said::Missing);
        CHECK(table.stopped(k_lib, k_one, church, true));
        CHECK_FALSE(table.stopped(k_lib, k_other, church, true));
        CHECK_FALSE(table.stopped(k_lib, k_one, "change/office/", true));
        table.came(k_lib, k_one, church);
        CHECK_FALSE(table.stopped(k_lib, k_one, church, true));
        // Till it next says what it has.
        table.new_have(k_lib, k_one);
        table.say(k_lib, k_one, "change/church/3", Said::Missing);
        CHECK(table.stopped(k_lib, k_one, church, true));
    }
    SECTION("refused or not let in yet, whatever came")
    {
        table.came(k_lib, k_one, church);
        table.say(k_lib, k_one, "change/church/3", GENERATE(Said::Refused, Said::NotYet));
        CHECK(table.stopped(k_lib, k_one, church, false));
    }
    SECTION("of what is taken in turn, refused, but not by one not let in yet: one before it may let it in")
    {
        table.say(k_lib, k_one, "change/church/3", Said::NotYet);
        CHECK_FALSE(table.stopped(k_lib, k_one, church, true));
        table.say(k_lib, k_one, "change/church/4", Said::Refused);
        CHECK(table.stopped(k_lib, k_one, church, true));
    }
    SECTION("not kept here, for every connection, of what is taken in turn")
    {
        table.not_kept(k_lib, "change/church/3", "the disk is full", k_start);
        CHECK(table.stopped(k_lib, k_one, church, true));
        CHECK(table.stopped(k_lib, k_other, church, true));
        CHECK_FALSE(table.stopped(k_lib, k_one, church, false));
        CHECK(table.blocked(k_lib, k_other, "change/church/3"));
    }
}

TEST_CASE("What could not be kept here is asked for again a while after, and the newest says why",
          "[link][fetchtable]")
{
    FetchTable table;
    CHECK(table.trouble(k_lib).empty());
    table.not_kept(k_lib, "change/church/1", "the disk is full", k_start);
    table.not_kept(k_lib, "change/church/2", "the folder is gone", k_start + 30s);
    table.not_kept("other", "member/office/1", "the disk is full", k_start + 50s);
    CHECK(table.trouble(k_lib) == "the folder is gone");

    CHECK(table.lift_ours(k_start + 59s, 60s, 60s).asked.empty());
    CHECK(table.lift_ours(k_start + 60s, 60s, 60s).asked == std::set<std::string>{k_lib});
    CHECK_FALSE(table.blocked(k_lib, k_one, "change/church/1"));
    CHECK(table.blocked(k_lib, k_one, "change/church/2"));
    CHECK(table.trouble(k_lib) == "the folder is gone");
    CHECK(table.lift_ours(k_start + 110s, 60s, 60s).asked == std::set<std::string>{k_lib, "other"});
    CHECK(table.trouble(k_lib).empty());
}

TEST_CASE("Nothing being kept here is said once a second try failed, until something is", "[link][fetchtable]")
{
    FetchTable table;
    const std::set<std::string> lib{k_lib};
    table.not_kept(k_lib, "change/church/1", "the disk is full", k_start);
    CHECK(table.failing(k_lib).empty());
    CHECK(table.lift_ours(k_start + 3s, 3s, 60s).asked == lib);
    SECTION("the second try goes through")
    {
        CHECK_FALSE(table.kept(k_lib, "change/church/1"));
        table.not_kept(k_lib, "change/church/2", "the disk is full", k_start + 5s);
        CHECK(table.failing(k_lib).empty());
    }
    SECTION("it fails, and is tried after the longer wait from then on")
    {
        table.not_kept(k_lib, "change/church/1", "the folder is gone", k_start + 4s);
        CHECK(table.failing(k_lib) == "the folder is gone");
        CHECK(table.lift_ours(k_start + 10s, 3s, 60s).asked.empty());
        CHECK(table.lift_ours(k_start + 64s, 3s, 60s).asked == lib);
        CHECK(table.failing(k_lib) == "the folder is gone");
        SECTION("until anything is kept") { CHECK(table.kept(k_lib, "log/church/1")); }
        SECTION("or none of it is wanted any more")
        {
            const auto lifted = table.lift_ours(k_start + 124s, 3s, 60s);
            CHECK(lifted.asked.empty());
            CHECK(lifted.kept == lib);
            CHECK(table.lift_ours(k_start + 125s, 3s, 60s).kept.empty());
        }
        SECTION("or the library is let go of") { table.forget(k_lib); }
        CHECK(table.failing(k_lib).empty());
    }
}

TEST_CASE("A library forgotten keeps only what is being written of it, until written", "[link][fetchtable]")
{
    FetchTable table;
    REQUIRE(table.claim(k_lib, "change/church/1", k_one, k_start));
    REQUIRE(table.claim(k_lib, "change/church/2", k_one, k_start, Stage::Storing));
    table.say(k_lib, k_other, "change/church/3", Said::Refused);
    table.not_kept(k_lib, "change/church/4", "the disk is full", k_start);
    table.forget(k_lib);
    CHECK_FALSE(table.claimed(k_lib, "change/church/1"));
    CHECK(table.claimed(k_lib, "change/church/2"));
    CHECK(table.said(k_lib, k_other, "change/church/3") == 0);
    CHECK(table.trouble(k_lib).empty());
    table.stored(k_lib, "change/church/2");
    CHECK_FALSE(table.claimed(k_lib, "change/church/2"));
    CHECK(table.empty());
}
