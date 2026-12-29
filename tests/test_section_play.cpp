// A service's sections played as a whole (session::SectionPlay): each item
// after the one before, on its own stack, paced by its divider, on a clock
// the test keeps.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "counting_player.hpp"
#include "session_stacks.hpp"
#include "verse_helpers.hpp"

#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/session/advance_clock.hpp>
#include <seventhslide/session/section_play.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/session/timer_board.hpp>

#include <nlohmann/json.hpp>

#include <QDateTime>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using nlohmann::json;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::model::Action;
using seventhslide::model::ClearAction;
using seventhslide::model::MediaAction;
using seventhslide::model::MediaWork;
using seventhslide::model::MixerAction;
using seventhslide::model::OutputConfig;
using seventhslide::model::PlayAction;
using seventhslide::model::Section;
using seventhslide::model::ServiceItem;
using seventhslide::session::AdvanceClock;
using seventhslide::session::IStepTimer;
using seventhslide::session::SectionPlay;
using seventhslide::session::Session;
using seventhslide::session::StackSide;

namespace {

using Ms = AdvanceClock::Ms;
constexpr Ms k_second = 1000;

ServiceItem divider(std::int64_t id, Section section = {})
{
    ServiceItem item{.item_id = id,
                     .item_type = std::string(seventhslide::model::k_item_type_divider),
                     .data = {{"title", "Section " + std::to_string(id)}}};
    seventhslide::model::set_section(item.data, section);
    return item;
}

ServiceItem song(std::int64_t id, int slides)
{
    return {.item_id = id, .item_type = "song",
            .data = {{"title", "Song " + std::to_string(id)},
                     {"lyrics", seventhslide::test::numbered_verse(slides)},
                     {"verse_order", "v1"}}};
}

ServiceItem picture(std::int64_t id)
{
    return {.item_id = id, .item_type = "image",
            .data = {{"filename", "picture" + std::to_string(id) + ".jpg"}}};
}

/// Video or sound (``type``); ``extra`` its other data (``loop``, ``autoplay``).
ServiceItem media(std::int64_t id, const char* type, json extra = json::object())
{
    ServiceItem item{.item_id = id, .item_type = type,
                     .data = {{"filename", "file" + std::to_string(id)}}};
    item.data.update(extra);
    return item;
}

ServiceItem with(ServiceItem item, const std::vector<seventhslide::model::Action>& actions)
{
    seventhslide::model::set_actions(item, actions);
    return item;
}

/// The lists of actions the settings hook was given.
using Calls = std::vector<std::vector<Action>>;

/// A show with Main (songs, video), Lobby in front of it (pictures) and
/// Music (sound), playing sections on the test's clock as the app does:
/// steps at their deadlines, a check after each change.
struct Show final : IStepTimer {
    ApproxTextMeasurer measurer;
    Session session{measurer};
    AdvanceClock clock;
    seventhslide::test::Players players;
    Ms now = 0;
    std::string main;
    std::string lobby;
    std::string music;
    SectionPlay play{session, *this};

    Show()
    {
        session.set_outputs({OutputConfig{.name = "Main"}});
        main = session.focused_stack_id();
        lobby = seventhslide::test::add_stack(session, "Lobby", "info", {"image"});
        music = seventhslide::test::add_stack(session, "Music", "music", {"audio"});
        session.set_players(players.source());
    }

    void settings_set(std::string_view stack_id) override { clock.reset(session, stack_id, now); }
    void came_in(std::string_view stack_id) override { clock.restart(session, stack_id, now); }

    void open(std::vector<ServiceItem> rows) { session.open_service(1, {}, std::move(rows)); }

    bool start(std::int64_t divider_id)
    {
        const bool ok = play.start(divider_id);
        session.attach_players();
        return ok;
    }

    /// Look again after a change, as the app does once it is done.
    void settle()
    {
        if (play.check()) {
            session.attach_players();
        }
    }

    void drive(Ms until)
    {
        settle();
        while (true) {
            const auto due = clock.next_due(session);
            if (!due || *due > until) {
                now = std::max(now, until);
                return;
            }
            now = std::max(now, *due);
            play.stepped(clock.run(session, now));
            settle();
        }
    }

    /// The item ``stack`` shows live.
    [[nodiscard]] std::optional<std::int64_t> on(const std::string& stack) const
    {
        return session.find_stack(stack)->program.service_item_id();
    }
    [[nodiscard]] int line(const std::string& stack) const
    {
        return session.find_stack(stack)->program.player().line_cursor();
    }
    [[nodiscard]] bool advancing(const std::string& stack) const
    {
        return session.auto_advance(stack).enabled;
    }
};

}  // namespace

TEST_CASE("A section shows each slide for its time, then plays its next item", "[session][section]")
{
    Show show;
    show.open({divider(1), song(2, 3), song(3, 2), divider(4), song(5, 1)});
    show.session.set_focused_stack_id(show.lobby);
    REQUIRE(show.start(1));
    CHECK(show.play.playing() == std::vector<std::int64_t>{1});
    CHECK(show.on(show.main) == 2);
    // Played from the divider, the operator's place is left alone.
    CHECK(show.session.focused_stack_id() == show.lobby);

    show.drive(8 * k_second);
    CHECK(show.line(show.main) == 1);
    show.drive(24 * k_second - 1);
    CHECK(show.on(show.main) == 2);
    show.drive(24 * k_second);
    CHECK(show.on(show.main) == 3);
    CHECK(show.line(show.main) == 0);

    // Without Loop it stops after its last item, which stays, and does not
    // go on into the next section.
    show.drive(10 * 60 * k_second);
    CHECK(show.on(show.main) == 3);
    CHECK(show.line(show.main) == 1);
    CHECK(show.play.playing().empty());
    CHECK_FALSE(show.advancing(show.main));
}

TEST_CASE("A section's time is its divider's", "[session][section]")
{
    Show show;
    show.open({divider(1, {.advance_ms = 3 * static_cast<int>(k_second)}), picture(2), picture(3)});
    REQUIRE(show.start(1));
    show.drive(3 * k_second - 1);
    CHECK(show.on(show.lobby) == 2);
    show.drive(3 * k_second);
    CHECK(show.on(show.lobby) == 3);
}

