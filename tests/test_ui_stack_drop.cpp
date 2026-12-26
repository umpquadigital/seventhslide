// A row dragged from the Library or the Service onto one of the Controller's
// stack tabs is sent to that stack, once, as a double-click sends it: cued in
// its Preview where it has one, live with Shift held at the drop. Only one
// item goes; a selection of several does not, nor does a drop anywhere else.
//
// Shift+click or middle-click on a tab clears what is live there, and with
// nothing live, what is cued.

#include <catch2/catch_test_macros.hpp>

#include "operator_ui.hpp"
#include "facade_all.hpp"
#include "facade_helpers.hpp"
#include "row_signals.hpp"
#include "rundown_adds.hpp"
#include "sample_library.hpp"
#include "test_wait.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/model/content_kind.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/session/session.hpp>

#include <QQuickItem>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <string>

using seventhslide::app::SessionFacade;
using seventhslide::session::StackSide;
using seventhslide::test::browser_of;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::drag;
using seventhslide::test::drag_with;
using seventhslide::test::InOwnFolder;
using seventhslide::test::list_view_of;
using seventhslide::test::new_stack;
using seventhslide::test::OperatorUi;
using seventhslide::test::role_values;
using seventhslide::test::row_of;
using seventhslide::test::rundown_row;
using seventhslide::test::visible_qml_items_of;
using seventhslide::test::visible_text_under;
using namespace seventhslide::test::ui;

namespace {

const std::string k_main(seventhslide::model::k_default_stack_id);

/// A second stack, "Lobby", with the main stack: its id.
std::string add_lobby(SessionFacade& facade)
{
    return new_stack(facade, "Lobby").toStdString();
}

/// What side ``side`` of stack ``id`` shows, as the remote names it; "" for nothing.
std::string showing(SessionFacade& facade, const std::string& id,
                    StackSide side = StackSide::Program)
{
    const auto* runtime = facade.library_show().session().runtime({id, side});
    if (runtime == nullptr || !runtime->occupied()) {
        return {};
    }
    return facade.library_show().live()->title_of_stack(*runtime).toStdString();
}

/// Stack ``name``'s tab in the Controller, once the strip shows it.
QQuickItem* tab_of(const OperatorUi& ui, const QString& name)
{
    QQuickItem* text = nullptr;
    const bool shown = seventhslide::test::wait_until([&] {
        const auto strips =
            visible_qml_items_of(ui.window()->contentItem(), "ControllerStackStrip");
        text = strips.size() == 1 ? visible_text_under(strips.front(), name) : nullptr;
        return text != nullptr;
    });
    INFO("tab " << name.toStdString());
    REQUIRE(shown);
    return text;
}

/// Whether stack ``name``'s tab has left the Controller's strip, once the
/// strip has caught up. The strip itself must still show.
bool tab_gone(const OperatorUi& ui, const QString& name)
{
    return seventhslide::test::wait_until([&] {
        const auto strips =
            visible_qml_items_of(ui.window()->contentItem(), "ControllerStackStrip");
        return strips.size() == 1 && visible_text_under(strips.front(), name) == nullptr;
    });
}

/// Whether rundown row ``row`` is marked as the focused stack's (blue).
bool marked(SessionFacade& facade, int row)
{
    return rundown_row(facade, row, seventhslide::app::ServiceItemModel::SelectedRole).toBool();
}

/// The Songs tab's list, shown.
QQuickItem* song_list(const OperatorUi& ui, SessionFacade& facade)
{
    QObject* panel = ui.open_library_tab(0);
    return list_view_of(panel, facade.library()->songs());
}

/// The rundown's list.
QQuickItem* rundown(const OperatorUi& ui, SessionFacade& facade)
{
    QObject* panel = ui.find_component("ServicePanel");
    return list_view_of(panel, facade.library_show().rundown()->items());
}

/// Both stacks hold a song, so both have a tab: Bravo on the main stack,
/// Charlie in the Lobby.
void fill_both(SessionFacade& facade, const Library& lib, const std::string& lobby)
{
    REQUIRE(facade.library_show().live()->playSong(lib.songs[1], true, QString::fromStdString(k_main)));
    REQUIRE(facade.library_show().live()->playSong(lib.songs[2], true, QString::fromStdString(lobby)));
    REQUIRE(showing(facade, k_main) == "Bravo");
    REQUIRE(showing(facade, lobby) == "Charlie");
}

}  // namespace

