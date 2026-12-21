// Per-stack auto-advance. It lives in Session, which is what lets the web remote
// both see and drive it.

#include <catch2/catch_test_macros.hpp>

#include "theme_test_helpers.hpp"

#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/session/session.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>
#include <vector>

using nlohmann::json;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::model::OutputConfig;
using seventhslide::model::ServiceItem;
using seventhslide::session::AutoAdvanceState;
using seventhslide::model::Song;
using seventhslide::session::Session;

namespace {

OutputConfig main_output()
{
    OutputConfig oc;
    oc.name = "Main";
    seventhslide::test::set_look(oc, {{"width_px", 800}, {"height_px", 600}});
    return oc;
}

ServiceItem song_item(std::int64_t id, const std::string& title)
{
    ServiceItem item;
    item.item_id = id;
    item.item_type = "song";
    item.data = json{{"title", title},
                     {"lyrics", "---[Verse:1]---\nA\n[---][---]\nB\n"},
                     {"verse_order", "v1"}};
    return item;
}

Session make_session(ApproxTextMeasurer& measurer)
{
    Session session(measurer);
    session.set_outputs({main_output()});
    return session;
}

std::string focused(const Session& session) { return session.focused_stack_id(); }

ServiceItem image_item(std::int64_t id, const std::string& filename)
{
    ServiceItem item;
    item.item_id = id;
    item.item_type = "image";
    item.data = json{{"filename", filename}};
    return item;
}

/// A session with Main, where songs go, and Lobby in front of it, where
/// images go.
struct TwoStacks {
    ApproxTextMeasurer measurer;
    Session session{measurer};
    std::string main;
    std::string lobby;

    TwoStacks()
    {
        session.set_outputs({main_output()});
        main = focused(session);
        auto stacks = session.stack_defs();
        const auto added = seventhslide::model::add_stack(stacks, "Lobby", "info");
        REQUIRE(added.ok);
        lobby = added.id;
        auto defaults = session.type_defaults();
        defaults.for_type("image") = lobby;
        session.set_stacks(stacks, defaults);
    }
};

} // namespace

TEST_CASE("AutoAdvance: an unconfigured stack reports the defaults", "[session][R2.5]")
{
    ApproxTextMeasurer measurer;
    Session session = make_session(measurer);

    const auto state = session.auto_advance("nope");
    REQUIRE_FALSE(state.enabled);
    REQUIRE(state.interval_ms == 5000);
    REQUIRE_FALSE(state.loop);
    REQUIRE(session.advancing_stack_ids().empty());
}

TEST_CASE("AutoAdvance: settings round-trip and list only while enabled", "[session][R2.5]")
{
    ApproxTextMeasurer measurer;
    Session session = make_session(measurer);
    const std::string id = focused(session);

    AutoAdvanceState state;
    state.enabled = true;
    state.interval_ms = 3000;
    state.loop = true;
    session.set_auto_advance(id, state);

    REQUIRE(session.auto_advance(id) == state);
    REQUIRE(session.advancing_stack_ids() == std::vector<std::string>{id});

    state.enabled = false;
    session.set_auto_advance(id, state);
    // Settings are remembered; only the timer stops.
    REQUIRE(session.auto_advance(id).interval_ms == 3000);
    REQUIRE(session.advancing_stack_ids().empty());
}

TEST_CASE("AutoAdvance: a disabled stack never ticks", "[session][R2.5]")
{
    ApproxTextMeasurer measurer;
    Session session = make_session(measurer);

    Song song;
    song.lyrics = "---[Verse:1]---\nA\n[---][---]\nB\n";
    song.verse_order = "v1";
    session.play_song(song);

    const auto tick = session.tick_auto_advance(focused(session));
    REQUIRE_FALSE(tick.did_advance);
    REQUIRE_FALSE(tick.exhausted);
}

TEST_CASE("AutoAdvance: steps through lines then stops at the end", "[session][R2.5]")
{
    ApproxTextMeasurer measurer;
    Session session = make_session(measurer);
    const std::string id = focused(session);

    Song song;
    song.lyrics = "---[Verse:1]---\nA\n[---][---]\nB\n[---][---]\nC\n";
    song.verse_order = "v1";
    session.play_song(song);
    const int total = session.focused_stack().program.player().total_lines();
    REQUIRE(total >= 3);

    AutoAdvanceState state;
    state.enabled = true;
    session.set_auto_advance(id, state);

    int advanced = 0;
    for (int i = 0; i < total + 4; ++i) {
        const auto tick = session.tick_auto_advance(id);
        if (tick.did_advance) {
            ++advanced;
        }
        if (tick.exhausted) {
            break;
        }
    }
    REQUIRE(advanced > 0);
    // Running out switches the stack off rather than spinning forever.
    REQUIRE(session.advancing_stack_ids().empty());
    REQUIRE_FALSE(session.auto_advance(id).enabled);
}

