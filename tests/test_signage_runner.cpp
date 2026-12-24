// A session playing its schedule (signage::Runner): steps timed by the
// show's advance clock, turns that end, failures, edits, and a week of a
// realistic schedule, all on a clock the test keeps.

#include <catch2/catch_test_macros.hpp>

#include "counting_player.hpp"
#include "theme_test_helpers.hpp"

#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/session/advance_clock.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/signage/runner.hpp>
#include <seventhslide/signage/schedule.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

using nlohmann::json;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::model::OutputConfig;
using seventhslide::model::ServiceItem;
using seventhslide::model::SignageEntry;
using seventhslide::session::AdvanceClock;
using seventhslide::session::Session;
using seventhslide::signage::EntryProblem;
using seventhslide::signage::EntryTiming;
using seventhslide::signage::Instant;
using seventhslide::session::IStepTimer;
using seventhslide::signage::Runner;

namespace {

constexpr Instant k_second = 1000;
constexpr Instant k_minute = 60 * k_second;
constexpr Instant k_hour = 60 * k_minute;
constexpr Instant k_day = 24 * k_hour;

/// A song of ``cues`` cues: ``cues`` steps.
json song_data(int cues)
{
    std::string lyrics = "---[Verse:1]---\n";
    for (int i = 0; i < cues; ++i) {
        lyrics += "Line " + std::to_string(i + 1) + "\n[---][---]\n";
    }
    return {{"title", "Notices"}, {"lyrics", lyrics}, {"verse_order", "v1"}};
}

/// One entry of the schedule, with its times as instants.
struct Planned {
    SignageEntry entry;
    std::optional<Instant> starts;
    std::optional<Instant> ends;
};

Planned make(std::int64_t id,
             std::string item_type,
             json data,
             std::int64_t speed_ms,
             std::optional<Instant> starts = std::nullopt,
             std::optional<Instant> ends = std::nullopt)
{
    Planned p;
    p.entry.id = id;
    p.entry.item_type = std::move(item_type);
    p.entry.data = std::move(data);
    p.entry.speed_ms = speed_ms;
    p.starts = starts;
    p.ends = ends;
    return p;
}

Planned image(std::int64_t id,
              std::int64_t speed_ms,
              std::optional<Instant> starts = std::nullopt,
              std::optional<Instant> ends = std::nullopt)
{
    return make(id, "image", {{"filename", "picture" + std::to_string(id) + ".jpg"}}, speed_ms,
                starts, ends);
}

/// Who plays what, and when it changed.
struct Change {
    Instant at = 0;
    std::string stack;
    std::optional<std::int64_t> entry;

    [[nodiscard]] bool operator==(const Change&) const = default;
};

/// A show playing a schedule on Main (songs, video, Freeform) and Lobby in
/// front of it (pictures), on the test's clock.
struct Show final : IStepTimer {
    ApproxTextMeasurer measurer;
    Session session{measurer};
    AdvanceClock clock;
    seventhslide::test::Players players;
    Instant now = 0;
    std::string main;
    std::string lobby;
    std::vector<Planned> entries;
    std::set<std::string, std::less<>> looping;
    std::set<std::int64_t> not_ready;
    /// What is in trouble, by stack: none by default.
    std::function<bool(std::string_view)> trouble;
    std::vector<Change> timeline;
    Runner runner{session, *this};
    bool opened = false;

    Show()
    {
        OutputConfig oc;
        oc.name = "Main";
        seventhslide::test::set_look(oc, {{"width_px", 800}, {"height_px", 600}});
        session.set_outputs({oc});
        main = session.focused_stack_id();
        auto stacks = session.stack_defs();
        const auto added = seventhslide::model::add_stack(stacks, "Lobby", "info");
        REQUIRE(added.ok);
        lobby = added.id;
        auto defaults = session.type_defaults();
        defaults.for_type("image") = lobby;
        session.set_stacks(stacks, defaults);
        session.set_players(players.source());
    }

