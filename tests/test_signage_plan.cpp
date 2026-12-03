// Which entry each stack plays (signage::plan): the playback rules, one by
// one, on instants the test picks.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/signage/plan.hpp>

#include <optional>
#include <set>
#include <string>
#include <vector>

using seventhslide::signage::Instant;
using seventhslide::signage::never_reached;
using seventhslide::signage::Plan;
using seventhslide::signage::plan;
using seventhslide::signage::PlanEntry;
using seventhslide::signage::PlanInput;
using seventhslide::signage::StackState;
using seventhslide::signage::StackStates;

namespace {

constexpr Instant k_minute = 60 * 1000;

/// Entry ``id`` on ``stack``, due from ``starts`` until ``ends`` (none: Now,
/// Forever).
PlanEntry entry(std::int64_t id,
                std::string stack = "main",
                std::optional<Instant> starts = std::nullopt,
                std::optional<Instant> ends = std::nullopt)
{
    PlanEntry e;
    e.id = id;
    e.stack_id = std::move(stack);
    e.starts = starts;
    e.ends = ends;
    return e;
}

/// A schedule the test plans again and again, as the Runner does: every
/// entry ready unless the test says otherwise, and each turn ended by hand.
struct Schedule {
    std::vector<PlanEntry> entries;
    std::set<std::int64_t> not_ready;
    std::set<std::string, std::less<>> looping;
    StackStates stacks;
    std::optional<Instant> next_change;

    /// Plan at ``now`` and keep what each stack does.
    void at(Instant now)
    {
        PlanInput in;
        in.entries = entries;
        in.now = now;
        for (const auto& e : entries) {
            if (!not_ready.contains(e.id)) {
                in.ready.insert(e.id);
            }
        }
        in.looping = looping;
        in.stacks = stacks;
        auto out = plan(in);
        stacks = std::move(out.stacks);
        next_change = out.next_change;
    }
    /// The turn of what ``stack`` plays ends at ``now``, and it plans.
    void end_turn(const std::string& stack, Instant now)
    {
        stacks[stack].playing.reset();
        at(now);
    }
    [[nodiscard]] std::optional<std::int64_t> playing(const std::string& stack = "main") const
    {
        const auto it = stacks.find(stack);
        return it == stacks.end() ? std::nullopt : it->second.playing;
    }
};

}  // namespace

