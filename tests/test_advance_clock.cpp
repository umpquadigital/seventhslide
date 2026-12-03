// When advancing stacks step (session::AdvanceClock), on a clock the test
// keeps: no waiting, and hours of slides at once.

#include <catch2/catch_test_macros.hpp>

#include "theme_test_helpers.hpp"

#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/session/advance_clock.hpp>
#include <seventhslide/session/session.hpp>

#include <map>
#include <string>
#include <vector>

using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::model::OutputConfig;
using seventhslide::model::Song;
using seventhslide::session::AdvanceClock;
using seventhslide::session::AutoAdvanceState;
using seventhslide::session::Session;

namespace {

/// One output whose theme brings every slide in by a Fade of ``fade_ms``
/// (none for a cut).
struct Show {
    explicit Show(int fade_ms = 0)
    {
        OutputConfig oc;
        oc.name = "Main";
        seventhslide::test::set_look(oc, {{"width_px", 800}, {"height_px", 600}});
        const auto how = fade_ms > 0
                             ? seventhslide::model::Transition{seventhslide::model::TransitionType::Fade,
                                                               fade_ms}
                             : seventhslide::model::Transition{};
        seventhslide::test::set_look(oc, {{"transitions", seventhslide::test::every_transition(how)}});
        session.set_outputs({oc});
        stack = session.focused_stack_id();
    }

    /// Play a song of ``lines`` lines on ``on`` (the first stack when empty).
    void play(int lines, const std::string& on = {})
    {
        Song song;
        song.title = "Steady";
        song.lyrics = "---[Verse:1]---\n";
        for (int i = 0; i < lines; ++i) {
            song.lyrics += "Line " + std::to_string(i + 1) + "\n[---][---]\n";
        }
        song.verse_order = "v1";
        session.play_song(song, on);
    }

    /// Switch ``on``'s auto-advance on, every ``interval_ms``.
    void advance(const std::string& on, int interval_ms, bool loop = false)
    {
        AutoAdvanceState state;
        state.enabled = true;
        state.interval_ms = interval_ms;
        state.loop = loop;
        session.set_auto_advance(on, state);
    }

    [[nodiscard]] int line() const { return session.focused_stack().program.player().line_cursor(); }

    ApproxTextMeasurer measurer;
    Session session{measurer};
    std::string stack;
    AdvanceClock clock;
};

}  // namespace

TEST_CASE("A stack steps an interval after it is set, and then from the end of what came in",
          "[session][auto-advance]")
{
    Show show(800);
    show.play(4);
    show.advance(show.stack, 5000);
    show.clock.reset(show.session, show.stack, 1000);
    CHECK(show.clock.next_due(show.session) == 6000);

    CHECK(show.clock.run(show.session, 5999).empty());
    CHECK(show.line() == 0);
    const auto steps = show.clock.run(show.session, 6000);
    REQUIRE(steps.size() == 1);
    CHECK(steps.front().stack_id == show.stack);
    CHECK(steps.front().tick.did_advance);
    CHECK(show.line() == 1);
    // The next slide's five seconds start once its Fade is in.
    CHECK(show.clock.next_due(show.session) == 6000 + 800 + 5000);
    CHECK(show.clock.run(show.session, 11799).empty());
    CHECK(show.clock.run(show.session, 11800).size() == 1);
    CHECK(show.line() == 2);
}

TEST_CASE("New settings count from when they are set, never from the deadline before",
          "[session][auto-advance]")
{
    Show show;
    show.play(4);
    show.advance(show.stack, 5000);
    show.clock.reset(show.session, show.stack, 0);
    show.advance(show.stack, 2000);
    show.clock.reset(show.session, show.stack, 4000);
    CHECK(show.clock.next_due(show.session) == 6000);
    CHECK(show.clock.run(show.session, 5000).empty());
    CHECK(show.clock.run(show.session, 6000).size() == 1);
}

TEST_CASE("What came in by a take has its whole interval from the end of its transition",
          "[session][auto-advance][transition]")
{
    Show show(800);
    show.play(4);
    show.advance(show.stack, 5000);
    show.clock.reset(show.session, show.stack, 0);
    show.clock.restart(show.session, show.stack, 3000);
    CHECK(show.clock.next_due(show.session) == 3000 + 800 + 5000);

    // A stack that does not advance has no deadline to restart.
    Show still(800);
    still.play(4);
    still.clock.restart(still.session, still.stack, 3000);
    CHECK_FALSE(still.clock.next_due(still.session));
}

TEST_CASE("A stack that runs out, or is switched off, has no deadline", "[session][auto-advance]")
{
    Show show;
    show.play(2);
    show.advance(show.stack, 1000);
    show.clock.reset(show.session, show.stack, 0);
    bool exhausted = false;
    for (AdvanceClock::Ms now = 1000; now <= 10000 && !exhausted; now += 1000) {
        for (const auto& step : show.clock.run(show.session, now)) {
            exhausted = step.tick.exhausted;
        }
    }
    REQUIRE(exhausted);
    CHECK_FALSE(show.session.auto_advance(show.stack).enabled);
    CHECK_FALSE(show.clock.next_due(show.session));

    // Switched off by its settings, its deadline goes at once.
    show.play(4);
    show.advance(show.stack, 1000);
    show.clock.reset(show.session, show.stack, 20000);
    REQUIRE(show.clock.next_due(show.session));
    show.session.set_auto_advance(show.stack, {});
    CHECK_FALSE(show.clock.next_due(show.session));
    CHECK(show.clock.run(show.session, 30000).empty());
    CHECK(show.line() == 0);
}

TEST_CASE("A stack found advancing with no deadline counts from then", "[session][auto-advance]")
{
    Show show;
    show.play(4);
    show.advance(show.stack, 5000);
    CHECK_FALSE(show.clock.next_due(show.session));
    CHECK(show.clock.run(show.session, 500).empty());
    CHECK(show.clock.next_due(show.session) == 5500);
}

TEST_CASE("Stacks step on deadlines of their own, through an hour at once",
          "[session][auto-advance]")
{
    Show show;
    auto stacks = show.session.stack_defs();
    const auto lobby = seventhslide::model::add_stack(stacks, "Lobby", "info");
    REQUIRE(lobby.ok);
    show.session.set_stacks(stacks, show.session.type_defaults());
    show.play(3, show.stack);
    show.play(3, lobby.id);
    show.advance(show.stack, 1000, true);
    show.advance(lobby.id, 3000, true);
    show.clock.reset(show.session, show.stack, 0);
    show.clock.reset(show.session, lobby.id, 0);

    std::map<std::string, int, std::less<>> steps;
    constexpr AdvanceClock::Ms k_hour = 60 * 60 * 1000;
    for (AdvanceClock::Ms now = 0; now <= k_hour; now += 250) {
        for (const auto& step : show.clock.run(show.session, now)) {
            REQUIRE(step.tick.did_advance);
            ++steps[step.stack_id];
        }
    }
    CHECK(steps[show.stack] == 3600);
    CHECK(steps[lobby.id] == 1200);
    CHECK(show.clock.next_due(show.session) == k_hour + 1000);
}