    void settings_set(std::string_view stack_id) override { clock.reset(session, stack_id, now); }
    void came_in(std::string_view stack_id) override { clock.restart(session, stack_id, now); }

    /// The session's rows and the Runner's timings from ``entries``, as an
    /// edit reaches both.
    void publish()
    {
        std::vector<ServiceItem> rows;
        std::vector<EntryTiming> timings;
        for (const auto& p : entries) {
            ServiceItem row;
            row.item_id = p.entry.id;
            row.item_type = p.entry.item_type;
            row.data = seventhslide::signage::play_data(p.entry);
            rows.push_back(std::move(row));
            timings.push_back({p.entry.id, p.starts, p.ends, p.entry.speed_ms});
        }
        if (opened) {
            session.replace_service_items(std::move(rows));
        } else {
            session.open_service(1, {}, std::move(rows));
            opened = true;
        }
        runner.set_schedule(std::move(timings), looping);
    }

    [[nodiscard]] Runner::Probe probe() const
    {
        Runner::Probe p;
        for (const auto& e : entries) {
            if (!not_ready.contains(e.entry.id)) {
                p.ready.insert(e.entry.id);
            }
        }
        p.in_trouble = trouble;
        return p;
    }

    /// Run now, and note what each stack plays when that changed.
    Runner::Outcome run()
    {
        const auto out = runner.run(now, probe());
        if (out.changed) {
            session.attach_players();
        }
        for (const auto& id : {main, lobby}) {
            const auto it = runner.states().find(id);
            const auto entry = it == runner.states().end() ? std::nullopt : it->second.playing;
            const auto last = std::find_if(timeline.rbegin(), timeline.rend(),
                                           [&](const Change& c) { return c.stack == id; });
            const auto was = last == timeline.rend() ? std::nullopt : last->entry;
            if (entry != was) {
                timeline.push_back({now, id, entry});
            }
        }
        return out;
    }

    /// Play on until ``until``: steps at their deadlines, plans at its wakes.
    void drive(Instant until)
    {
        auto out = run();
        while (true) {
            auto next = out.wake;
            if (const auto due = clock.next_due(session); due && (!next || *due < *next)) {
                next = due;
            }
            if (!next || *next > until) {
                now = until;
                break;
            }
            now = std::max(now, *next);
            runner.stepped(clock.run(session, now));
            out = run();
        }
    }

    [[nodiscard]] std::optional<std::int64_t> on(const std::string& stack) const
    {
        const auto it = runner.states().find(stack);
        return it == runner.states().end() ? std::nullopt : it->second.playing;
    }
    /// The line ``stack`` is on.
    [[nodiscard]] int line(const std::string& stack) const
    {
        return session.find_stack(stack)->program.player().line_cursor();
    }
    /// The changes on ``stack`` alone.
    [[nodiscard]] std::vector<Change> changes(const std::string& stack) const
    {
        std::vector<Change> out;
        for (const auto& c : timeline) {
            if (c.stack == stack) {
                out.push_back(c);
            }
        }
        return out;
    }
};

}  // namespace

TEST_CASE("Each step shows for its speed, and the entry ends after its last", "[signage][runner]")
{
    Show show;
    show.entries = {make(1, "song", song_data(3), 8 * k_second), make(2, "song", song_data(2), 8 * k_second)};
    show.publish();
    show.drive(5 * k_minute);
    const std::vector<Change> want{{0, show.main, 1}, {24 * k_second, show.main, 2},
                                   {40 * k_second, show.main, std::nullopt}};
    CHECK(show.changes(show.main) == want);
    // The steps came from the stack's auto-advance, which ran out with it.
    CHECK_FALSE(show.session.auto_advance(show.main).enabled);
    CHECK(show.session.service_item_index_on(show.main) == -1);
}