TEST_CASE("AutoAdvance: loop rewinds within the item instead of stopping", "[session][R2.5]")
{
    ApproxTextMeasurer measurer;
    Session session = make_session(measurer);
    const std::string id = focused(session);

    Song song;
    song.lyrics = "---[Verse:1]---\nA\n[---][---]\nB\n";
    song.verse_order = "v1";
    session.play_song(song);

    AutoAdvanceState state;
    state.enabled = true;
    state.loop = true;
    session.set_auto_advance(id, state);

    bool wrapped = false;
    for (int i = 0; i < 12; ++i) {
        const auto tick = session.tick_auto_advance(id);
        REQUIRE_FALSE(tick.exhausted);
        if (session.focused_stack().program.player().line_cursor() == 0 && i > 0) {
            wrapped = true;
        }
    }
    REQUIRE(wrapped);
    // A looping stack stays armed.
    REQUIRE(session.advancing_stack_ids() == std::vector<std::string>{id});
}

TEST_CASE("AutoAdvance: a stack's auto-advance stays on its item in a service", "[session][R2.5]")
{
    ApproxTextMeasurer measurer;
    Session session = make_session(measurer);
    const std::string id = focused(session);
    session.open_service(1, {}, {song_item(10, "First"), song_item(11, "Second")});
    REQUIRE(session.select_service_item(0));

    AutoAdvanceState state;
    state.enabled = true;
    session.set_auto_advance(id, state);
    bool exhausted = false;
    for (int i = 0; i < 24 && !exhausted; ++i) {
        exhausted = session.tick_auto_advance(id).exhausted;
    }
    // Going on to the next row is a section's to do, not the stack's.
    REQUIRE(exhausted);
    CHECK(session.service_item_index() == 0);
    CHECK_FALSE(session.auto_advance(id).enabled);
}

TEST_CASE("AutoAdvance: pruning forgets stacks that no longer exist", "[session][R2.5]")
{
    ApproxTextMeasurer measurer;
    Session session = make_session(measurer);
    const std::string id = focused(session);

    AutoAdvanceState state;
    state.enabled = true;
    session.set_auto_advance(id, state);
    session.set_auto_advance("ghost", state);
    REQUIRE(session.advancing_stack_ids().size() == 2);

    REQUIRE(session.prune_auto_advance());
    const auto ids = session.advancing_stack_ids();
    REQUIRE(ids.size() == 1);
    REQUIRE(ids[0] == id);
    // Idempotent: a second prune finds nothing left to drop.
    REQUIRE_FALSE(session.prune_auto_advance());
}

TEST_CASE("A slide's time counts from the end of its transition", "[session][auto-advance][transition]")
{
    ApproxTextMeasurer measurer;
    Session session(measurer);
    auto oc = main_output();
    seventhslide::test::set_look(
        oc, {{"transitions",
              seventhslide::test::every_transition(
                  {seventhslide::model::TransitionType::Fade, 800})}});
    session.set_outputs({oc});
    Song song;
    song.title = "Steady";
    song.lyrics = "---[Verse:1]---\nA\n[---][---]\nB\n";
    song.verse_order = "v1";
    session.play_song(song);
    const auto stack = session.focused_stack_id();
    CHECK(session.transition_ms_on(stack) == 800);

    // A theme that cuts: nothing to wait for.
    seventhslide::test::set_look(oc, {{"transitions", seventhslide::test::every_transition({})}});
    session.set_outputs({oc});
    session.play_song(song);
    CHECK(session.transition_ms_on(stack) == 0);
    CHECK(session.transition_ms_on("no-such-stack") == 0);
}

TEST_CASE("A stack's row follows its item through edits, and goes with what it showed",
          "[session][service]")
{
    TwoStacks t;
    auto& session = t.session;
    const auto first = song_item(10, "First");
    const auto one = image_item(11, "one.jpg");
    const auto second = song_item(12, "Second");
    session.open_service(1, {}, {first, one, second});
    REQUIRE(session.select_service_item(2));
    REQUIRE(session.select_service_item(1, false));
    CHECK(session.service_item_index() == 1);

    // Reordered, each row is found where its item now stands.
    session.replace_service_items({second, first, one});
    CHECK(session.service_item_index_on(t.main) == 0);
    CHECK(session.service_item_index_on(t.lobby) == 2);
    CHECK(session.service_item_index() == 2);

    // An item taken out takes its stack's row with it.
    session.replace_service_items({second, first});
    CHECK(session.service_item_index_on(t.lobby) == -1);
    CHECK(session.service_item_index() == -1);
    CHECK(session.service_item_index_on(t.main) == 0);

    // Library content in its place, or a clear, leaves a stack none.
    Song song;
    song.title = "From the library";
    song.lyrics = "---[Verse:1]---\nA\n";
    song.verse_order = "v1";
    session.play_song(song, t.main);
    CHECK(session.service_item_index_on(t.main) == -1);
    REQUIRE(session.select_service_item(1));
    CHECK(session.service_item_index_on(t.main) == 1);
    REQUIRE(session.clear_stack(t.main));
    CHECK(session.service_item_index_on(t.main) == -1);
    CHECK(session.service_item_index() == -1);

    // A stack removed takes its row with it.
    session.replace_service_items({second, first, one});
    REQUIRE(session.select_service_item(2));
    CHECK(session.service_item_index_on(t.lobby) == 2);
    auto stacks = session.stack_defs();
    std::erase_if(stacks, [&](const auto& def) { return def.id == t.lobby; });
    auto defaults = session.type_defaults();
    defaults.for_type("image") = t.main;
    session.set_stacks(stacks, defaults);
    CHECK(session.service_item_index_on(t.lobby) == -1);
    CHECK(session.service_item_index() == -1);
}