TEST_CASE("Each item plays on its own stack, and what an earlier one showed stays", "[session][section]")
{
    Show show;
    show.open({divider(1), media(2, "audio", {{"loop", true}}), picture(3), song(4, 1)});
    REQUIRE(show.start(1));
    CHECK(show.on(show.music) == 2);
    auto& sound = show.players.audio_of(show.session.find_stack(show.music)->program);

    // Looping music shows for the section's time like a picture, then plays
    // on under what comes after it.
    show.drive(8 * k_second);
    CHECK(show.on(show.lobby) == 3);
    show.drive(16 * k_second);
    CHECK(show.on(show.main) == 4);
    CHECK(show.on(show.lobby) == 3);
    CHECK(show.on(show.music) == 2);
    CHECK(sound.unloads == 0);
    CHECK(sound.pauses == 0);
}

TEST_CASE("A video or sound that stops at its end plays to it", "[session][section]")
{
    Show show;
    show.open({divider(1), media(2, "video"), media(3, "audio"), picture(4)});
    REQUIRE(show.start(1));
    CHECK_FALSE(show.advancing(show.main));
    // The app loads what the session hands out.
    auto& clip = show.players.video_of(show.session.find_stack(show.main)->program);
    REQUIRE(clip.load("file2", false));

    // However long it runs, it holds the section.
    show.drive(10 * 60 * k_second);
    CHECK(show.on(show.main) == 2);
    CHECK(show.on(show.music) == std::nullopt);
    clip.end();
    show.drive(show.now);
    CHECK(show.on(show.music) == 3);

    auto& sound = show.players.audio_of(show.session.find_stack(show.music)->program);
    REQUIRE(sound.load("file3", false));
    show.drive(show.now + 10 * 60 * k_second);
    CHECK(show.on(show.lobby) == std::nullopt);
    sound.end();
    show.drive(show.now);
    CHECK(show.on(show.lobby) == 4);
}

TEST_CASE("A video that waits to be played shows for the section's time", "[session][section]")
{
    Show show;
    show.open({divider(1), media(2, "video", {{"autoplay", false}}), picture(3)});
    REQUIRE(show.start(1));
    CHECK(show.advancing(show.main));
    CHECK_FALSE(show.session.find_stack(show.main)->program.playback().is_playing);
    show.drive(8 * k_second);
    CHECK(show.on(show.lobby) == 3);
}

TEST_CASE("A section's videos start though videos sent live wait for Play", "[session][section]")
{
    Show show;
    show.session.set_autoplay_videos(false);
    show.open({divider(1), with(picture(2), {PlayAction{3}}), media(3, "video"), media(4, "video")});
    const auto playing = [&] {
        return show.session.find_stack(show.main)->program.playback().is_playing;
    };

    // The one that an item's action plays, then an item of its own.
    REQUIRE(show.start(1));
    CHECK(show.on(show.main) == 3);
    CHECK(playing());
    show.drive(8 * k_second);
    CHECK(show.on(show.main) == 4);
    CHECK(playing());
}

TEST_CASE("With Loop a section starts again after its last item", "[session][section]")
{
    Show show;
    show.open({divider(1, {.loop = true}), song(2, 2), picture(3), divider(4), song(5, 1)});
    REQUIRE(show.start(1));
    show.drive(16 * k_second);
    CHECK(show.on(show.lobby) == 3);
    show.drive(24 * k_second);
    CHECK(show.on(show.main) == 2);
    CHECK(show.line(show.main) == 0);
    show.drive(40 * k_second);
    CHECK(show.play.playing() == std::vector<std::int64_t>{1});
    CHECK(show.advancing(show.lobby));
}

TEST_CASE("A section of one item with Loop shows it again", "[session][section]")
{
    Show show;
    show.open({divider(1, {.loop = true}), song(2, 2)});
    REQUIRE(show.start(1));
    show.drive(16 * k_second);
    CHECK(show.on(show.main) == 2);
    CHECK(show.line(show.main) == 0);
    CHECK(show.play.playing() == std::vector<std::int64_t>{1});
    CHECK(show.advancing(show.main));
}

TEST_CASE("With Play next section the next section plays after the last item", "[session][section]")
{
    Show show;
    show.open({divider(1, {.play_next = true}), song(2, 1),
               divider(3),
               divider(4, {.advance_ms = 3 * static_cast<int>(k_second)}), picture(5), picture(6),
               divider(7), song(8, 1)});
    REQUIRE(show.start(1));
    show.drive(8 * k_second);
    // The empty section is skipped, and the next one keeps its own time.
    CHECK(show.play.playing() == std::vector<std::int64_t>{4});
    CHECK(show.on(show.lobby) == 5);
    CHECK(show.on(show.main) == 2);
    CHECK_FALSE(show.advancing(show.main));
    show.drive(11 * k_second);
    CHECK(show.on(show.lobby) == 6);
    // Section 4 does not play the next one.
    show.drive(60 * k_second);
    CHECK(show.play.playing().empty());
    CHECK(show.on(show.main) == 2);
}

TEST_CASE("A section set to loop does not go on to the next", "[session][section]")
{
    Show show;
    show.open({divider(1, {.loop = true, .play_next = true}), song(2, 1), divider(3), picture(4)});
    REQUIRE(show.start(1));
    show.drive(60 * k_second);
    CHECK(show.play.playing() == std::vector<std::int64_t>{1});
    CHECK(show.on(show.lobby) == std::nullopt);
}

TEST_CASE("Play next section stops where no section follows", "[session][section]")
{
    Show show;
    show.open({divider(1), song(2, 1), divider(3, {.play_next = true}), picture(4)});
    REQUIRE(show.start(3));
    show.drive(60 * k_second);
    CHECK(show.play.playing().empty());
    CHECK(show.on(show.lobby) == 4);
    CHECK(show.on(show.main) == std::nullopt);
}