TEST_CASE("A picture shows for its time, and one Until it ends holds its stack until its end",
          "[signage][runner]")
{
    Show show;
    show.entries = {image(1, 10 * k_second), image(2, 0, std::nullopt, k_minute),
                    image(3, 10 * k_second)};
    show.publish();
    show.drive(5 * k_minute);
    const std::vector<Change> want{{0, show.lobby, 1},
                                   {10 * k_second, show.lobby, 2},
                                   {k_minute, show.lobby, 3},
                                   {k_minute + 10 * k_second, show.lobby, std::nullopt}};
    CHECK(show.changes(show.lobby) == want);
    CHECK(show.changes(show.main).empty());
}

TEST_CASE("A video plays to its end, or loops for a set time", "[signage][runner]")
{
    Show show;
    show.entries = {make(1, "video", {{"filename", "clip.mp4"}}, 0),
                    make(2, "video", {{"filename", "loop.mp4"}}, 30 * k_second)};
    show.publish();
    show.drive(10 * k_minute);
    // To the end: it plays until its file ends, however long that is.
    CHECK(show.on(show.main) == 1);
    CHECK_FALSE(show.session.service_items()[0].data.value("loop", true));
    auto* stack = show.session.find_stack(show.main);
    REQUIRE(stack != nullptr);
    // The app loads what the session hands out; then it plays to its end.
    auto& clip = show.players.video_of(stack->program);
    REQUIRE(clip.load("clip.mp4", false));
    show.drive(show.now);
    CHECK(show.on(show.main) == 1);
    clip.end();
    show.drive(show.now);
    CHECK(show.on(show.main) == 2);
    // A set time: the file loops, and the entry ends on time.
    CHECK(show.session.service_items()[1].data.value("loop", false));
    const auto began = show.now;
    show.drive(began + 29 * k_second);
    CHECK(show.on(show.main) == 2);
    show.drive(began + 31 * k_second);
    CHECK_FALSE(show.on(show.main));
}

TEST_CASE("A video switched between To the end and a set time loops, or stops, where it stands",
          "[signage][runner]")
{
    Show show;
    show.entries = {make(1, "video", {{"filename", "clip.mp4"}}, 0)};
    show.publish();
    show.drive(k_second);
    const auto* stack = show.session.find_stack(show.main);
    REQUIRE(stack != nullptr);
    const auto instance = stack->program.media_instance();
    CHECK_FALSE(stack->program.playback().loop);
    // Its copy edited in place, as the schedule reloads it.
    show.entries[0].entry.speed_ms = 30 * k_second;
    show.publish();
    (void)show.session.refresh_service_item(1);
    show.drive(2 * k_second);
    CHECK(stack->program.playback().loop);
    CHECK(stack->program.media_instance() == instance);
    show.entries[0].entry.speed_ms = 0;
    show.publish();
    (void)show.session.refresh_service_item(1);
    show.drive(3 * k_second);
    CHECK_FALSE(stack->program.playback().loop);
    CHECK(stack->program.media_instance() == instance);
}

TEST_CASE("An entry alone on a stack with Loop on plays again from its start after its turn",
          "[signage][runner]")
{
    Show show;
    show.looping = {show.main};
    show.entries = {make(1, "video", {{"filename", "clip.mp4"}}, 0)};
    show.publish();
    show.drive(k_second);
    const auto* stack = show.session.find_stack(show.main);
    REQUIRE(stack != nullptr);
    const auto first = stack->program.media_instance();
    auto& clip = show.players.video_of(stack->program);
    REQUIRE(clip.load("clip.mp4", false));
    clip.end();
    show.drive(2 * k_second);
    CHECK(show.on(show.main) == 1);
    // Landed anew: a new instance of the file, playing from its start.
    CHECK(stack->program.media_instance() != first);
    CHECK(stack->program.playback().is_playing);
}

TEST_CASE("An end in the middle of a step takes the entry off at once", "[signage][runner]")
{
    Show show;
    show.looping = {show.main};
    show.entries = {make(1, "song", song_data(4), 8 * k_second, std::nullopt, 12 * k_second),
                    make(2, "song", song_data(1), 8 * k_second)};
    show.publish();
    show.drive(13 * k_second);
    const std::vector<Change> want{{0, show.main, 1}, {12 * k_second, show.main, 2}};
    CHECK(show.changes(show.main) == want);
    // The next entry has its whole step from when it came in.
    show.drive(19 * k_second);
    CHECK(show.on(show.main) == 2);
}

