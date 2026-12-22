// A stack's Preview through the facade: what the Controller's wells read, the
// take and Clear (StackController), this computer's Fade length, the
// cued service row, and a send straight past the Preview.

#include "rundown_adds.hpp"
#include "session_facade_fixture.hpp"

#include <seventhslide/library/machine_store.hpp>

#include <QSignalSpy>

#include <algorithm>
#include <string>
#include <vector>

using namespace seventhslide::test::rundown_adds;

using namespace seventhslide::test::facade;
using seventhslide::app::ServiceItemModel;
using seventhslide::app::StackController;
using seventhslide::session::Land;

namespace {

/// The stack's entry in ``stacks.occupied``; empty while nothing is live or
/// cued on it.
[[nodiscard]] QVariantMap entry_of(SessionFacade& facade, const QString& id)
{
    for (const auto& row : facade.library_show().stacks()->occupiedStacks()) {
        if (row.toMap().value(QStringLiteral("id")).toString() == id) {
            return row.toMap();
        }
    }
    return {};
}

[[nodiscard]] QString main_id(SessionFacade& facade)
{
    return facade.library_show().stacks()->stacks().front().toMap().value(QStringLiteral("id")).toString();
}

}  // namespace

TEST_CASE("The Controller cues on a stack with Preview on and takes it live",
          "[app][preview]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto* stacks = facade.library_show().stacks();
    const auto main = main_id(facade);
    REQUIRE(stacks->setStackPreview(main, true).isEmpty());
    QSignalSpy live(stacks, &StackController::liveChanged);

    // Cued: the Preview's side has it, the Program's not; the stack is listed
    // as cued, and one stack is no reason for tabs.
    facade.library_show().live()->play_song(demo_song());
    CHECK(facade.library_show().preview()->preview());
    CHECK(facade.library_show().preview()->occupied());
    CHECK(facade.library_show().preview()->totalLines() > 0);
    CHECK_FALSE(facade.library_show().program()->occupied());
    auto entry = entry_of(facade, main);
    CHECK(entry.value(QStringLiteral("cued")).toBool());
    CHECK_FALSE(entry.value(QStringLiteral("live")).toBool());
    CHECK(entry.value(QStringLiteral("preview")).toBool());
    CHECK_FALSE(stacks->showStackTabs());

    // Taken by the theme's transition.
    REQUIRE(stacks->transition(main).isEmpty());
    CHECK(live.count() == 1);
    CHECK(facade.library_show().program()->occupied());
    CHECK_FALSE(facade.library_show().preview()->occupied());
    entry = entry_of(facade, main);
    CHECK(entry.value(QStringLiteral("live")).toBool());
    CHECK_FALSE(entry.value(QStringLiteral("cued")).toBool());
    // Nothing cued now: the take sends what is live back to the Preview.
    REQUIRE(stacks->transition(main).isEmpty());
    CHECK(live.count() == 2);
    CHECK_FALSE(facade.library_show().program()->occupied());
    CHECK(facade.library_show().preview()->occupied());
    entry = entry_of(facade, main);
    CHECK(entry.value(QStringLiteral("cued")).toBool());
    CHECK_FALSE(entry.value(QStringLiteral("live")).toBool());
    // And on again.
    REQUIRE(stacks->transition(main).isEmpty());
    CHECK(live.count() == 3);
    CHECK(facade.library_show().program()->occupied());
    CHECK_FALSE(facade.library_show().preview()->occupied());

    // Neither side holds anything: refused, and nothing moves.
    REQUIRE(stacks->clearStack(main).isEmpty());
    const int cleared = live.count();
    CHECK_FALSE(stacks->transition(main).isEmpty());
    CHECK(live.count() == cleared);

    // Taken by one of its own.
    facade.library_show().live()->play_song(demo_song());
    REQUIRE(stacks->transitionWith(main, QStringLiteral("fade_through_black"), 1234,
                                   QStringLiteral("right"))
                .isEmpty());
    CHECK(facade.library_show().session().transition_ms_on(main.toStdString()) == 1234);
    // Its easing as named; a name the model does not know is refused, not
    // taken as a cut.
    facade.library_show().live()->play_song(demo_song());
    REQUIRE(stacks->transitionWith(main, QStringLiteral("fade"), 400, QString(),
                                   QStringLiteral("linear"))
                .isEmpty());
    CHECK(facade.library_show().session().scene_frames().front().content_transition.easing
          == seventhslide::model::TransitionEasing::Linear);
    facade.library_show().live()->play_song(demo_song());
    CHECK_FALSE(stacks->transitionWith(main, QStringLiteral("swirl"), 400, QString()).isEmpty());
    CHECK_FALSE(stacks->transitionWith(main, QStringLiteral("push"), 400, QStringLiteral("inward"))
                    .isEmpty());
    CHECK(facade.library_show().preview()->occupied());

    // Cleared, a Preview drops its cue and leaves what is live.
    facade.library_show().live()->play_song(demo_song());
    REQUIRE(facade.library_show().preview()->occupied());
    REQUIRE(stacks->clearPreview(main).isEmpty());
    CHECK_FALSE(facade.library_show().preview()->occupied());
    CHECK(facade.library_show().program()->occupied());

    // Straight live, past the Preview.
    facade.library_show().live()->play_song(demo_song(), Land::Live);
    CHECK_FALSE(facade.library_show().preview()->occupied());

    // A stack without a Preview has none to clear.
    REQUIRE(stacks->setStackPreview(main, false).isEmpty());
    CHECK_FALSE(stacks->clearPreview(main).isEmpty());
    CHECK_FALSE(facade.library_show().preview()->occupied());
}

