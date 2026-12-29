// A rundown item's actions that turn a stack or a type of content on or off on
// an output, as the app does them: before the item goes live, and for good.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "counting_player.hpp"
#include "facade_all.hpp"
#include "facade_helpers.hpp"
#include "mixer_test_helpers.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/session/session.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QString>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace audio = seventhslide::audio;
namespace model = seventhslide::model;
using model::OutputAction;
using model::OutputWork;
using seventhslide::scene::SceneMode;

namespace {

using Ids = std::vector<std::string>;

/// Outputs Main and Stage, stacks "main" and Lobby, and a service: a section
/// (row 0) with one song (1), then a song on Lobby (2).
struct Show : seventhslide::test::InOwnFolder<seventhslide::test::DiskFacade> {
    seventhslide::app::ShowConsole& show = library_show();
    seventhslide::session::Session& session = show.session();
    std::string lobby = seventhslide::test::new_stack(*this, "Lobby").toStdString();
    std::string main;
    std::string stage;

    Show()
    {
        add_output("Stage");
        main = session.outputs().at(0).id;
        stage = session.outputs().at(1).id;
        REQUIRE(library()->createService(QStringLiteral("Sunday")) > 0);
        auto& rundown = *show.rundown();
        REQUIRE(rundown.addDivider(QStringLiteral("Worship")));
        for (const char* title : {"First", "Second"}) {
            const auto song = static_cast<qint64>(seventhslide::test::insert_song(*this, title, "v1\nLine"));
            REQUIRE(rundown.addPayload({{QStringLiteral("kind"), QStringLiteral("songs")},
                                        {QStringLiteral("songIds"), QVariantList{song}}},
                                       -1));
        }
        REQUIRE(rundown.setItemsStack({id(1)}, QStringLiteral("main")).isEmpty());
        REQUIRE(rundown.setItemsStack({id(2)}, QString::fromStdString(lobby)).isEmpty());
    }

    void add_output(const char* name)
    {
        const auto made = show.outputSettings()->createOutput(QString::fromUtf8(name));
        REQUIRE(made.value(QStringLiteral("error")).toString().isEmpty());
    }
    [[nodiscard]] qint64 id(std::size_t row) const { return *session.service_items().at(row).item_id; }
    void give(std::size_t row, const std::vector<model::Action>& actions)
    {
        REQUIRE(show.rundown()->set_item_actions(id(row), actions).isEmpty());
    }
    [[nodiscard]] const Ids& off(const std::string& output)
    {
        return model::find_output_by_id(session.outputs(), output)->disabled_stack_ids;
    }
    /// Rows of ``outputs`` written since the last call.
    [[nodiscard]] int written()
    {
        auto& db = *open_library().database();
        db.exec("CREATE TEMP TABLE IF NOT EXISTS writes(n)");
        db.exec("CREATE TEMP TRIGGER IF NOT EXISTS count_writes AFTER INSERT ON outputs "
                "BEGIN INSERT INTO writes VALUES (1); END");
        const int n = db.query_int("SELECT count(*) FROM writes");
        db.exec("DELETE FROM writes");
        return n;
    }
};

/// ``stack``'s own picture in ``frame``; an empty one when it is not in it.
seventhslide::scene::SceneFrame layer_of(const seventhslide::scene::SceneFrame& frame, const std::string& stack)
{
    for (const auto& below : frame.stacked_below) {
        if (below->stack_id == stack) {
            return *below;
        }
    }
    auto top = frame.stack_id == stack ? frame : seventhslide::scene::SceneFrame{};
    top.stacked_below = {};
    return top;
}

}  // namespace