TEST_CASE("An entry in trouble for ten seconds fails: it is reported and its turn ends",
          "[signage][runner]")
{
    Show show;
    show.looping = {show.main};
    show.entries = {make(1, "web", {{"url", "https://example.invalid/"}}, 0),
                    make(2, "song", song_data(1), 8 * k_second)};
    show.session.set_stacks(show.session.stack_defs(), [&] {
        auto d = show.session.type_defaults();
        d.for_type("web") = show.main;
        return d;
    }());
    show.trouble = [&](std::string_view stack) {
        return stack == show.main && show.on(show.main) == 1;
    };
    show.publish();
    show.drive(9 * k_second);
    CHECK(show.on(show.main) == 1);
    CHECK(show.runner.problems().empty());
    show.drive(10 * k_second);
    CHECK(show.on(show.main) == 2);
    REQUIRE(show.runner.problems().contains(1));
    CHECK(show.runner.problems().at(1) == EntryProblem::Failed);
    // Its next turn begins clean: the report stays until it plays again.
    show.trouble = {};
    show.drive(20 * k_second);
    CHECK(show.on(show.main) == 1);
    CHECK_FALSE(show.runner.problems().contains(1));
}

TEST_CASE("Trouble that passes and comes again counts afresh", "[signage][runner]")
{
    Show show;
    show.entries = {make(1, "video", {{"filename", "clip.mp4"}}, 0),
                    make(2, "song", song_data(1), 8 * k_second)};
    const auto trouble = [&](std::string_view stack) {
        return stack == show.main && show.on(show.main) == 1;
    };
    show.trouble = trouble;
    show.publish();
    show.drive(9 * k_second);
    show.trouble = {};
    show.drive(9 * k_second);
    show.trouble = trouble;
    // In trouble again from 9 seconds: ten seconds of it are up at 19.
    show.drive(18 * k_second);
    CHECK(show.on(show.main) == 1);
    CHECK(show.runner.problems().empty());
    show.drive(19 * k_second);
    CHECK(show.on(show.main) == 2);
    CHECK(show.runner.problems().contains(1));
}

TEST_CASE("An entry alone on a stack with Loop on that stays in trouble is tried anew every ten seconds",
          "[signage][runner]")
{
    Show show;
    show.looping = {show.main};
    show.entries = {make(1, "video", {{"filename", "clip.mp4"}}, 0)};
    show.trouble = [&](std::string_view stack) { return stack == show.main; };
    show.publish();
    show.drive(9 * k_second);
    const auto* stack = show.session.find_stack(show.main);
    REQUIRE(stack != nullptr);
    const auto first = stack->program.media_instance();
    show.drive(10 * k_second);
    CHECK(show.on(show.main) == 1);
    CHECK(stack->program.media_instance() != first);
    // Its trouble counts from when it landed again.
    CHECK(show.run().wake == 20 * k_second);
}

TEST_CASE("A due entry whose files are not here is passed over and reported", "[signage][runner]")
{
    Show show;
    show.entries = {image(1, 10 * k_second), image(2, 10 * k_second)};
    show.not_ready = {1};
    show.publish();
    show.drive(k_second);
    CHECK(show.on(show.lobby) == 2);
    REQUIRE(show.runner.problems().contains(1));
    CHECK(show.runner.problems().at(1) == EntryProblem::NotReady);
    // Its files arrive: no longer reported.
    show.not_ready.clear();
    show.drive(2 * k_second);
    CHECK(show.runner.problems().empty());
}