TEST_CASE("A next section that plays already plays on", "[session][section]")
{
    Show show;
    show.open({divider(1, {.play_next = true}), song(2, 2),
               divider(3, {.loop = true}), picture(4), picture(5)});
    REQUIRE(show.start(3));
    show.drive(8 * k_second);
    REQUIRE(show.start(1));
    show.drive(24 * k_second);
    CHECK(show.play.playing() == std::vector<std::int64_t>{3});
    // At its own place, not from its first item.
    show.drive(31 * k_second);
    CHECK(show.on(show.lobby) == 5);
}

TEST_CASE("Rows an item's action played are passed over after it", "[session][section][actions]")
{
    Show show;
    show.open({divider(1), with(song(2, 1), {PlayAction{4}}), picture(3), picture(4), picture(5)});
    REQUIRE(show.start(1));
    CHECK(show.on(show.main) == 2);
    CHECK(show.on(show.lobby) == 4);
    show.drive(8 * k_second);
    CHECK(show.on(show.lobby) == 3);
    show.drive(16 * k_second);
    CHECK(show.on(show.lobby) == 5);
}

TEST_CASE("A section starts again from its first item, though an action played it", "[session][section][actions]")
{
    Show show;
    show.open({divider(1, {.loop = true}), picture(2), with(song(3, 1), {PlayAction{2}}), picture(4)});
    REQUIRE(show.start(1));
    show.drive(16 * k_second);
    CHECK(show.on(show.lobby) == 4);
    show.drive(24 * k_second);
    CHECK(show.on(show.lobby) == 2);
}

TEST_CASE("The next section plays whole, whatever actions played in the one before", "[session][section][actions]")
{
    Show show;
    show.open({divider(1, {.play_next = true}), with(song(2, 1), {PlayAction{5}}), picture(3), divider(4), picture(5)});
    REQUIRE(show.start(1));
    show.drive(8 * k_second);
    CHECK(show.on(show.lobby) == 3);
    show.drive(16 * k_second);
    CHECK(show.play.playing() == std::vector<std::int64_t>{4});
    CHECK(show.on(show.lobby) == 5);
}

TEST_CASE("A divider's actions run once, as its section begins, before its first item's",
          "[session][section][actions]")
{
    Show show;
    show.open({with(divider(1, {.loop = true}), {ClearAction{show.music}, PlayAction{5}, PlayAction{9}}),
               with(song(2, 1), {PlayAction{6}}), song(3, 1), divider(4), media(5, "audio"),
               media(6, "audio"), with(divider(7), {ClearAction{show.main}}), song(8, 1), picture(9)});
    REQUIRE(show.start(1));
    CHECK(show.on(show.main) == 2);
    CHECK(show.on(show.music) == 6);
    CHECK(show.on(show.lobby) == 9);

    // Round again, only the item's do.
    show.session.clear_stack(show.lobby);
    show.session.clear_stack(show.music);
    show.drive(16 * k_second);
    CHECK(show.on(show.main) == 2);
    CHECK(show.on(show.music) == 6);
    CHECK_FALSE(show.on(show.lobby));

    // A divider cannot clear its own first item away.
    REQUIRE(show.start(7));
    CHECK(show.on(show.main) == 8);
}

TEST_CASE("A section's freezes hold what showed before its item", "[session][section][actions]")
{
    using seventhslide::model::Display;
    using seventhslide::model::DisplayAction;
    using Of = DisplayAction::Of;
    Show show;
    const DisplayAction all{.what = Display::Freeze};
    const DisplayAction own{.what = Display::Freeze, .of = Of::Stack, .id = show.main};
    auto before = song(1, 1);
    before.data["lyrics"] = seventhslide::test::numbered_verse(1, "Before ");
    show.open({before, with(divider(2), {own, all}), song(3, 1), divider(4), with(song(5, 1), {all})});
    const std::string by = GENERATE("section", "item", "sent item", "cued item");
    CAPTURE(by);
    REQUIRE(show.session.select_service_item(0));
    if (by == "sent item") {
        REQUIRE(show.session.select_service_item(2));
    } else if (by == "cued item") {
        show.session.set_preview_stacks({show.main});
        REQUIRE(show.session.select_service_item(2));
        REQUIRE_FALSE(show.session.global_freeze());
        REQUIRE(show.session.transition(show.main));
    } else {
        REQUIRE(show.start(by == "section" ? 2 : 4));
    }
    REQUIRE(show.on(show.main) == (by == "item" ? 5 : 3));
    // It would never show, frozen before it came.
    CHECK_FALSE(show.session.stack_is_frozen(show.main));
    REQUIRE(show.session.global_freeze());
    CHECK(seventhslide::model::plain_text(show.session.scene_frames().front().text->lines.front().runs)
              .starts_with("Before"));
}

TEST_CASE("The actions that change settings go to the hook in one call, before anything lands",
          "[session][section][actions][preview]")
{
    using seventhslide::model::Display;
    using seventhslide::model::DisplayAction;
    using Of = MixerAction::Of;
    using Work = MixerAction::Work;
    Show show;
    const MixerAction level{Work::Level, Of::Stack, show.main, -20.0};
    const MixerAction mute{Work::Mute, Of::Stack, show.main};
    const DisplayAction lobby{.what = Display::Freeze, .of = DisplayAction::Of::Stack, .id = show.lobby};
    // Each freeze is listed after what it still comes before.
    show.open({song(1, 1), picture(5), with(divider(2), {level, lobby}),
               with(song(3, 1), {mute, PlayAction{4}, DisplayAction{.what = Display::Freeze}}), media(4, "audio")});
    const std::string by = GENERATE("header", "sent item", "cued item", "section");
    CAPTURE(by);
    const bool header = by == "header";
    REQUIRE(show.session.select_service_item(1));
    REQUIRE(show.session.select_service_item(0));
    Calls calls;
    show.session.set_settings_hook([&](const std::vector<Action>& actions) {
        calls.push_back(actions);
        CHECK(show.on(show.main) == 1);
        CHECK_FALSE(show.on(show.music));
        CHECK(show.session.stack_is_frozen(show.lobby));
        CHECK(show.session.global_freeze() == !header);
    });
    if (header) {
        REQUIRE(show.session.start_section(2));
    } else if (by == "sent item") {
        REQUIRE(show.session.select_service_item(3));
    } else if (by == "cued item") {
        show.session.set_preview_stacks({show.main});
        REQUIRE(show.session.select_service_item(3));
        CHECK(calls.empty());
        REQUIRE(show.session.transition(show.main));
    } else {
        REQUIRE(show.start(2));
    }
    CHECK(calls == (header ? Calls{{level}} : Calls{{level, mute}}));
    CHECK(show.on(show.main) == (header ? 1 : 3));
    CHECK(show.on(show.music).has_value() == !header);
}