TEST_CASE("A song dropped on a stack's tab goes to that stack", "[ui][drag][stacks]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    const auto lobby = add_lobby(facade);
    fill_both(facade, lib, lobby);
    OperatorUi ui(facade);
    QQuickItem* list = song_list(ui, facade);
    auto* w = ui.window();

    // Alpha, dropped on the Lobby's tab: there, and focused; the service and
    // the main stack are as they were.
    drag(w, centre_of(row_of(list, 0)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(showing(facade, lobby) == "Alpha");
    CHECK(showing(facade, k_main) == "Bravo");
    CHECK(facade.library_show().session().focused_stack_id() == lobby);
    CHECK(facade.library_show().rundown()->items()->rowCount() == 4);

    // Let go on the Controller but off its tabs, it goes nowhere.
    auto* controller = qobject_cast<QQuickItem*>(ui.find_component("ControllerColumn"));
    REQUIRE(controller != nullptr);
    QQuickItem* title = visible_text_under(controller, QStringLiteral("Controller"));
    REQUIRE(title != nullptr);
    drag(w, centre_of(row_of(list, 2)), centre_of(title));
    CHECK(showing(facade, lobby) == "Alpha");
    CHECK(showing(facade, k_main) == "Bravo");
    CHECK(facade.library_show().rundown()->items()->rowCount() == 4);

    // Two songs are not one item: nothing goes, and nothing is added.
    click(w, centre_of(row_of(list, 1)));
    click(w, centre_of(row_of(list, 3)), k_ctrl);
    drag(w, centre_of(row_of(list, 3)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(showing(facade, lobby) == "Alpha");
    CHECK(facade.library_show().rundown()->items()->rowCount() == 4);

    // With no service open, a song still goes to a tab. Closing the service
    // clears the stacks, so they are filled again for their tabs.
    REQUIRE(facade.library_show().rundown()->closeService().isEmpty());
    fill_both(facade, lib, lobby);
    click(w, centre_of(row_of(list, 3)));
    drag(w, centre_of(row_of(list, 3)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(showing(facade, lobby) == "Delta");
    CHECK(showing(facade, k_main) == "Bravo");
}

TEST_CASE("A row dropped on a tab is cued in that stack's Preview, or live with Shift",
          "[ui][drag][stacks][preview]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    const auto lobby = add_lobby(facade);
    fill_both(facade, lib, lobby);
    REQUIRE(facade.library_show().stacks()->setStackPreview(QString::fromStdString(lobby), true).isEmpty());
    OperatorUi ui(facade);
    QQuickItem* list = song_list(ui, facade);
    auto* w = ui.window();

    drag(w, centre_of(row_of(list, 0)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(showing(facade, lobby, StackSide::Preview) == "Alpha");
    CHECK(showing(facade, lobby) == "Charlie");

    // Shift, held at the drop (held from the press it picks a range), goes
    // straight live.
    drag_with(w, centre_of(row_of(list, 3)), centre_of(tab_of(ui, QStringLiteral("Lobby"))),
              {}, k_shift);
    CHECK(showing(facade, lobby) == "Delta");
}

TEST_CASE("A rundown row dropped on a tab goes there once, and is not moved",
          "[ui][drag][stacks]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    const auto lobby = add_lobby(facade);
    fill_both(facade, lib, lobby);
    OperatorUi ui(facade);
    QTest::qWait(50);
    QQuickItem* list = rundown(ui, facade);
    auto* w = ui.window();
    const auto order = [&facade] {
        return role_values<std::vector<qint64>>(*facade.library_show().rundown()->items(),
                                                seventhslide::app::ServiceItemModel::ItemIdRole);
    };
    // The rundown on its first row, live on the main stack.
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(showing(facade, k_main) == "Alpha");

    // Its last row (Delta), dropped on the Lobby's tab: there, the rundown
    // in the same order, and still on its first row. Delta is not marked as
    // the rundown's, though the Lobby, which shows it, has the focus.
    drag(w, centre_of(row_of(list, 3)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(showing(facade, lobby) == "Delta");
    CHECK(showing(facade, k_main) == "Alpha");
    CHECK(order() == lib.items);
    CHECK(facade.library_show().session().service_item_index() == 0);
    CHECK(facade.library_show().session().focused_stack_id() == lobby);
    CHECK_FALSE(marked(facade, 3));

    // Two rows are not one: they go nowhere, not even to the list's end.
    click(w, centre_of(row_of(list, 1)));
    click(w, centre_of(row_of(list, 2)), k_ctrl);
    drag(w, centre_of(row_of(list, 2)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(showing(facade, lobby) == "Delta");
    CHECK(order() == lib.items);

    // Dropped where they are, they change nothing.
    {
        QSignalSpy changed(facade.library_show().rundown(), &seventhslide::app::RundownController::liveChanged);
        drag(w, centre_of(row_of(list, 2)), seventhslide::test::point_in(row_of(list, 1), [](QSizeF s) {
                 return QPointF(s.width() / 2, s.height() * 0.8);
             }));
        CHECK(order() == lib.items);
        CHECK(changed.isEmpty());
        CHECK(ui.find_component("ServicePanel")->property("itemSelectionCount").toInt() == 2);
    }

    // A drop back in the list still moves a row.
    click(w, centre_of(row_of(list, 0)));
    drag(w, centre_of(row_of(list, 0)), seventhslide::test::point_in(row_of(list, 2), [](QSizeF s) {
             return QPointF(s.width() / 2, s.height() * 0.8);
         }));
    CHECK(order() == std::vector{lib.items[1], lib.items[2], lib.items[0], lib.items[3]});

    // Cued in a Preview, and with Shift held at the drop, live.
    REQUIRE(facade.library_show().stacks()->setStackPreview(QString::fromStdString(lobby), true).isEmpty());
    drag(w, centre_of(row_of(list, 1)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(showing(facade, lobby, StackSide::Preview) == "Charlie");
    drag_with(w, centre_of(row_of(list, 0)), centre_of(tab_of(ui, QStringLiteral("Lobby"))),
              {}, k_shift);
    CHECK(showing(facade, lobby) == "Bravo");
    CHECK(order() == std::vector{lib.items[1], lib.items[2], lib.items[0], lib.items[3]});
}

TEST_CASE("A rundown row held over a tab is the one that goes there, whatever comes or goes above it",
          "[ui][drag][stacks]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    const auto lobby = add_lobby(facade);
    fill_both(facade, lib, lobby);
    OperatorUi ui(facade);
    QQuickItem* list = rundown(ui, facade);
    auto* w = ui.window();
    auto* items = facade.library_show().rundown();

    const QPoint to = centre_of(tab_of(ui, QStringLiteral("Lobby")));
    const auto hold = [&](int row) {
        QTest::mousePress(w, Qt::LeftButton, {}, centre_of(row_of(list, row)));
        QTest::mouseMove(w, to);
        REQUIRE(ui.find_component("ServicePanel")->property("stackDropId").toString().toStdString() == lobby);
    };

    SECTION("a row comes in above it")
    {
        hold(3);
        REQUIRE(seventhslide::test::rundown_adds::add_song(*items, lib.songs[0], 0));
        QTest::mouseRelease(w, Qt::LeftButton, {}, to);
        CHECK(showing(facade, lobby) == "Delta");
        CHECK(items->items()->rowCount() == 5);
    }
    SECTION("it goes itself, and nothing is sent")
    {
        hold(2);
        REQUIRE(items->removeItems({QVariant::fromValue(lib.items[2])}).isEmpty());
        QTest::mouseRelease(w, Qt::LeftButton, {}, to);
        CHECK(showing(facade, lobby) == "Charlie");
        CHECK(items->items()->rowCount() == 3);
    }
    CHECK(showing(facade, k_main) == "Bravo");
}

TEST_CASE("A picture dropped on a tab from the media browser goes to that stack",
          "[ui][drag][stacks]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    const auto lobby = add_lobby(facade);
    fill_both(facade, lib, lobby);
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list = list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    REQUIRE(list->property("count").toInt() == 4);
    auto* w = ui.window();

    drag(w, centre_of(row_of(list, 1)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(facade.library_show().session().runtime({lobby})->content_kind()
          == seventhslide::model::ContentKind::Image);
    CHECK(showing(facade, k_main) == "Bravo");
    CHECK(facade.library_show().rundown()->items()->rowCount() == 4);
}

TEST_CASE("One item of every kind goes to the tab it is dropped on, and nothing else does",
          "[ui][drag][stacks][preview]")
{
    using seventhslide::model::ContentKind;
    InOwnFolder<seventhslide::test::DiskFacade> facade;
    const auto lib = seventhslide::test::fill_sample_library(facade);
    // The passage is of the chapter looked at.
    REQUIRE(facade.bibles()->selectBible(lib.bible));
    REQUIRE(facade.bibles()->resolveBibleRef(QStringLiteral("John 3"))
                .value(QStringLiteral("success"))
                .toBool());
    // A page nobody serves: it is live, and shows nothing.
    const auto page = facade.webLibrary()
                          ->savePage(-1, {{QStringLiteral("name"), QStringLiteral("Page")},
                                          {QStringLiteral("url"), QStringLiteral("http://127.0.0.1:9/")}})
                          .value(QStringLiteral("id"));
    REQUIRE(page.toLongLong() > 0);

    const auto lobby = add_lobby(facade);
    const QString lobby_id = QString::fromStdString(lobby);
    auto* live = facade.library_show().live();
    auto* stacks = facade.library_show().stacks();
    REQUIRE(stacks->setStackPreview(lobby_id, true).isEmpty());
    REQUIRE(live->playSong(lib.first_song, true, QString::fromStdString(k_main)));
    REQUIRE(live->playSong(lib.first_song, true, lobby_id));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("ServicePanel");

    // A Library drag of ``payload``, let go on the Lobby's tab.
    const auto drop = [&](const QVariantMap& payload, bool shift) {
        const QPoint at = centre_of(tab_of(ui, QStringLiteral("Lobby")));
        REQUIRE(seventhslide::test::call(panel, "beginLibAddDrag", payload, QStringLiteral("Row"), 0, 0,
                                         false)
                    .toBool());
        return seventhslide::test::call(panel, "finishLibAddDragFrom",
                                        QVariant::fromValue(ui.window()->contentItem()), at.x(), at.y(),
                                        shift)
            .toBool();
    };
    const auto lobby_side = [&](StackSide side) {
        return facade.library_show().session().runtime({lobby, side});
    };
    const auto one = [](const QVariant& item) { return QVariantList{item}; };

    struct Kind {
        QVariantMap payload;
        ContentKind content;
        /// How many images it steps through.
        int images = 0;
    };
    const QString kind = QStringLiteral("kind");
    const QString files = QStringLiteral("filenames");
    const std::vector<Kind> kinds{
        {{{kind, QStringLiteral("songs")}, {QStringLiteral("songIds"), one(qint64{lib.first_song + 1})}},
         ContentKind::Song},
        {{{kind, QStringLiteral("bible")},
          {QStringLiteral("verseStart"), 16},
          {QStringLiteral("verseEnd"), 17}},
         ContentKind::Bible},
        {{{kind, QStringLiteral("freeform")}, {QStringLiteral("freeformId"), lib.freeform}},
         ContentKind::Freeform},
        {{{kind, QStringLiteral("image")}, {files, one(QStringLiteral("city.png"))}}, ContentKind::Image, 1},
        {{{kind, QStringLiteral("image_folder")},
          {QStringLiteral("folderIds"), one(qint64{lib.image_folder})}},
         ContentKind::Image, 2},
        {{{kind, QStringLiteral("video")}, {files, one(QStringLiteral("welcome loop.mp4"))}},
         ContentKind::Video},
        {{{kind, QStringLiteral("audio")}, {files, one(QStringLiteral("Postlude.flac"))}},
         ContentKind::Audio},
        {{{kind, QStringLiteral("web")}, {QStringLiteral("pageIds"), one(page)}}, ContentKind::Web},
        {{{kind, QStringLiteral("live")},
          {QStringLiteral("sources"), one(QVariantMap{{kind, QStringLiteral("device")},
                                                      {QStringLiteral("name"),
                                                       QStringLiteral("No Such Webcam 9000")}})}},
         ContentKind::Live},
    };
    for (const Kind& k : kinds) {
        INFO(k.payload.value(kind).toString().toStdString());
        // Cued in its Preview, what is live left alone; with Shift, live.
        REQUIRE(stacks->clearPreview(lobby_id).isEmpty());
        REQUIRE(live->playSong(lib.first_song, true, lobby_id));
        for (const bool shift : {false, true}) {
            INFO((shift ? "live" : "cued"));
            CHECK(drop(k.payload, shift));
            const auto* side = lobby_side(shift ? StackSide::Program : StackSide::Preview);
            REQUIRE(side != nullptr);
            CHECK(side->content_kind() == k.content);
            CHECK(side->image_playlist().count() == k.images);
            CHECK(side->image_playlist().index == 0);
            CHECK_FALSE(side->playback().loop);
            if (k.content == ContentKind::Song) {
                CHECK(side->song().title == "Holy Holy Holy");
            }
            if (!shift) {
                CHECK(showing(facade, lobby) == "Amazing Grace");
            }
        }
        CHECK(showing(facade, k_main) == "Amazing Grace");
    }

    // Several items, or a folder of videos, are not one: the drop is refused.
    REQUIRE(live->playSong(lib.first_song, true, lobby_id));
    REQUIRE(stacks->clearPreview(lobby_id).isEmpty());
    const int rows = facade.library_show().rundown()->items()->rowCount();
    const std::vector<QVariantMap> refused{
        {{kind, QStringLiteral("songs")},
         {QStringLiteral("songIds"), QVariantList{qint64{lib.first_song}, qint64{lib.first_song + 1}}}},
        {{kind, QStringLiteral("bible")}, {QStringLiteral("ranges"), QVariantList{}}},
        {{kind, QStringLiteral("image")}, {files, QStringList{QStringLiteral("city.png"), QStringLiteral("snow.png")}}},
        {{kind, QStringLiteral("video_folder")}, {QStringLiteral("folderIds"), one(1)}},
        {{kind, QStringLiteral("batch")}, {QStringLiteral("items"), QVariantList{}}},
        {{files, one(QStringLiteral("city.png"))}},
    };
    for (const QVariantMap& payload : refused) {
        INFO(payload.value(kind).toString().toStdString());
        CHECK_FALSE(drop(payload, true));
        CHECK(showing(facade, lobby) == "Amazing Grace");
        CHECK(facade.library_show().rundown()->items()->rowCount() == rows);
    }
    stacks->clearAllStacks();
}

TEST_CASE("Shift+click on a tab clears what is live, then what is cued",
          "[ui][stacks][preview]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    const auto lobby = add_lobby(facade);
    fill_both(facade, lib, lobby);
    const QString lobby_id = QString::fromStdString(lobby);
    REQUIRE(facade.library_show().stacks()->setStackPreview(lobby_id, true).isEmpty());
    REQUIRE(facade.library_show().live()->playSong(lib.songs[0], false, lobby_id));
    REQUIRE(showing(facade, lobby, StackSide::Preview) == "Alpha");
    OperatorUi ui(facade);
    auto* w = ui.window();

    // Live and cued: the first clears what is live, and the tab stays for
    // what is cued.
    click(w, centre_of(tab_of(ui, QStringLiteral("Lobby"))), k_shift);
    CHECK(showing(facade, lobby).empty());
    CHECK(showing(facade, lobby, StackSide::Preview) == "Alpha");

    // Only cued: the second closes the tab. The main stack is untouched.
    click(w, centre_of(tab_of(ui, QStringLiteral("Lobby"))), k_shift);
    CHECK(showing(facade, lobby, StackSide::Preview).empty());
    CHECK(tab_gone(ui, QStringLiteral("Lobby")));
    CHECK(showing(facade, k_main) == "Bravo");

    // Cued alone from the first, one middle-click closes it.
    REQUIRE(facade.library_show().live()->playSong(lib.songs[2], false, lobby_id));
    REQUIRE(showing(facade, lobby, StackSide::Preview) == "Charlie");
    click(w, centre_of(tab_of(ui, QStringLiteral("Lobby"))), {}, Qt::MiddleButton);
    CHECK(showing(facade, lobby, StackSide::Preview).empty());
    CHECK(tab_gone(ui, QStringLiteral("Lobby")));
    CHECK(showing(facade, k_main) == "Bravo");
}