TEST_CASE("The take's Fade length is this computer's, kept as it is changed",
          "[app][preview][machine]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    {
        SessionFacade facade;
        REQUIRE(facade.init_libraries(tmp.path));
        auto* stacks = facade.library_show().stacks();
        CHECK(stacks->takeFadeMs() == 500);
        QSignalSpy changed(stacks, &StackController::takeFadeMsChanged);

        REQUIRE(stacks->setTakeFadeMs(1200).isEmpty());
        CHECK(stacks->takeFadeMs() == 1200);
        CHECK(changed.count() == 1);
        // The same again changes nothing.
        REQUIRE(stacks->setTakeFadeMs(1200).isEmpty());
        CHECK(changed.count() == 1);
        // Out of range, the nearest end of it.
        REQUIRE(stacks->setTakeFadeMs(0).isEmpty());
        CHECK(stacks->takeFadeMs() == seventhslide::model::k_min_take_fade_ms);
        REQUIRE(stacks->setTakeFadeMs(750).isEmpty());
    }
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(tmp.path));
    CHECK(restarted.library_show().stacks()->takeFadeMs() == 750);
}

TEST_CASE("The service list marks the row cued in the focused stack's Preview",
          "[app][preview][service]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    using seventhslide::db::MediaKind;
    for (const char* file : {"a.png", "b.png", "c.png"}) {
        facade.media_repo()->upsert_file(MediaKind::Image, file, file);
    }
    const auto folder_id = facade.media_repo()->folders(MediaKind::Image).create("Pack");
    for (const char* file : {"a.png", "b.png", "c.png"}) {
        (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder_id, file);
    }
    facade.refresh_library();
    REQUIRE(add_image_folder(*facade.library_show().rundown(), static_cast<qint64>(folder_id)));
    REQUIRE(facade.library_show().stacks()->setStackPreview(facade.library_show().stacks()->focusedStackId(), true).isEmpty());

    auto* rows = facade.library_show().rundown()->items();
    const auto role = [rows](int r) { return rows->data(rows->index(0), r).toBool(); };

    // Cued at its third picture: in the Preview, and marked so.
    REQUIRE(facade.library_show().live()->selectServiceItemAtImage(0, 2));
    CHECK(facade.library_show().preview()->lineCursor() == 2);
    CHECK_FALSE(facade.library_show().program()->occupied());
    CHECK(role(ServiceItemModel::CuedRole));
    CHECK_FALSE(role(ServiceItemModel::SelectedRole));

    // Taken: live, where it was cued.
    REQUIRE(facade.library_show().stacks()->transition(facade.library_show().stacks()->focusedStackId()).isEmpty());
    CHECK(facade.library_show().program()->lineCursor() == 2);
    CHECK(role(ServiceItemModel::SelectedRole));
    CHECK_FALSE(role(ServiceItemModel::CuedRole));
    CHECK(facade.library_show().live()->service_item_index() == 0);

    // Shift+double-click: straight live, past the Preview.
    REQUIRE(facade.library_show().live()->selectServiceItemAtImage(0, 1, /*live=*/true));
    CHECK(facade.library_show().program()->lineCursor() == 1);
    CHECK_FALSE(facade.library_show().preview()->occupied());

    // Cued again, then sent straight live at another picture: each side where
    // it was sent, the cued one left alone.
    REQUIRE(facade.library_show().live()->selectServiceItemAtImage(0, 1));
    REQUIRE(facade.library_show().live()->selectServiceItemAtImage(0, 2, /*live=*/true));
    CHECK(facade.library_show().program()->lineCursor() == 2);
    CHECK(facade.library_show().preview()->lineCursor() == 1);
}