TEST_CASE("A mixer action with no strip to work is passed over", "[session][section][actions]")
{
    using Of = MixerAction::Of;
    using Work = MixerAction::Work;
    Show show;
    show.session.set_outputs({OutputConfig{.id = "on", .name = "On"}, OutputConfig{.id = "off", .name = "Off"}});
    show.session.set_outputs_off({"off"});
    const MixerAction off{Work::Mute, Of::Output, "off"};
    const MixerAction on{Work::Mute, Of::Output, "on"};
    show.open({with(song(1, 1), {off}),
               with(song(2, 1), {MixerAction{Work::Mute, Of::Stack, "gone"},
                                 MixerAction{Work::Mute, Of::Output, "gone"}, off, on})});
    Calls calls;
    show.session.set_settings_hook([&](const std::vector<Action>& actions) { calls.push_back(actions); });
    REQUIRE(show.session.select_service_item(0));
    CHECK(calls.empty());
    REQUIRE(show.session.select_service_item(1));
    CHECK(calls == Calls{{on}});

    // With no hook set the item still goes live.
    show.session.set_settings_hook({});
    REQUIRE(show.session.select_service_item(0));
    REQUIRE(show.session.select_service_item(1));
    CHECK(show.on(show.main) == 2);
    CHECK(calls.size() == 1);
}

TEST_CASE("A divider asks for a timer once, and its item each time round", "[session][section][actions][timers]")
{
    using seventhslide::model::TimerAction;
    using seventhslide::model::TimerWork;
    using Asked = std::vector<TimerAction>;
    Show show;
    seventhslide::session::TimerBoard board;
    (void)board.set_timers({{.uid = "a", .name = "Sermon"}}, QDateTime::currentDateTime());
    show.session.set_timers(std::make_shared<const seventhslide::session::TimerBoard>(board));
    const TimerAction start{TimerWork::Start, "a"};
    const TimerAction reset{TimerWork::Reset, "a"};
    show.open({with(divider(1, {.loop = true}), {start}), with(song(2, 1), {reset}), song(3, 1)});
    REQUIRE(show.start(1));
    CHECK(show.session.take_timers_asked() == Asked{start, reset});
    show.drive(16 * k_second);
    REQUIRE(show.on(show.main) == 2);
    CHECK(show.session.take_timers_asked() == Asked{reset});
}

TEST_CASE("What a divider's action played in its own section is not played again", "[session][section][actions]")
{
    Show show;
    show.open({with(divider(1, {.loop = true}), {PlayAction{4}}), picture(2), picture(3), media(4, "audio")});
    REQUIRE(show.start(1));
    CHECK(show.on(show.music) == 4);
    show.drive(16 * k_second);
    CHECK(show.on(show.lobby) == 2);
    show.drive(32 * k_second);
    CHECK(show.on(show.lobby) == 2);
    CHECK(show.play.playing() == std::vector<std::int64_t>{1});
}

TEST_CASE("An item whose action could not run plays in its turn", "[session][section][actions]")
{
    Show show;
    show.open({with(divider(1), {PlayAction{3}}), song(2, 1), song(3, 1)});
    REQUIRE(show.start(1));
    CHECK(show.on(show.main) == 2);
    show.drive(8 * k_second);
    CHECK(show.on(show.main) == 3);
}

TEST_CASE("Music an action plays again plays on, from its start once it has ended", "[session][actions]")
{
    Show show;
    show.open({with(song(1, 1), {PlayAction{2}}), media(2, "audio")});
    REQUIRE(show.session.select_service_item(0));
    show.session.attach_players();
    auto& sound = show.players.audio_of(show.session.find_stack(show.music)->program);
    REQUIRE(sound.load("file2", false));
    sound.play();
    sound.position = 30;

    REQUIRE(show.session.select_service_item(0));
    CHECK(sound.is_playing());
    CHECK(sound.position == 30);

    sound.pause();
    REQUIRE(show.session.select_service_item(0));
    CHECK(sound.is_playing());
    CHECK(sound.position == 30);

    sound.end();
    REQUIRE(show.session.select_service_item(0));
    CHECK(sound.is_playing());
    CHECK(sound.position == 0);
}

TEST_CASE("What waits for Play waits however often an action plays it", "[session][actions]")
{
    Show show;
    show.open({with(song(1, 1), {PlayAction{2}}), media(2, "audio", {{"autoplay", false}})});
    for (int i = 0; i < 2; ++i) {
        REQUIRE(show.session.select_service_item(0));
        CHECK(show.on(show.music) == 2);
        CHECK_FALSE(show.session.find_stack(show.music)->program.playback().is_playing);
    }
}

TEST_CASE("In a section, an action plays a paused video though videos sent live wait for Play",
          "[session][section][actions]")
{
    Show show;
    show.session.set_autoplay_videos(false);
    show.open({divider(1, {.loop = true}), with(picture(2), {PlayAction{5}}), picture(3), divider(4),
               media(5, "video")});
    REQUIRE(show.start(1));
    auto& program = show.session.find_stack(show.main)->program;
    REQUIRE(program.media_pause());
    show.drive(16 * k_second);
    CHECK(show.on(show.lobby) == 2);
    CHECK(show.on(show.main) == 5);
    CHECK(program.playback().is_playing);
}