TEST_CASE("Edits to a playing entry apply at once", "[signage][runner]")
{
    Show show;
    show.looping = {show.main};
    show.entries = {make(1, "song", song_data(5), 10 * k_second),
                    make(2, "song", song_data(1), 10 * k_second)};
    show.publish();
    show.drive(5 * k_second);

    SECTION("A new speed applies from the next step")
    {
        show.entries[0].entry.speed_ms = 2 * k_second;
        show.publish();
        show.drive(9 * k_second);
        // The step on now keeps its time: 10 seconds from 0.
        CHECK(show.line(show.main) == 0);
        show.drive(10 * k_second);
        CHECK(show.line(show.main) == 1);
        // Then two seconds a step: steps 2, 3 and 4, and it ends at 18.
        show.drive(17 * k_second);
        CHECK(show.on(show.main) == 1);
        show.drive(18 * k_second);
        CHECK(show.on(show.main) == 2);
    }
    SECTION("A new end applies from now")
    {
        show.entries[0].ends = 7 * k_second;
        show.publish();
        show.drive(6 * k_second);
        CHECK(show.on(show.main) == 1);
        show.drive(7 * k_second);
        CHECK(show.on(show.main) == 2);
    }
    SECTION("An entry removed is taken off, and the next plays")
    {
        show.entries.erase(show.entries.begin());
        show.publish();
        show.drive(show.now);
        CHECK(show.on(show.main) == 2);
    }
    SECTION("An entry moved to another stack plays there, and its old stack moves on")
    {
        show.entries[0].entry.data["stack_id"] = show.lobby;
        show.publish();
        show.drive(show.now);
        CHECK(show.on(show.lobby) == 1);
        CHECK(show.on(show.main) == 2);
    }
}

TEST_CASE("A stack whose playing entry is removed goes on after the one before it",
          "[signage][runner]")
{
    Show show;
    show.looping = {show.main};
    for (std::int64_t id = 1; id <= 4; ++id) {
        show.entries.push_back(make(id, "song", song_data(1), 10 * k_second));
    }
    show.publish();
    show.drive(25 * k_second);
    REQUIRE(show.on(show.main) == 3);
    show.entries.erase(show.entries.begin() + 2);
    show.publish();
    show.drive(show.now);
    CHECK(show.on(show.main) == 4);
}

TEST_CASE("An entry whose stack is gone plays on its content's stack", "[signage][runner]")
{
    Show show;
    auto song = make(1, "song", song_data(1), 8 * k_second);
    song.entry.data["stack_id"] = show.lobby;
    show.entries = {song};
    show.publish();
    show.drive(k_second);
    CHECK(show.on(show.lobby) == 1);
    show.runner.stop();
    auto stacks = show.session.stack_defs();
    std::erase_if(stacks, [&](const auto& s) { return s.id == show.lobby; });
    show.session.set_stacks(stacks, seventhslide::model::StackTypeDefaults{});
    show.timeline.clear();
    show.drive(2 * k_second);
    CHECK(show.on(show.main) == 1);
    CHECK(show.session.service_item_index_on(show.main) == 0);
}

TEST_CASE("What else is put on a stack ends the turn of the entry it replaced", "[signage][runner]")
{
    Show show;
    show.looping = {show.main};
    show.entries = {make(1, "song", song_data(3), 10 * k_second),
                    make(2, "song", song_data(3), 10 * k_second)};
    show.publish();
    show.drive(k_second);
    CHECK(show.on(show.main) == 1);
    (void)show.session.select_service_item(1, false, seventhslide::session::Land::Live);
    show.drive(2 * k_second);
    CHECK(show.on(show.main) == 2);
}

TEST_CASE("Stopping clears what the schedule plays, and leaves the rest", "[signage][runner]")
{
    Show show;
    seventhslide::session::AutoAdvanceState operators;
    operators.enabled = true;
    operators.interval_ms = 5000;
    show.session.set_auto_advance(show.lobby, operators);
    show.entries = {image(1, 0)};
    show.publish();
    show.drive(k_second);
    CHECK(show.on(show.lobby) == 1);
    CHECK_FALSE(show.session.auto_advance(show.lobby).enabled);
    show.runner.stop();
    CHECK(show.runner.states().empty());
    CHECK(show.session.occupied_stacks().empty());
    // The stack steps again as the operator had it.
    CHECK(show.session.auto_advance(show.lobby).enabled);
    CHECK(show.session.auto_advance(show.lobby).interval_ms == 5000);
}