TEST_CASE("A take says the focused stack's sides are traded before it lists them again",
          "[app][preview][scroll]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto* stacks = facade.library_show().stacks();
    const auto main = main_id(facade);
    REQUIRE(stacks->setStackPreview(main, true).isEmpty());

    // Two songs of their own lines, one live and one cued.
    auto other = demo_song();
    other.title = "Other Song";
    other.lyrics = "[V1]\nA line of its own\n\n[V2]\nAnd another";
    facade.library_show().live()->play_song(demo_song(), Land::Live);
    facade.library_show().live()->play_song(other);
    REQUIRE(facade.library_show().program()->occupied());
    REQUIRE(facade.library_show().preview()->occupied());

    // What the wells hear, in the order they hear it.
    std::vector<std::string> heard;
    QObject::connect(&facade.library_show(), &ShowConsole::focusedSidesSwapping,
                     [&] { heard.emplace_back("swapping"); });
    QObject::connect(facade.library_show().program()->lines(), &QAbstractItemModel::modelAboutToBeReset,
                     [&] { heard.emplace_back("program reset"); });
    QObject::connect(facade.library_show().preview()->lines(), &QAbstractItemModel::modelAboutToBeReset,
                     [&] { heard.emplace_back("preview reset"); });
    QObject::connect(&facade.library_show(), &ShowConsole::focusedStackChanged,
                     [&] { heard.emplace_back("focus"); });

    // The take: said once, before either side's lines are reset and before
    // the focus says they changed.
    REQUIRE(stacks->transition(main).isEmpty());
    REQUIRE_FALSE(heard.empty());
    CHECK(heard.front() == "swapping");
    CHECK(std::ranges::count(heard, std::string("swapping")) == 1);
    CHECK(std::ranges::count(heard, std::string("program reset")) == 1);
    CHECK(std::ranges::count(heard, std::string("preview reset")) == 1);
    CHECK(std::ranges::count(heard, std::string("focus")) >= 1);
    CHECK(facade.library_show().session().focused_stack().program.song().title == "Other Song");

    // Clearing what is cued trades nothing.
    QSignalSpy swapping(&facade.library_show(), &ShowConsole::focusedSidesSwapping);
    REQUIRE(stacks->clearPreview(main).isEmpty());
    CHECK(swapping.isEmpty());

    // A take on a stack the Controller does not show trades nothing there.
    REQUIRE(stacks->addStack(QStringLiteral("Lobby"), QStringLiteral("info")).isEmpty());
    const auto lobby = stacks->stacks().back().toMap().value(QStringLiteral("id")).toString();
    REQUIRE(stacks->setStackPreview(lobby, true).isEmpty());
    stacks->armSendTo(lobby);
    facade.library_show().live()->play_song(other);
    stacks->setFocusedStackId(main);
    REQUIRE(stacks->focusedStackId() == main);
    REQUIRE(stacks->transition(lobby).isEmpty());
    CHECK(swapping.isEmpty());
    CHECK(stacks->focusedStackId() == main);
    // Nor later, once it is shown: that take was let go with its change.
    stacks->setFocusedStackId(lobby);
    REQUIRE(stacks->focusedStackId() == lobby);
    REQUIRE(facade.library_show().program()->jumpToLine(1));
    CHECK(swapping.isEmpty());

    // And on the one it shows, it does.
    stacks->armSendTo(main);
    facade.library_show().live()->play_song(demo_song());
    stacks->setFocusedStackId(main);
    REQUIRE(stacks->transition(main).isEmpty());
    CHECK(swapping.count() == 1);

    // By a transition of its own too, as Transition's menu takes.
    facade.library_show().live()->play_song(other);
    REQUIRE(facade.library_show().preview()->occupied());
    REQUIRE(stacks->transitionWith(main, QStringLiteral("fade"), 300, QString()).isEmpty());
    CHECK(swapping.count() == 2);
}