TEST_CASE("An item's actions work the video or audio on another stack", "[session][actions]")
{
    Show show;
    show.open({song(1, 1)});
    const auto act = [&show](MediaWork work, int seconds = 0) {
        show.session.patch_service_item_data(1, with(song(1, 1), {MediaAction{work, show.music, seconds}}).data);
        REQUIRE(show.session.select_service_item(0));
    };
    auto& live = show.session.find_stack(show.music)->program;
    show.session.play_media({.kind = seventhslide::model::ContentKind::Audio, .data = {{"filename", "bed.wav"}}},
                            show.music);
    show.session.attach_players();
    auto& sound = show.players.audio_of(live);
    REQUIRE(sound.load("bed.wav", false));
    sound.duration = 100;
    sound.play();
    sound.position = 30;

    act(MediaWork::Pause);
    CHECK_FALSE(sound.is_playing());
    CHECK(sound.position == 30);
    // Moved while it is paused, it stays paused.
    act(MediaWork::Seek, 75);
    CHECK(sound.position == 75);
    act(MediaWork::Skip, -10);
    CHECK(sound.position == 65);
    CHECK_FALSE(sound.is_playing());
    CHECK(live.playback().position_sec == 65);
    act(MediaWork::Play);
    CHECK(sound.is_playing());
    CHECK(sound.position == 65);
    act(MediaWork::Restart);
    CHECK(sound.restarts == 1);

    // No further than either end, once its length is known.
    act(MediaWork::Skip, 1000);
    CHECK(sound.position == 100);
    act(MediaWork::Skip, -1000);
    CHECK(sound.position == 0);
    sound.duration = 0;
    act(MediaWork::Skip, 1000);
    CHECK(sound.position == 1000);

    // Played to its end, it stays stopped where it is moved to.
    sound.end();
    act(MediaWork::Seek, 10);
    CHECK(sound.position == 10);
    CHECK_FALSE(sound.is_playing());
    sound.end();
    act(MediaWork::Skip, -5);
    CHECK_FALSE(sound.is_playing());

    // Nothing there to work: the item goes live all the same.
    REQUIRE(show.session.clear_stack(show.music));
    act(MediaWork::Play);
    CHECK_FALSE(live.occupied());
    CHECK(show.on(show.main) == 1);
}

TEST_CASE("A media action works what the action before it played", "[session][actions]")
{
    Show show;
    show.open({with(song(1, 1), {PlayAction{2}, MediaAction{MediaWork::Seek, show.music, 90},
                                 MediaAction{MediaWork::Skip, show.music, 5},
                                 MediaAction{MediaWork::Pause, show.music}}),
               media(2, "audio"), media(3, "audio")});
    REQUIRE(show.session.select_service_item(2));
    show.session.attach_players();
    auto& before = show.players.audio_of(show.session.find_stack(show.music)->program);
    REQUIRE(before.load("file3", false));

    // Its file opens afterwards, from what is kept here.
    REQUIRE(show.session.select_service_item(0));
    const auto& live = show.session.find_stack(show.music)->program;
    CHECK(live.service_item_id() == 2);
    CHECK(live.playback().position_sec == 95);
    CHECK_FALSE(live.playback().is_playing);
    CHECK(before.position == 0);
}

TEST_CASE("An item cannot work the media on its own stack", "[session][section][actions]")
{
    Show show;
    const MediaAction pause{MediaWork::Pause, show.main};
    show.open({with(divider(1), {pause, MediaAction{MediaWork::Pause, show.music}}), media(2, "video"), song(3, 1)});
    const auto& rows = show.session.service_items();
    CHECK(show.session.takes_action(rows[0], pause));
    CHECK_FALSE(show.session.takes_action(rows[1], pause));
    CHECK(show.session.takes_action(rows[1], MediaAction{MediaWork::Pause, show.music}));
    CHECK_FALSE(show.session.takes_action(rows[0], MediaAction{MediaWork::Pause, "gone"}));

    // Started by an item on it, a section leaves that stack's alone; used, its header does not.
    show.session.play_media({.kind = seventhslide::model::ContentKind::Audio, .data = {{"filename", "bed.wav"}}},
                            show.music);
    REQUIRE(show.session.select_service_item(1));
    CHECK(show.session.find_stack(show.main)->program.playback().is_playing);
    CHECK_FALSE(show.session.find_stack(show.music)->program.playback().is_playing);
    REQUIRE(show.session.start_section(0));
    CHECK_FALSE(show.session.find_stack(show.main)->program.playback().is_playing);
}

TEST_CASE("An item's output action names an output and a stack there are", "[session][section][actions]")
{
    using seventhslide::model::OutputAction;
    using seventhslide::model::OutputWork;
    Show show;
    const auto output = show.session.outputs().front().id;
    // Its own stack too: another output may show it.
    const OutputAction own{OutputWork::HideStack, show.main, output};
    const OutputAction words{OutputWork::ShowContent, "song", output};
    show.open({with(song(1, 1), {own, words, ClearAction{show.lobby}})});
    const auto& row = show.session.service_items().front();
    CHECK(show.session.takes_action(row, own));
    CHECK(show.session.takes_action(row, words));
    CHECK_FALSE(show.session.takes_action(row, OutputAction{OutputWork::HideStack, "gone", output}));
    CHECK_FALSE(show.session.takes_action(row, OutputAction{OutputWork::HideStack, show.main, "gone"}));
    CHECK_FALSE(show.session.takes_action(row, OutputAction{OutputWork::ShowContent, "song", "gone"}));

    // It lands, and its other actions run.
    show.session.play_media({.kind = seventhslide::model::ContentKind::Image, .data = {{"filename", "a.jpg"}}},
                            show.lobby);
    REQUIRE(show.session.select_service_item(0));
    CHECK(show.session.find_stack(show.main)->program.service_item_id() == 1);
    CHECK(show.session.find_stack(show.lobby)->program.content_kind()
          == seventhslide::model::ContentKind::Empty);
}

