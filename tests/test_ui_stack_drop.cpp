// A row dragged from the Library or the Service onto one of the Controller's
// stack tabs is sent to that stack, once, as a double-click sends it: cued in
// its Preview where it has one, live with Shift held at the drop. Only one
// item goes; a selection of several does not, nor does a drop anywhere else.
//
// Shift+click or middle-click on a tab clears what is live there, and with
// nothing live, what is cued.

#include <catch2/catch_test_macros.hpp>

#include "library_controller.hpp"
#include "live_controller.hpp"
#include "media_controller.hpp"
#include "operator_ui.hpp"
#include "facade_all.hpp"
#include "stack_controller.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/session/session.hpp>

#include <QByteArray>
#include <QQuickItem>
#include <QString>
#include <QTest>
#include <QVariant>

#include <string>

using seventhslide::app::SessionFacade;
using seventhslide::session::StackSide;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::drag;
using seventhslide::test::drag_released_with;
using seventhslide::test::list_view_of;
using seventhslide::test::OperatorUi;
using seventhslide::test::row_of;
using seventhslide::test::visible_qml_items_of;
using seventhslide::test::visible_text_under;
using namespace seventhslide::test::ui;

namespace {

const std::string k_main(seventhslide::model::k_default_stack_id);

/// A second stack, "Lobby", with the main stack: its id.
std::string add_lobby(SessionFacade& facade)
{
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby")).isEmpty());
    for (const QVariant& s : facade.library_show().stacks()->stacks()) {
        const auto m = s.toMap();
        if (m.value(QStringLiteral("name")).toString() == QStringLiteral("Lobby")) {
            return m.value(QStringLiteral("id")).toString().toStdString();
        }
    }
    FAIL("no Lobby");
    return {};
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
    return facade.library_show().rundown()->items()
        ->data(facade.library_show().rundown()->items()->index(row, 0),
               seventhslide::app::ServiceItemModel::SelectedRole)
        .toBool();
}

/// The Songs tab's list, shown.
QQuickItem* song_list(const OperatorUi& ui, SessionFacade& facade)
{
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel != nullptr);
    REQUIRE(panel->setProperty("tabIndex", 0));
    QTest::qWait(50);
    QQuickItem* list = list_view_of(panel, facade.library()->property("songs").value<QObject*>());
    REQUIRE(list != nullptr);
    return list;
}

/// The rundown's list.
QQuickItem* rundown(const OperatorUi& ui, SessionFacade& facade)
{
    QObject* panel = ui.find_component("ServicePanel");
    REQUIRE(panel != nullptr);
    QQuickItem* list = list_view_of(panel, facade.library_show().rundown()->items());
    REQUIRE(list != nullptr);
    return list;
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
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    const Library lib = build(facade, dir.path);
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
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("A row dropped on a tab is cued in that stack's Preview, or live with Shift",
          "[ui][drag][stacks][preview]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    const Library lib = build(facade, dir.path);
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
    drag_released_with(w, centre_of(row_of(list, 3)),
                       centre_of(tab_of(ui, QStringLiteral("Lobby"))), k_shift);
    CHECK(showing(facade, lobby) == "Delta");
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("A rundown row dropped on a tab goes there once, and is not moved",
          "[ui][drag][stacks]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    const Library lib = build(facade, dir.path);
    const auto lobby = add_lobby(facade);
    fill_both(facade, lib, lobby);
    OperatorUi ui(facade);
    QTest::qWait(50);
    QQuickItem* list = rundown(ui, facade);
    auto* w = ui.window();
    const auto order = [&facade] {
        std::vector<qint64> out;
        for (int r = 0; r < facade.library_show().rundown()->items()->rowCount(); ++r) {
            out.push_back(facade.library_show().rundown()->items()
                              ->data(facade.library_show().rundown()->items()->index(r, 0),
                                     seventhslide::app::ServiceItemModel::ItemIdRole)
                              .toLongLong());
        }
        return out;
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
    drag_released_with(w, centre_of(row_of(list, 0)),
                       centre_of(tab_of(ui, QStringLiteral("Lobby"))), k_shift);
    CHECK(showing(facade, lobby) == "Bravo");
    CHECK(order() == std::vector{lib.items[1], lib.items[2], lib.items[0], lib.items[3]});
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("A picture dropped on a tab from the media browser goes to that stack",
          "[ui][drag][stacks]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    const Library lib = build(facade, dir.path);
    const auto lobby = add_lobby(facade);
    fill_both(facade, lib, lobby);
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel != nullptr);
    REQUIRE(panel->setProperty("tabIndex", 4));
    QTest::qWait(50);
    QObject* browser = nullptr;
    for (QObject* o : panel->findChildren<QObject*>()) {
        if (QByteArray(o->metaObject()->className()).startsWith("MediaBrowser_QMLTYPE_")
            && o->property("isImage").toBool()) {
            browser = o;
        }
    }
    REQUIRE(browser != nullptr);
    QQuickItem* list =
        list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    REQUIRE(list != nullptr);
    REQUIRE(list->property("count").toInt() == 4);
    auto* w = ui.window();

    drag(w, centre_of(row_of(list, 1)), centre_of(tab_of(ui, QStringLiteral("Lobby"))));
    CHECK(facade.library_show().session().runtime({lobby})->content_kind()
          == seventhslide::model::ContentKind::Image);
    CHECK(showing(facade, k_main) == "Bravo");
    CHECK(facade.library_show().rundown()->items()->rowCount() == 4);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Shift+click on a tab clears what is live, then what is cued",
          "[ui][stacks][preview]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    const Library lib = build(facade, dir.path);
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
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}