TEST_CASE("An item's output actions are kept in the outputs' settings, saved once and only when they change something",
          "[app][actions][outputs]")
{
    Show t;
    const auto outputs = static_cast<int>(t.session.outputs().size());
    // The section's go first, so the item's win.
    t.give(0, {OutputAction{OutputWork::HideStack, t.lobby, t.main},
               OutputAction{OutputWork::HideStack, "main", t.stage}});
    t.give(1, {OutputAction{OutputWork::ShowStack, t.lobby, t.main},
               OutputAction{OutputWork::HideStack, t.lobby, t.stage},
               OutputAction{OutputWork::HideContent, "video", t.stage}});
    REQUIRE(t.written() == 0);
    REQUIRE(t.show.live()->selectServiceItem(1));
    CHECK(t.off(t.main).empty());
    auto off = t.off(t.stage);
    std::ranges::sort(off);
    auto both = Ids{"main", t.lobby};
    std::ranges::sort(both);
    CHECK(off == both);
    CHECK(t.session.outputs().at(1).disabled_content_types == Ids{"video"});
    CHECK(t.written() == outputs);
    const auto stored = t.open_library().config()->load_outputs();
    CHECK(stored.at(1).to_persist_dict() == t.session.outputs().at(1).to_persist_dict());

    REQUIRE(t.show.live()->selectServiceItem(2));
    REQUIRE(t.show.live()->selectServiceItem(1));
    CHECK(t.written() == 0);

    // Back on, as by hand.
    t.give(2, {OutputAction{OutputWork::ShowStack, "main", t.stage},
               OutputAction{OutputWork::ShowContent, "video", t.stage}});
    REQUIRE(t.show.live()->selectServiceItem(2));
    CHECK(t.off(t.stage) == Ids{t.lobby});
    CHECK(t.session.outputs().at(1).disabled_content_types.empty());
    CHECK(t.written() == outputs);
}

TEST_CASE("An item's output action shows on its output alone, another output off or not", "[app][actions][outputs]")
{
    Show t;
    t.add_output("Foyer");
    const bool foyer_off = GENERATE(false, true);
    if (foyer_off) {
        REQUIRE(t.session.set_output_on(t.session.outputs().at(2).id, false));
    }
    t.give(1, {OutputAction{OutputWork::HideStack, "main", t.stage}});
    REQUIRE(t.show.live()->selectServiceItem(1));
    const auto frames = t.session.scene_frames();
    REQUIRE(frames.size() == (foyer_off ? 2 : 3));
    CHECK(frames[0].mode == SceneMode::Song);
    CHECK(frames[1].mode == SceneMode::Empty);
}

TEST_CASE("A section's header turns a stack off on an output, and its picture goes at once",
          "[app][actions][outputs]")
{
    Show t;
    seventhslide::render::OutputWindowHost host;
    t.set_output_host(&host);
    auto* stage = host.hold_presenter(QString::fromStdString(t.stage));
    model::Action hide = OutputAction{OutputWork::HideStack, "main", t.stage};
    hide.header_only = true;
    t.give(0, {hide});
    REQUIRE(t.show.live()->selectServiceItem(2));
    REQUIRE(t.show.live()->selectServiceItem(1));
    const auto shows = [&](const std::string& stack) {
        QCoreApplication::processEvents();  // the present queued
        return layer_of(*stage->current_frame(), stack).stack_id == stack;
    };
    REQUIRE(shows("main"));
    REQUIRE(t.show.live()->selectServiceItem(0));
    CHECK_FALSE(shows("main"));
    CHECK(shows(t.lobby));
    t.set_output_host(nullptr);
}

TEST_CASE("An item's output actions leave what is live on other stacks, and its own way in, as they were",
          "[app][actions][outputs]")
{
    Show t;
    const model::Transition push{.type = model::TransitionType::Push, .duration_ms = 1234};
    const auto way_in = [&](const std::string& stack) { return t.session.transition(stack, push); };
    t.give(1, {OutputAction{OutputWork::HideStack, t.lobby, t.stage}});
    t.session.set_preview_stacks({"main", t.lobby});
    REQUIRE(t.show.live()->selectServiceItem(2));
    REQUIRE(way_in(t.lobby));
    REQUIRE(t.session.outputs().at(1).disabled_stack_ids.empty());
    const auto before = *t.session.scene_frame(t.main);
    REQUIRE(before.stack_id == t.lobby);
    REQUIRE(before.content_transition == push);

    // Cued, it changes nothing.
    REQUIRE(t.show.live()->selectServiceItem(1));
    CHECK(t.off(t.stage).empty());
    REQUIRE(way_in("main"));
    CHECK(t.off(t.stage) == Ids{t.lobby});
    const auto after = *t.session.scene_frame(t.main);
    CHECK(layer_of(after, t.lobby) == before);
    CHECK(layer_of(after, "main").content_transition == push);
}