TEST_CASE("A divider's action does not play a section on its first item's stack", "[session][section][actions]")
{
    Show show;
    show.open({with(divider(1), {PlayAction{3}}), song(2, 1), divider(3), song(4, 1)});
    REQUIRE(show.start(1));
    show.settle();
    CHECK(show.on(show.main) == 2);
    CHECK(show.play.playing() == std::vector<std::int64_t>{1});
}

TEST_CASE("A section an action plays starts after the other actions", "[session][section][actions]")
{
    Show show;
    show.open({with(song(1, 1), {PlayAction{2}, PlayAction{5}}), divider(2), picture(3), divider(4), picture(5)});
    REQUIRE(show.session.select_service_item(0));
    CHECK(show.on(show.lobby) == 5);
    show.settle();
    CHECK(show.on(show.lobby) == 3);
    CHECK(show.play.playing() == std::vector<std::int64_t>{2});
}

TEST_CASE("An action plays a section, whose own actions do not run", "[session][section][actions]")
{
    Show show;
    show.open({with(song(1, 1), {PlayAction{2}}), with(divider(2), {PlayAction{6}}),
               with(picture(3), {PlayAction{6}}), picture(4), divider(5), media(6, "audio")});
    REQUIRE(show.session.select_service_item(0));
    CHECK_FALSE(show.play.idle());
    show.settle();
    CHECK(show.play.playing() == std::vector<std::int64_t>{2});
    CHECK(show.on(show.main) == 1);
    CHECK(show.on(show.lobby) == 3);
    CHECK_FALSE(show.on(show.music));

    // Asked for while it plays, it plays on from where it is.
    show.drive(8 * k_second);
    REQUIRE(show.on(show.lobby) == 4);
    REQUIRE(show.session.select_service_item(0));
    show.settle();
    CHECK(show.on(show.lobby) == 4);

    // One asked for is not started in the next service opened.
    REQUIRE(show.session.select_service_item(0));
    show.open({divider(2), picture(3)});
    show.settle();
    CHECK(show.play.playing().empty());
}

TEST_CASE("A section stops when its stack's auto-advance is set by anyone else", "[session][section]")
{
    Show show;
    show.open({divider(1), song(2, 3), song(3, 1)});
    REQUIRE(show.start(1));
    seventhslide::session::AutoAdvanceState mine{.enabled = true, .interval_ms = 3000};
    SECTION("its time")
    {
    }
    SECTION("switched off")
    {
        mine.enabled = false;
    }
    show.session.set_auto_advance(show.main, mine);
    show.settings_set(show.main);
    show.settle();
    CHECK(show.play.playing().empty());
    // What they set stands.
    CHECK(show.session.auto_advance(show.main) == mine);
    show.drive(60 * k_second);
    CHECK(show.on(show.main) == 2);
}

TEST_CASE("A divider keeps how its section plays, within its limits", "[model][section]")
{
    using seventhslide::model::section_of;
    auto row = divider(1);
    CHECK(section_of(row) == Section{});
    // The defaults are not written.
    CHECK_FALSE(row.data.contains("advance_ms"));
    CHECK_FALSE(row.data.contains("loop"));
    CHECK_FALSE(row.data.contains("play_next"));
    seventhslide::model::set_section(row.data, {.advance_ms = 1, .loop = true, .play_next = true});
    CHECK(section_of(row) == Section{.advance_ms = seventhslide::model::k_section_advance_min_ms,
                                     .loop = true, .play_next = true});
    row.data["advance_ms"] = 99999999;
    CHECK(section_of(row).advance_ms == seventhslide::model::k_section_advance_max_ms);
    // Only a divider keeps one.
    auto other = song(2, 1);
    other.data["loop"] = true;
    CHECK(section_of(other) == Section{});
}

TEST_CASE("A section stops when the operator puts something else on its stack", "[session][section]")
{
    Show show;
    show.open({divider(1), song(2, 3), song(3, 1), divider(4), song(5, 1)});
    REQUIRE(show.start(1));
    show.drive(5 * k_second);

    SECTION("another row")
    {
        REQUIRE(show.session.select_service_item(4));
    }
    SECTION("a clear")
    {
        REQUIRE(show.session.clear_stack(show.main));
    }
    show.settle();
    CHECK(show.play.playing().empty());
    // What is put there is not paced by the section.
    CHECK_FALSE(show.advancing(show.main));
    show.drive(60 * k_second);
    CHECK(show.on(show.main) != 3);
}

TEST_CASE("A section stops when an edit takes its item out of it", "[session][section]")
{
    Show show;
    const auto rows = std::vector{divider(1), song(2, 3), song(3, 1), divider(4), song(5, 1)};
    show.open(rows);
    REQUIRE(show.start(1));
    // An edit elsewhere leaves it playing.
    show.session.replace_service_items({rows[0], rows[1], rows[2], rows[3]});
    show.settle();
    REQUIRE(show.play.playing() == std::vector<std::int64_t>{1});

    SECTION("its item taken out")
    {
        show.session.replace_service_items({rows[0], rows[2], rows[3], rows[4]});
    }
    SECTION("its divider taken out")
    {
        show.session.replace_service_items({rows[1], rows[2], rows[3], rows[4]});
    }
    SECTION("its item moved to another section")
    {
        show.session.replace_service_items({rows[0], rows[2], rows[3], rows[1], rows[4]});
    }
    show.settle();
    CHECK(show.play.playing().empty());
    CHECK_FALSE(show.advancing(show.main));
}

TEST_CASE("Sections play side by side, and stop on their own", "[session][section]")
{
    Show show;
    show.open({divider(1, {.loop = true}), picture(2), picture(3), divider(4), song(5, 3), song(6, 1)});
    REQUIRE(show.start(1));
    REQUIRE(show.start(4));
    CHECK(show.play.playing() == std::vector<std::int64_t>{1, 4});
    show.drive(8 * k_second);
    CHECK(show.on(show.lobby) == 3);
    CHECK(show.line(show.main) == 1);

    show.play.stop(1);
    CHECK(show.play.playing() == std::vector<std::int64_t>{4});
    CHECK_FALSE(show.advancing(show.lobby));
    CHECK(show.advancing(show.main));
    show.drive(24 * k_second);
    CHECK(show.on(show.lobby) == 3);
    CHECK(show.on(show.main) == 6);
}