TEST_CASE("An entry is due from its start until its end", "[signage][plan]")
{
    const auto e = entry(1, "main", 10 * k_minute, 20 * k_minute);
    CHECK_FALSE(is_due(e, 10 * k_minute - 1));
    CHECK(is_due(e, 10 * k_minute));
    CHECK(is_due(e, 20 * k_minute - 1));
    CHECK_FALSE(is_due(e, 20 * k_minute));
    // Now and Forever: always.
    CHECK(is_due(entry(2), -1'000'000));
    CHECK(is_due(entry(2), 1'000'000'000));
}

TEST_CASE("A stack with nothing playing plays the first ready entry at once, and wakes at the "
          "next change",
          "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1, "main", 5 * k_minute, 10 * k_minute), entry(2, "main", 8 * k_minute)};
    s.at(0);
    CHECK_FALSE(s.playing());
    CHECK(s.next_change == 5 * k_minute);
    // Rule 8: due and the stack clear, it plays at once.
    s.at(5 * k_minute);
    CHECK(s.playing() == 1);
    CHECK(s.stacks["main"].position == 1);
    CHECK(s.next_change == 8 * k_minute);
}

TEST_CASE("A due entry that is not ready is passed over, and plays once it is", "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1), entry(2)};
    s.not_ready = {1};
    s.at(0);
    CHECK(s.playing() == 2);
    s.not_ready.clear();
    s.end_turn("main", k_minute);
    CHECK(s.playing() == 1);
}

TEST_CASE("Each stack plays one entry at a time, and stacks play at once", "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1, "main"), entry(2, "lobby"), entry(3, "main"), entry(4, "lobby")};
    s.at(0);
    CHECK(s.playing("main") == 1);
    CHECK(s.playing("lobby") == 2);
    s.end_turn("lobby", k_minute);
    CHECK(s.playing("main") == 1);
    CHECK(s.playing("lobby") == 4);
}

TEST_CASE("A turn that ends goes on to the next ready entry after the stack's position",
          "[signage][plan]")
{
    Schedule s;
    s.looping = {"main"};
    s.entries = {entry(1), entry(2), entry(3)};
    s.at(0);
    CHECK(s.playing() == 1);
    s.not_ready = {2};
    s.end_turn("main", k_minute);
    CHECK(s.playing() == 3);
    CHECK(s.stacks["main"].position == 3);
}

TEST_CASE("An entry that becomes due while another plays waits for its turn", "[signage][plan]")
{
    Schedule s;
    s.looping = {"main"};
    s.entries = {entry(1, "main", 10 * k_minute), entry(2)};
    s.at(0);
    CHECK(s.playing() == 2);
    s.at(10 * k_minute);
    CHECK(s.playing() == 2);
    s.end_turn("main", 11 * k_minute);
    CHECK(s.playing() == 1);
}

TEST_CASE("Loop on: after the last entry the stack goes on from the top", "[signage][plan]")
{
    Schedule s;
    s.looping = {"main"};
    s.entries = {entry(1), entry(2)};
    s.at(0);
    s.end_turn("main", 1);
    CHECK(s.playing() == 2);
    s.end_turn("main", 2);
    CHECK(s.playing() == 1);
    // An entry alone plays again.
    Schedule one;
    one.looping = {"main"};
    one.entries = {entry(7)};
    one.at(0);
    one.end_turn("main", 1);
    CHECK(one.playing() == 7);
}

TEST_CASE("Loop off: each entry plays once each time it becomes due, then the stack clears",
          "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1), entry(2)};
    s.at(0);
    s.end_turn("main", 1);
    CHECK(s.playing() == 2);
    s.end_turn("main", 2);
    CHECK_FALSE(s.playing());
    // It stays clear until such an entry exists: one made due again.
    s.at(3);
    CHECK_FALSE(s.playing());
    s.entries.push_back(entry(3, "main", 5));
    s.at(5);
    CHECK(s.playing() == 3);
}

TEST_CASE("Loop off: an entry that became due while a later one played still gets its turn",
          "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1, "main", 10 * k_minute), entry(2)};
    s.at(0);
    CHECK(s.playing() == 2);
    s.at(10 * k_minute);
    CHECK(s.playing() == 2);
    // After its position there is none; from the top, 1 has not played.
    s.end_turn("main", 12 * k_minute);
    CHECK(s.playing() == 1);
    s.end_turn("main", 13 * k_minute);
    CHECK_FALSE(s.playing());
}

TEST_CASE("Loop off: an entry due again after its time has gone plays again", "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1, "main", 0, 10)};
    s.at(0);
    s.end_turn("main", 5);
    CHECK_FALSE(s.playing());
    // Its time edited to later: a new time, so it is due anew.
    s.entries[0].starts = 20;
    s.entries[0].ends = 30;
    s.at(20);
    CHECK(s.playing() == 1);
}

TEST_CASE("Loop off: an entry edited within its time has still played; one edited to start "
          "after it played has not",
          "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1)};
    s.at(0);
    s.end_turn("main", 5);
    CHECK_FALSE(s.playing());
    // Edited to have started before it played: it has played since.
    s.entries[0].starts = -100;
    s.at(6);
    CHECK_FALSE(s.playing());
    // Edited to start after it played: due anew from then.
    s.entries[0].starts = 7;
    s.at(7);
    CHECK(s.playing() == 1);
}

TEST_CASE("An entry whose end passes is taken off at once, and the next plays", "[signage][plan]")
{
    Schedule s;
    s.looping = {"main"};
    s.entries = {entry(1, "main", std::nullopt, 10 * k_minute), entry(2)};
    s.at(0);
    CHECK(s.playing() == 1);
    CHECK(s.next_change == 10 * k_minute);
    s.at(10 * k_minute);
    CHECK(s.playing() == 2);
}

TEST_CASE("An entry removed, or moved to another stack, is taken off", "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1), entry(2)};
    s.at(0);
    CHECK(s.playing() == 1);
    s.entries.erase(s.entries.begin());
    s.at(1);
    CHECK(s.playing() == 2);
    s.entries[0].stack_id = "lobby";
    s.at(2);
    CHECK_FALSE(s.playing("main"));
    CHECK(s.playing("lobby") == 2);
    CHECK_FALSE(s.stacks.contains("main"));
}

TEST_CASE("Planning goes on from a given stack state", "[signage][plan]")
{
    Schedule s;
    s.entries = {entry(1), entry(2), entry(3)};
    StackState kept;
    kept.position = 2;
    kept.playing = 2;
    kept.played = {{1, 0}, {2, 1234}};
    s.stacks["main"] = kept;
    // What was playing goes on.
    s.at(5000);
    CHECK(s.stacks["main"] == kept);
    // Loop off: 1 has played in its time, so after 2 comes 3, then nothing.
    s.end_turn("main", 6000);
    CHECK(s.playing() == 3);
    s.end_turn("main", 7000);
    CHECK_FALSE(s.playing());
}

TEST_CASE("An entry that holds its stack forever leaves the later ones never reached",
          "[signage][plan]")
{
    auto holder = entry(2, "main", 100);
    holder.holds_forever = true;
    SECTION("Later ones due no earlier than it, on its stack, are never reached")
    {
        const std::vector<PlanEntry> list{entry(1, "main"), holder, entry(3, "main", 100),
                                          entry(4, "lobby", 200), entry(5, "main", 300)};
        CHECK(never_reached(list) == std::set<std::int64_t>{3, 5});
    }
    SECTION("One due before it may play first, and lead the stack on past it")
    {
        const std::vector<PlanEntry> list{holder, entry(3, "main", 100), entry(4, "main", 50),
                                          entry(5, "main", 300)};
        CHECK(never_reached(list) == std::set<std::int64_t>{3});
    }
    SECTION("One before it, due later than it, is come round to only after it")
    {
        const std::vector<PlanEntry> list{entry(1, "main", 200), entry(3, "main", 50), holder};
        // 3 may be playing when the holder is due, and the stack goes on
        // from it to the holder; 1 comes later still.
        CHECK(never_reached(list) == std::set<std::int64_t>{1});
    }
    SECTION("One before it, due with it, plays first from the top")
    {
        const std::vector<PlanEntry> list{entry(1, "main", 100), holder};
        CHECK(never_reached(list).empty());
    }
    SECTION("One after it due earlier may lead the stack round to those before it")
    {
        const std::vector<PlanEntry> list{entry(1, "main", 200), holder, entry(3, "main")};
        CHECK(never_reached(list).empty());
    }
    SECTION("Due from Now, it holds everything after it")
    {
        auto now = entry(1, "main");
        now.holds_forever = true;
        const std::vector<PlanEntry> list{now, entry(2, "main"), entry(3, "main", 5)};
        CHECK(never_reached(list) == std::set<std::int64_t>{2, 3});
    }
}