TEST_CASE("A stack an item turns on for an output is heard there from the moment the item plays it",
          "[app][audio][actions][outputs]")
{
    struct Sink final : audio::OutputAudioSink {
        void push(const float* frames, std::size_t count) override
        {
            heard = heard || std::any_of(frames, frames + count * audio::k_channels, [](float v) { return v != 0.0f; });
        }
        std::atomic<bool> heard{false};
    } sink;
    seventhslide::test::TestSource tone(0.5f, 0.5f);
    Show t;
    auto& mixer = t.show.mixer()->mixer();
    t.give(1, {OutputAction{OutputWork::HideStack, t.lobby, t.stage}});
    REQUIRE(t.show.live()->selectServiceItem(1));
    REQUIRE(t.off(t.stage) == Ids{t.lobby});
    const bool turns_on = GENERATE(true, false);
    std::vector<model::Action> actions{model::MediaAction{model::MediaWork::Play, t.lobby}};
    if (turns_on) {
        actions.emplace_back(OutputAction{OutputWork::ShowStack, t.lobby, t.stage});
    }
    t.give(1, actions);

    // The session's alone from here: the app's own players are not in it.
    seventhslide::test::CountingPlayer player;
    t.session.set_players([&player](auto, auto, auto) { return &player; });
    t.session.play_media({.kind = model::ContentKind::Audio, .data = {{"filename", "bed.wav"}}}, t.lobby);
    t.session.attach_players();
    REQUIRE(player.load("bed.wav", false));
    mixer.add_source(t.lobby, &tone);
    mixer.add_sink(t.stage, &sink);
    (void)seventhslide::test::mix_block(mixer);
    sink.heard = false;
    (void)seventhslide::test::mix_block(mixer);
    REQUIRE_FALSE(sink.heard);

    std::vector<bool> heard;
    player.on_play = [&] {
        (void)seventhslide::test::mix_block(mixer);
        heard.push_back(sink.heard);
    };
    REQUIRE(t.session.select_service_item(1));
    REQUIRE_FALSE(heard.empty());
    CHECK(heard.front() == turns_on);
    mixer.remove_sink(&sink);
    mixer.remove_source(&tone);
    t.session.set_players({});
}

TEST_CASE("Output actions that cannot be saved change nothing, say why, and stop nothing", "[app][actions][outputs]")
{
    Show t;
    const QSignalSpy errors(&t.show, &seventhslide::app::ShowConsole::errorOccurred);
    t.give(1, {OutputAction{OutputWork::HideStack, "main", t.stage},
               OutputAction{OutputWork::HideStack, t.lobby, t.stage},
               model::MixerAction{model::MixerAction::Work::Mute, model::MixerAction::Of::Stack, "main"},
               model::MessageAction{"Please stand"}});
    const bool full = GENERATE(true, false);
    if (full) {
        t.open_library().database()->exec("CREATE TEMP TRIGGER refuse BEFORE INSERT ON outputs "
                                          "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    }
    REQUIRE(t.show.live()->selectServiceItem(1));
    CHECK(errors.size() == (full ? 1 : 0));
    CHECK(t.off(t.stage).size() == (full ? 0U : 2U));
    CHECK(t.open_library().config()->load_outputs().at(1).disabled_stack_ids == t.off(t.stage));
    CHECK(t.show.mixer()->mixer().strip(audio::StripKind::Stack, "main").muted);
    CHECK(t.session.message() == "Please stand");
    CHECK(t.session.find_stack("main")->program.service_item_id() == t.id(1));
}

TEST_CASE("An item goes live soon while another connection is writing, its output action refused",
          "[app][actions][outputs]")
{
    Show t;
    const QSignalSpy errors(&t.show, &seventhslide::app::ShowConsole::errorOccurred);
    t.give(1, {OutputAction{OutputWork::HideStack, "main", t.stage}, model::MessageAction{"Please stand"}});
    auto& db = *t.open_library().database();
    auto sync = seventhslide::db::Database::open_file(db.path());
    sync.exec("BEGIN IMMEDIATE");
    QElapsedTimer clock;
    clock.start();
    REQUIRE(t.show.live()->selectServiceItem(1));
    CHECK(clock.elapsed() < seventhslide::db::k_busy_timeout_ms / 2);
    CHECK(t.session.find_stack("main")->program.service_item_id() == t.id(1));
    CHECK(t.session.message() == "Please stand");
    CHECK(errors.size() == 1);
    CHECK(t.off(t.stage).empty());
    // A save by hand waits as long as it did.
    CHECK(db.query_int("PRAGMA busy_timeout") == seventhslide::db::k_busy_timeout_ms);

    sync.exec("ROLLBACK");
    REQUIRE(t.show.live()->selectServiceItem(2));
    REQUIRE(t.show.live()->selectServiceItem(1));
    CHECK(t.off(t.stage) == Ids{"main"});
    CHECK(errors.size() == 1);
}