TEST_CASE("A section played on a stack another plays on takes it over", "[session][section]")
{
    Show show;
    show.open({divider(1), song(2, 3), divider(3), song(4, 3)});
    REQUIRE(show.start(1));
    REQUIRE(show.start(3));
    show.settle();
    CHECK(show.play.playing() == std::vector<std::int64_t>{3});
    // The stack goes on for the section that holds it.
    CHECK(show.advancing(show.main));
    show.drive(8 * k_second);
    CHECK(show.on(show.main) == 4);
    CHECK(show.line(show.main) == 1);
}

TEST_CASE("A section played again starts from its first item", "[session][section]")
{
    Show show;
    show.open({divider(1), picture(2), picture(3)});
    REQUIRE(show.start(1));
    show.drive(8 * k_second);
    CHECK(show.on(show.lobby) == 3);
    REQUIRE(show.start(1));
    CHECK(show.on(show.lobby) == 2);
    CHECK(show.play.playing() == std::vector<std::int64_t>{1});
}

TEST_CASE("A section with nothing to play does not start", "[session][section]")
{
    Show show;
    show.open({divider(1), divider(2), song(3, 1)});
    CHECK_FALSE(show.start(1));
    CHECK_FALSE(show.start(3));   // not a divider
    CHECK_FALSE(show.start(99));  // not in the service
    CHECK(show.play.playing().empty());
    CHECK(show.on(show.main) == std::nullopt);
}

TEST_CASE("A section plays live past a stack's Preview", "[session][section][preview]")
{
    Show show;
    show.session.set_preview_stacks({show.main});
    REQUIRE(show.session.preview_stack_ids().contains(show.main));
    show.open({divider(1), song(2, 1), song(3, 1)});
    REQUIRE(show.start(1));
    CHECK(show.on(show.main) == 2);
    show.drive(8 * k_second);
    CHECK(show.on(show.main) == 3);
    CHECK(show.session.runtime({show.main, StackSide::Preview})->service_item_id() == std::nullopt);
}

namespace {

using seventhslide::model::MessageAction;

/// Not run by an item.
Action header_only(Action action)
{
    action.header_only = true;
    return action;
}

/// The message row ``row`` sends as it goes live, or its header is used: the
/// section's that ran, when the item has no message of its own.
std::string says(Show& show, int row)
{
    show.session.set_message({});
    if (!show.session.start_section(row)) {
        REQUIRE(show.session.select_service_item(row));
    }
    return show.session.message();
}

} // namespace

TEST_CASE("A section's header leaves what is live, and runs its actions", "[session][section][actions]")
{
    using seventhslide::model::DisplayAction;
    Show show;
    show.open({song(1, 1),
               with(divider(2), {PlayAction{4}, ClearAction{show.lobby},
                                 DisplayAction{.what = seventhslide::model::Display::Freeze,
                                               .of = DisplayAction::Of::Stack, .id = show.main}}),
               song(3, 1),
               media(4, "audio"), divider(5), picture(6)});
    REQUIRE(show.session.select_service_item(5));
    REQUIRE(show.session.select_service_item(0));
    const auto focused = show.session.focused_stack_id();
    // Neither sent as an item nor, with no actions, used does it do anything.
    CHECK_FALSE(show.session.select_service_item(1));
    CHECK_FALSE(show.session.send_service_item_to(1, show.lobby));
    CHECK_FALSE(show.session.start_section(4));
    CHECK_FALSE(show.session.start_section(0));
    CHECK_FALSE(show.session.start_section(6));
    CHECK(show.on(show.lobby) == 6);
    CHECK(show.on(show.music) == std::nullopt);

    CHECK(show.session.start_section(1));
    CHECK(show.on(show.main) == 1);
    CHECK(show.session.stack_is_frozen(show.main));
    CHECK(show.on(show.lobby) == std::nullopt);
    CHECK(show.on(show.music) == 4);
    CHECK(show.session.focused_stack_id() == focused);
    CHECK(show.session.service_item_index() == 0);
}

TEST_CASE("An item starts its section when the last one was of another", "[session][section][actions]")
{
    Show show;
    show.open({song(1, 1), with(divider(2), {MessageAction{"A"}}), song(3, 1), song(4, 1), media(5, "audio"),
               media(6, "audio"), with(divider(7), {MessageAction{"B"}}), song(8, 1), song(9, 1)});
    const auto none = std::string();

    SECTION("once, however many of its items play")
    {
        CHECK(says(show, 0) == none);
        CHECK(says(show, 2) == "A");
        CHECK(says(show, 3) == none);
        CHECK(says(show, 2) == none);
        CHECK(says(show, 4) == none);
        CHECK(says(show, 7) == "B");
        CHECK(says(show, 8) == none);
    }
    SECTION("again after another section, or the rows above the first")
    {
        CHECK(says(show, 2) == "A");
        CHECK(says(show, 7) == "B");
        CHECK(says(show, 2) == "A");
        CHECK(says(show, 0) == none);
        CHECK(says(show, 3) == "A");
    }
    SECTION("not when its header, just used, started it")
    {
        CHECK(says(show, 2) == "A");
        CHECK(says(show, 6) == "B");
        CHECK(says(show, 7) == none);
        // Used again, the header runs them again.
        CHECK(says(show, 6) == "B");
        CHECK(says(show, 3) == "A");
        CHECK(says(show, 7) == "B");
    }
    SECTION("not when its music has played on through the other")
    {
        CHECK(says(show, 4) == "A");
        CHECK(says(show, 7) == "B");
        CHECK(says(show, 5) == none);
        CHECK(says(show, 8) == none);
        // Its music still there, its song starts it.
        CHECK(says(show, 2) == "A");
        CHECK(says(show, 8) == "B");
        // A track after a clear is not music that plays on.
        REQUIRE(show.session.clear_stack(show.music));
        CHECK(says(show, 5) == "A");
    }
    SECTION("not after a clear or something from the library")
    {
        CHECK(says(show, 2) == "A");
        REQUIRE(show.session.clear_stack(show.main));
        CHECK(says(show, 3) == none);
        (void)show.session.play_song({.title = "Other", .lyrics = "One"}, show.main);
        CHECK(says(show, 2) == none);
        CHECK(says(show, 7) == "B");
        REQUIRE(show.session.clear_stack(show.main));
        CHECK(says(show, 2) == "A");
    }
    SECTION("in a service opened again")
    {
        CHECK(says(show, 2) == "A");
        const auto rows = show.session.service_items();
        show.open(rows);
        CHECK(says(show, 2) == "A");
    }
    SECTION("as the rows then are")
    {
        CHECK(says(show, 2) == "A");
        auto rows = show.session.service_items();
        // The second song is now the other section's.
        std::rotate(rows.begin() + 3, rows.begin() + 4, rows.begin() + 7);
        show.session.replace_service_items(rows);
        CHECK(says(show, 6) == "B");
        std::erase_if(rows, [](const auto& row) { return row.item_id == 7; });
        show.session.replace_service_items(rows);
        CHECK(says(show, 5) == "A");
    }
    SECTION("not when it is sent off its plan, or an action plays it")
    {
        REQUIRE(show.session.send_service_item_to(2, show.lobby));
        CHECK(show.session.message().empty());
        auto rows = show.session.service_items();
        rows[7] = with(song(8, 1), {PlayAction{5}});
        show.session.replace_service_items(rows);
        CHECK(says(show, 7) == "B");
        CHECK(show.on(show.music) == 5);
        CHECK(says(show, 2) == "A");
    }
}