TEST_CASE("A week of a realistic schedule plays as the rules say", "[signage][runner][week]")
{
    // Monday 00:00 is the epoch of the test's week.
    Show show;
    show.looping = {show.main};
    // Main, round and round: a welcome picture for 10 seconds and the notices
    // a step each 8 seconds; on Wednesday from noon to one, a sale video of 20
    // seconds joins them.
    auto welcome = make(1, "image", {{"filename", "welcome.jpg"}}, 10 * k_second);
    welcome.entry.data["stack_id"] = show.main;
    auto notices = make(2, "song", song_data(3), 8 * k_second);
    auto sale = make(3, "video", {{"filename", "sale.mp4"}}, 20 * k_second, 2 * k_day + 12 * k_hour,
                     2 * k_day + 13 * k_hour);
    show.entries = {welcome, notices, sale};
    // Lobby, once each: each day's breakfast menu from 6 to 11 and lunch menu
    // from 11 to 3, each held until its end; nothing at night.
    std::int64_t id = 10;
    for (int d = 0; d < 7; ++d) {
        show.entries.push_back(image(id++, 0, d * k_day + 6 * k_hour, d * k_day + 11 * k_hour));
        show.entries.push_back(image(id++, 0, d * k_day + 11 * k_hour, d * k_day + 15 * k_hour));
    }
    show.publish();
    show.drive(7 * k_day);

    // Lobby: each menu at its start, taken off at its end, and clear at night.
    std::vector<Change> lobby;
    id = 10;
    for (int d = 0; d < 7; ++d) {
        lobby.push_back({d * k_day + 6 * k_hour, show.lobby, id++});
        lobby.push_back({d * k_day + 11 * k_hour, show.lobby, id++});
        lobby.push_back({d * k_day + 15 * k_hour, show.lobby, std::nullopt});
    }
    CHECK(show.changes(show.lobby) == lobby);

    // Main: welcome 10 s, notices 24 s, round and round; in the sale's hour,
    // the sale's 20 s after the notices. Taken off at one if it plays then.
    const auto main = show.changes(show.main);
    REQUIRE(main.size() > 1000);
    const auto sale_from = 2 * k_day + 12 * k_hour;
    const auto sale_until = 2 * k_day + 13 * k_hour;
    Instant at = 0;
    std::int64_t expect = 1;
    int sales = 0;
    for (const auto& c : main) {
        INFO("at " << c.at << " ms");
        REQUIRE(c.entry == expect);
        REQUIRE(c.at == at);
        Instant length = expect == 1 ? 10 * k_second : expect == 2 ? 24 * k_second : 20 * k_second;
        if (expect == 2) {
            expect = (at + length >= sale_from && at + length < sale_until) ? 3 : 1;
        } else if (expect == 3) {
            ++sales;
            expect = 1;
            length = std::min(length, sale_until - at);
        } else {
            expect = 2;
        }
        at += length;
    }
    // A sale each round of 54 seconds through the hour.
    CHECK((sales == 66 || sales == 67));
    CHECK(show.runner.problems().empty());
}

TEST_CASE("An audio entry fades by the fades its copy keeps, not the library file's now",
          "[signage][runner]")
{
    Show show;
    show.session.set_audio_file_fades({{"hymn.mp3", {{"fade_in_ms", 4000}}}});
    auto kept = make(1, "audio", {{"filename", "hymn.mp3"}, {"audio_fades", {{"fade_in_ms", 1500}}}}, 0);
    show.entries = {kept};
    show.publish();
    show.drive(k_second);
    const auto fades = show.session.audio_fades_on(show.main);
    REQUIRE_FALSE(fades.empty());
    // The content tier comes first by default: the copy's fade in, 1.5 s.
    CHECK(fades.begin()->second.fade_in_ms == 1500);
}
