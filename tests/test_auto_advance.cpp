// What Session keeps for each stack: its auto-advance and the row it shows.

#include <catch2/catch_test_macros.hpp>

#include "session_stacks.hpp"
#include "theme_test_helpers.hpp"

#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/session/session.hpp>

#include <nlohmann/json.hpp>

#include <string>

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
    return {.item_id = id, .item_type = "song",
            .data = json{{"title", title},
                         {"lyrics", "---[Verse:1]---\nA\n[---][---]\nB\n"},
                         {"verse_order", "v1"}}};
}

ServiceItem image_item(std::int64_t id, const std::string& filename)
{
    return {.item_id = id, .item_type = "image", .data = json{{"filename", filename}}};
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
        main = session.focused_stack_id();
        lobby = seventhslide::test::add_stack(session, "Lobby", "info", {"image"});
    }
};

} // namespace

TEST_CASE("AutoAdvance: pruning forgets stacks that no longer exist", "[session][auto-advance]")
{
    TwoStacks t;
    auto& session = t.session;
    const AutoAdvanceState state{.enabled = true};
    session.set_auto_advance(t.main, state);
    session.set_auto_advance("ghost", state);
    REQUIRE(session.advancing_stack_ids().size() == 2);

    REQUIRE(session.prune_auto_advance());
    const auto ids = session.advancing_stack_ids();
    REQUIRE(ids.size() == 1);
    REQUIRE(ids[0] == t.main);
    // Idempotent: a second prune finds nothing left to drop.
    REQUIRE_FALSE(session.prune_auto_advance());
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
    // Brought back, it is no stack's row.
    session.replace_service_items({second, first, one});
    CHECK(session.service_item_index_on(t.lobby) == -1);

    // Library content in its place, or a clear, leaves a stack none.
    const Song song{.title = "From the library", .lyrics = "---[Verse:1]---\nA\n",
                    .verse_order = "v1"};
    session.play_song(song, t.main);
    CHECK(session.service_item_index_on(t.main) == -1);
    REQUIRE(session.select_service_item(1));
    CHECK(session.service_item_index_on(t.main) == 1);
    REQUIRE(session.clear_stack(t.main));
    CHECK(session.service_item_index_on(t.main) == -1);
    CHECK(session.service_item_index() == -1);

    // A stack removed takes its row with it.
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