TEST_CASE("Actions for the header alone do not run as an item starts the section", "[session][section][actions]")
{
    Show show;
    show.open({with(divider(1), {header_only(MessageAction{"Header"}), PlayAction{4}}), song(2, 1), divider(3),
               media(4, "audio")});
    CHECK(says(show, 1).empty());
    CHECK(show.on(show.music) == 4);
    CHECK(says(show, 0) == "Header");
    // Played as a whole, a section runs them all, just used or not.
    show.session.set_message({});
    REQUIRE(show.start(1));
    CHECK(show.session.message() == "Header");
    // Its item played by hand is of a section that has started.
    CHECK(says(show, 1).empty());
}

TEST_CASE("A section started by an item runs its actions before the item's", "[session][section][actions]")
{
    using seventhslide::model::Display;
    using seventhslide::model::DisplayAction;
    using Of = DisplayAction::Of;
    Show show;
    show.open({picture(1), with(divider(2), {MessageAction{"Section"}, ClearAction{show.main}, PlayAction{5},
                                             DisplayAction{.what = Display::Freeze, .of = Of::Stack, .id = show.lobby}}),
               with(song(3, 1), {MessageAction{"Item"}}), divider(4), song(5, 1)});
    REQUIRE(show.session.select_service_item(0));
    CHECK(says(show, 2) == "Item");
    // What would change the stack the item takes is passed over.
    CHECK(show.on(show.main) == 3);
    CHECK(show.session.stack_is_frozen(show.lobby));
    // From the header they all run.
    CHECK(says(show, 1) == "Section");
    CHECK(show.on(show.main) == 5);
}

TEST_CASE("A cued item starts its section as it is taken", "[session][section][actions][preview]")
{
    Show show;
    show.open({with(divider(1), {MessageAction{"A"}}), song(2, 1), media(3, "audio"), media(4, "audio"),
               with(divider(5), {MessageAction{"B"}}), song(6, 1)});
    show.session.set_preview_stacks({show.main, show.music});
    const auto taken = [&show](const std::string& stack) {
        show.session.set_message({});
        REQUIRE(show.session.transition(stack));
        return show.session.message();
    };
    CHECK(says(show, 1).empty());
    CHECK(taken(show.main) == "A");
    CHECK(says(show, 5).empty());
    CHECK(taken(show.main) == "B");
    // Taken back, the first starts again.
    CHECK(taken(show.main) == "A");

    // The next track of music that plays on through the other does not start it.
    CHECK(says(show, 2).empty());
    CHECK(taken(show.music).empty());
    CHECK(taken(show.main) == "B");
    CHECK(says(show, 3).empty());
    CHECK(taken(show.music).empty());

    // The header, used while its item is cued, starts it before the take.
    CHECK(says(show, 1).empty());
    CHECK(says(show, 0) == "A");
    CHECK(taken(show.main).empty());
}

TEST_CASE("A section played as a whole starts as its items would start it", "[session][section][actions]")
{
    Show show;
    show.open({with(divider(1, {.play_next = true}), {MessageAction{"A"}}), song(2, 1),
               with(divider(3), {MessageAction{"B"}, header_only(PlayAction{7})}), song(4, 1), song(5, 1),
               divider(6), media(7, "audio")});
    REQUIRE(show.start(1));
    CHECK(show.session.message() == "A");
    CHECK(says(show, 1).empty());
    REQUIRE(show.start(1));
    show.drive(show.now + 60 * k_second);
    CHECK(show.session.message() == "B");
    CHECK(show.on(show.music) == 7);
    CHECK(says(show, 1) == "A");
    REQUIRE(show.start(3));
    CHECK(says(show, 4).empty());
}

TEST_CASE("A section that goes on by itself leaves the operator in another", "[session][section][actions]")
{
    Show show;
    show.open({with(divider(1, {.play_next = true}), {MessageAction{"A"}}), picture(2), with(divider(3), {MessageAction{"B"}}),
               picture(4), with(divider(5), {MessageAction{"C"}}), song(6, 1), song(7, 1)});
    REQUIRE(show.start(1));
    CHECK(says(show, 5) == "C");
    show.drive(show.now + 60 * k_second);
    REQUIRE(show.on(show.lobby) == 4);
    CHECK(show.session.message() == "B");
    CHECK(says(show, 6).empty());
}
