// The operator window's dock and bottom bar, driven as the operator drives
// them: Layout ▾ shows and hides panels and turns Edit Mode on; the lines
// resize and a title bar collapses its panel at any time; in Edit Mode a
// panel moves by its title bar to any side of another panel or the
// Controller; the bar's buttons open Settings.

#include <catch2/catch_test_macros.hpp>

#include "dock_layout.hpp"
#include "facade_helpers.hpp"
#include "operator_ui.hpp"
#include "test_temp_dir.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <QCursor>
#include <QJSValue>
#include <QPointingDevice>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QString>
#include <QTest>

#include <string>
#include <utility>

using seventhslide::app::DockLayout;
using seventhslide::app::DockState;
using seventhslide::test::DiskFacade;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::ui::BuiltFacade;
using seventhslide::test::OperatorUi;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::dock_panel;
using seventhslide::test::drag;
using seventhslide::test::visible_items_of;
using seventhslide::test::visible_text_under;
using seventhslide::test::wheel;

namespace {

/// Panel ``panel``'s title bar.
QQuickItem* title_bar(QQuickItem* panel)
{
    auto* bar = panel->findChild<QQuickItem*>(QStringLiteral("dockTitleBar"));
    INFO("the panel's title bar");
    REQUIRE(bar != nullptr);
    return bar;
}

/// Where panel ``id``'s title is, to drag it by.
QPoint title_of(const OperatorUi& ui, const QString& id, const QString& title)
{
    QQuickItem* text = visible_text_under(dock_panel(ui, id), title);
    REQUIRE(text != nullptr);
    return centre_of(text);
}

/// Item ``label`` of the open Layout menu.
QPoint layout_menu_item(const OperatorUi& ui, const QString& label)
{
    QObject* menu = ui.window()->findChild<QObject*>(QStringLiteral("layoutMenu"));
    REQUIRE(menu != nullptr);
    REQUIRE(menu->property("visible").toBool());
    auto* items = menu->property("contentItem").value<QQuickItem*>();
    REQUIRE(items != nullptr);
    QQuickItem* row = visible_text_under(items, label);
    INFO("menu item " << label.toStdString());
    REQUIRE(row != nullptr);
    return centre_of(row);
}

void open_layout_menu(const OperatorUi& ui)
{
    auto* button = ui.window()->findChild<QQuickItem*>(QStringLiteral("layoutButton"));
    REQUIRE(button != nullptr);
    click(ui.window(), centre_of(button));
}

}  // namespace

TEST_CASE("Layout shows and hides panels, and resets them", "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);

    QQuickItem* library = dock_panel(ui, QStringLiteral("library"));
    QQuickItem* service = dock_panel(ui, QStringLiteral("service"));
    REQUIRE(library->isVisible());
    const qreal shared = library->height() + service->height();

    open_layout_menu(ui);
    click(ui.window(), layout_menu_item(ui, QStringLiteral("Library")));
    CHECK(layout->hidden() == QStringList{QStringLiteral("library"), QStringLiteral("timers")});
    CHECK_FALSE(library->isVisible());
    // The Service takes the whole column.
    CHECK(service->height() > shared);

    // The menu stays open for the next panel; Reset layout puts all back.
    click(ui.window(), layout_menu_item(ui, QStringLiteral("Reset layout")));
    CHECK(layout->hidden() == QStringList{QStringLiteral("timers")});
    CHECK(library->isVisible());
    ui.check_no_warnings();
}

TEST_CASE("Resting on Outputs or Audio Mixer in Layout offers horizontal and vertical",
          "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    seventhslide::test::laid_out(ui.window());
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);
    const auto choice = [&ui](const char* label) {
        return visible_text_under(ui.window()->contentItem(), QString::fromUtf8(label));
    };
    const auto rest_on = [&](const char* panel) {
        QTest::mouseMove(ui.window(), layout_menu_item(ui, QString::fromUtf8(panel)));
    };

    for (const auto& [label, id] :
         {std::pair{"Outputs", "outputs"}, std::pair{"Audio Mixer", "mixer"}}) {
        INFO("panel " << label);
        QQuickItem* panel = dock_panel(ui, QString::fromUtf8(id));
        const QRectF where(panel->position(), panel->size());
        open_layout_menu(ui);
        CHECK(choice("Horizontal") == nullptr);
        rest_on(label);
        REQUIRE(QTest::qWaitFor([&] { return choice("Horizontal") != nullptr; }, 5000));

        // Picked: the panel turns where it is, and stays shown.
        click(ui.window(), centre_of(choice("Horizontal")));
        CHECK(layout->horizontal() == QStringList{QString::fromUtf8(id)});
        CHECK(QRectF(panel->position(), panel->size()) == where);
        CHECK(layout->hidden() == QStringList{QStringLiteral("timers")});
        REQUIRE(choice("Vertical") != nullptr);
        click(ui.window(), centre_of(choice("Vertical")));
        CHECK(layout->horizontal().isEmpty());

        // Off to a row with no such choice, it closes; the menu stays.
        rest_on("Library");
        REQUIRE(QTest::qWaitFor([&] { return choice("Horizontal") == nullptr; }, 5000));

        // Escape closes the menu and the choices with it.
        rest_on(label);
        REQUIRE(QTest::qWaitFor([&] { return choice("Horizontal") != nullptr; }, 5000));
        QTest::keyClick(ui.window(), Qt::Key_Escape);
        REQUIRE(QTest::qWaitFor([&] { return choice("Horizontal") == nullptr; }, 5000));
        CHECK(choice("Reset layout") == nullptr);
    }

    // Tapped, a row's arrow opens it, and it waits there for the choice: a
    // finger lifted leaves no pointer on the row.
    static QPointingDevice* const finger = QTest::createTouchDevice();
    const auto tap = [&](QPoint at) {
        QTest::touchEvent(ui.window(), finger).press(0, at);
        QTest::touchEvent(ui.window(), finger).release(0, at);
    };
    open_layout_menu(ui);
    const auto* rows = ui.window()
                           ->findChild<QObject*>(QStringLiteral("layoutMenu"))
                           ->property("contentItem")
                           .value<QQuickItem*>();
    tap({qRound(rows->mapToScene(QPointF(rows->width() - 14, 0)).x()),
         layout_menu_item(ui, QStringLiteral("Outputs")).y()});
    CHECK(layout->hidden() == QStringList{QStringLiteral("timers")});
    QTest::qWait(300);  // past the 200 ms the submenu waits before closing
    REQUIRE(choice("Horizontal") != nullptr);
    tap(centre_of(choice("Horizontal")));
    CHECK(layout->horizontal() == QStringList{QStringLiteral("outputs")});
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    REQUIRE(QTest::qWaitFor([&] { return choice("Horizontal") == nullptr; }, 5000));

    // A click on the row itself still hides the panel.
    open_layout_menu(ui);
    click(ui.window(), layout_menu_item(ui, QStringLiteral("Outputs")));
    CHECK(layout->hidden() == QStringList{QStringLiteral("outputs"), QStringLiteral("timers")});
    ui.check_no_warnings();
}

TEST_CASE("Horizontal, the Outputs' cards stand side by side, scroll and reorder across",
          "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    auto outputs = facade.library_show().session().outputs();
    outputs.resize(1);
    for (const char* name : {"Stage", "Lobby"}) {
        auto output = outputs.front();
        output.id = name;
        output.name = name;
        outputs.push_back(output);
    }
    const std::string first = outputs.front().name;
    facade.set_outputs(outputs);
    OperatorUi ui(facade);
    seventhslide::test::laid_out(ui.window());
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);
    layout->movePanel(QStringLiteral("outputs"), QString(), QStringLiteral("bottom"));
    layout->setHorizontal(QStringLiteral("outputs"), true);
    seventhslide::test::laid_out(ui.window());

    QQuickItem* panel = dock_panel(ui, QStringLiteral("outputs"));
    const auto card = [&](const std::string& name) {
        QQuickItem* title = visible_text_under(panel, QString::fromStdString(name));
        INFO("card " << name);
        REQUIRE(title != nullptr);
        return centre_of(title);
    };
    CHECK(card(first).y() == card("Stage").y());
    CHECK(card(first).x() < card("Stage").x());
    CHECK(card("Stage").x() < card("Lobby").x());

    // The first dropped past the middle of the second: after it.
    drag(ui.window(), card(first), card("Stage") + QPoint(200, 0));
    const auto& now = facade.library_show().session().outputs();
    REQUIRE(now.size() == 3);
    CHECK(now[0].name == "Stage");
    CHECK(now[1].name == first);
    CHECK(now[2].name == "Lobby");

    // In a low panel the cards are lower, not cut off at its foot.
    QQuickItem* list =
        seventhslide::test::list_view_of(ui.window(), facade.library_show().outputsOn());
    REQUIRE(list != nullptr);
    const int total = static_cast<int>(panel->parentItem()->height()) - 1;
    layout->resizeLine(QString(), 0, 1, total - 120, total);
    seventhslide::test::laid_out(ui.window());
    REQUIRE(panel->height() == 120);
    CHECK(seventhslide::test::row_of(list, 0)->height() <= list->height());

    // In a narrow one the wheel scrolls them, no further than the last; made
    // vertical again, the list is back at its start.
    layout->movePanel(QStringLiteral("outputs"), QStringLiteral("mixer"), QStringLiteral("top"));
    seventhslide::test::laid_out(ui.window());
    const qreal end = list->property("contentWidth").toReal() - list->width();
    REQUIRE(end > 60);
    wheel(ui.window(), centre_of(list), -120);
    CHECK(list->property("contentX").toReal() == 60);
    wheel(ui.window(), centre_of(list), -120 * 100);
    CHECK(list->property("contentX").toReal() == end);
    layout->setHorizontal(QStringLiteral("outputs"), false);
    seventhslide::test::laid_out(ui.window());
    CHECK(list->property("contentX").toReal() == 0);
    CHECK(list->property("contentY").toReal() == 0);
    CHECK(card("Stage").y() < card(first).y());
    ui.check_no_warnings();
}

TEST_CASE("The lines resize and a title bar collapses its panel, without Edit Mode",
          "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);
    REQUIRE_FALSE(layout->editMode());
    QQuickItem* service = dock_panel(ui, QStringLiteral("service"));
    QQuickItem* library = dock_panel(ui, QStringLiteral("library"));

    // The line right of the left column, dragged 60 px right, widens it.
    const int before = static_cast<int>(service->width());
    const QPoint line(before, ui.window()->height() / 2);
    drag(ui.window(), line, line + QPoint(60, 0));
    CHECK(layout->state().root.children[0].extent == before + 60);
    CHECK(service->width() == before + 60);

    // The line under the Service, dragged down, gives it more height.
    const qreal service_h = service->height();
    const QPoint under = service->mapToScene(QPointF(service->width() / 2,
                                                     service->height())).toPoint();
    drag(ui.window(), under, under + QPoint(0, 40));
    CHECK(service->height() > service_h + 30);

    // A click on the Service's title bar collapses it to the bar; the Library
    // takes the rest. Another opens it at the height it had.
    const qreal opened_h = service->height();
    click(ui.window(), title_of(ui, QStringLiteral("service"), QStringLiteral("Service")));
    CHECK(layout->collapsed() == QStringList{QStringLiteral("service")});
    CHECK(service->height() == title_bar(service)->height());
    CHECK(library->y() == service->height() + 1);
    CHECK(library->y() + library->height() == service->parentItem()->height());
    click(ui.window(), title_of(ui, QStringLiteral("service"), QStringLiteral("Service")));
    CHECK(layout->collapsed().isEmpty());
    CHECK(service->height() == opened_h);
    ui.check_no_warnings();
}

TEST_CASE("A drag from the Library opens a collapsed Service panel", "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);
    layout->setCollapsed(QStringLiteral("service"), true);
    QTest::qWait(20);

    // A song dragged toward the Service's bar: the panel opens to take it.
    QQuickItem* song = visible_text_under(dock_panel(ui, QStringLiteral("library")),
                                          QStringLiteral("Alpha"));
    REQUIRE(song != nullptr);
    drag(ui.window(), centre_of(song),
         title_of(ui, QStringLiteral("service"), QStringLiteral("Service")));
    CHECK(layout->collapsed().isEmpty());
    ui.check_no_warnings();
}

TEST_CASE("In Edit Mode, and only there, a panel moves by its title bar", "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);
    QQuickItem* outputs = dock_panel(ui, QStringLiteral("outputs"));
    QQuickItem* library = dock_panel(ui, QStringLiteral("library"));
    const QString title = QStringLiteral("Outputs");

    // Out of Edit Mode, a drag from the title bar moves nothing, and is not a
    // click: nothing collapses.
    drag(ui.window(), title_of(ui, QStringLiteral("outputs"), title),
         centre_of(library));
    CHECK(layout->state() == DockState::defaults());
    CHECK(layout->collapsed().isEmpty());

    open_layout_menu(ui);
    click(ui.window(), layout_menu_item(ui, QStringLiteral("Edit mode")));
    REQUIRE(layout->editMode());

    // Dropped on the upper half of the Library: above it, in the left column.
    const QPoint upper_library =
        library->mapToScene(QPointF(library->width() / 2, library->height() / 4)).toPoint();
    drag(ui.window(), title_of(ui, QStringLiteral("outputs"), title), upper_library);
    CHECK(layout->state().describe() == "row(column(service,outputs,library),controller,column(mixer,timers:hidden))");
    CHECK(layout->collapsed().isEmpty());
    CHECK(outputs->x() == 0);
    ui.check_no_warnings();
}

TEST_CASE("In Edit Mode a panel goes under the Controller, or beside another panel",
          "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);
    layout->setEditMode(true);
    QTest::qWait(20);
    QQuickItem* mixer = dock_panel(ui, QStringLiteral("mixer"));
    QQuickItem* library = dock_panel(ui, QStringLiteral("library"));
    QQuickItem* service = dock_panel(ui, QStringLiteral("service"));
    auto* controller = qobject_cast<QQuickItem*>(ui.find_component("ControllerColumn"));
    REQUIRE(controller != nullptr);

    // Dropped low over the Controller: under it, as wide as it.
    const QPoint low = controller->mapToScene(QPointF(controller->width() / 2,
                                                      controller->height() * 0.9))
                           .toPoint();
    drag(ui.window(), title_of(ui, QStringLiteral("mixer"), QStringLiteral("Audio Mixer")), low);
    CHECK(layout->state().describe()
          == "row(column(service,library),column(controller,mixer),column(outputs,timers:hidden))");
    CHECK(mixer->x() == controller->x());
    CHECK(mixer->width() == controller->width());
    CHECK(mixer->y() == controller->height() + 1);

    // Dropped at the Library's right: the two side by side under the Service.
    const QPoint right_of_library =
        library->mapToScene(QPointF(library->width() * 0.9, library->height() / 2)).toPoint();
    drag(ui.window(), title_of(ui, QStringLiteral("mixer"), QStringLiteral("Audio Mixer")),
         right_of_library);
    CHECK(layout->state().describe()
          == "row(column(service,row(library,mixer)),controller,column(outputs,timers:hidden))");
    CHECK(mixer->y() == library->y());
    CHECK(mixer->x() == library->x() + library->width() + 1);
    CHECK(mixer->x() + mixer->width() == service->width());

    // Collapsed beside the Library, it stands on end; the Library widens.
    const qreal library_w = library->width();
    click(ui.window(), title_of(ui, QStringLiteral("mixer"), QStringLiteral("Audio Mixer")));
    CHECK(layout->collapsed() == QStringList{QStringLiteral("mixer")});
    CHECK(mixer->width() == title_bar(mixer)->height());
    CHECK(mixer->height() == library->height());
    CHECK(library->width() > library_w);
    // Its turned title still opens it.
    click(ui.window(), title_of(ui, QStringLiteral("mixer"), QStringLiteral("Audio Mixer")));
    CHECK(layout->collapsed().isEmpty());
    ui.check_no_warnings();
}

TEST_CASE("A panel being moved shows a line along the edge it would land on", "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);
    layout->setEditMode(true);
    QTest::qWait(20);
    auto* area = qobject_cast<QQuickItem*>(ui.find_component("DockArea"));
    REQUIRE(area != nullptr);
    QQuickItem* mixer = dock_panel(ui, QStringLiteral("mixer"));
    QQuickItem* library = dock_panel(ui, QStringLiteral("library"));
    auto* controller = qobject_cast<QQuickItem*>(ui.find_component("ControllerColumn"));
    REQUIRE(controller != nullptr);

    QPoint at = title_of(ui, QStringLiteral("mixer"), QStringLiteral("Audio Mixer"));
    QTest::mousePress(ui.window(), Qt::LeftButton, {}, at);
    const auto move_to = [&](QPoint to) {
        for (int i = 1; i <= 4; ++i) {
            QTest::mouseMove(ui.window(), at + (to - at) * i / 4);
            QTest::qWait(10);
        }
        at = to;
        return area->property("dropTarget").value<QJSValue>();
    };

    // High over the Library: a thin line over its top, as wide as it, less
    // a little at each end.
    QJSValue drop = move_to(library->mapToScene(QPointF(library->width() / 2,
                                                        library->height() / 5)).toPoint());
    CHECK(drop.property("target").toString() == QStringLiteral("library"));
    CHECK(drop.property("edge").toString() == QStringLiteral("top"));
    QJSValue line = drop.property("line");
    CHECK(line.property("height").toInt() == 3);
    CHECK(line.property("width").toInt() == static_cast<int>(library->width()) - 12);
    CHECK(line.property("y").toInt() == static_cast<int>(library->y()) - 2);

    // Near the Controller's left: a thin line down its left side.
    drop = move_to(controller->mapToScene(QPointF(controller->width() / 10,
                                                  controller->height() / 2)).toPoint());
    CHECK(drop.property("target").toString() == QStringLiteral("controller"));
    CHECK(drop.property("edge").toString() == QStringLiteral("left"));
    line = drop.property("line");
    CHECK(line.property("width").toInt() == 3);
    CHECK(line.property("height").toInt() == static_cast<int>(controller->height()) - 12);
    CHECK(line.property("x").toInt() == static_cast<int>(controller->x()) - 2);

    // At the bottom of the whole area: a line along all of it.
    drop = move_to(area->mapToScene(QPointF(area->width() / 2, area->height() - 5)).toPoint());
    CHECK(drop.property("target").toString().isEmpty());
    CHECK(drop.property("edge").toString() == QStringLiteral("bottom"));
    line = drop.property("line");
    CHECK(line.property("height").toInt() == 3);
    CHECK(line.property("width").toInt() == static_cast<int>(area->width()) - 12);

    // Over the panel moving, nothing; let go there and it stays, and open.
    move_to(centre_of(mixer));
    // Read as it is: null does not come through QJSValue as null.
    CHECK(area->property("dropTarget").isNull());
    QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, at);
    QTest::qWait(20);
    CHECK(layout->state() == DockState::defaults());
    CHECK(layout->collapsed().isEmpty());
    ui.check_no_warnings();
}

TEST_CASE("In Edit Mode a title bar moved a little is clicked, and a drag taken away moves nothing",
          "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    seventhslide::test::laid_out(ui.window());
    DockLayout* layout = ui.dock_layout();
    REQUIRE(layout != nullptr);
    layout->setEditMode(true);
    auto* area = qobject_cast<QQuickItem*>(ui.find_component("DockArea"));
    REQUIRE(area != nullptr);
    const auto held = [area] { return area->property("dragId").toString(); };
    const auto bars = visible_items_of(title_bar(dock_panel(ui, QStringLiteral("service"))), "QQuickMouseArea");
    REQUIRE(bars.size() == 1);
    const auto pointer = [&bars] { return bars.front()->cursor().shape(); };
    const QStringList closed{QStringLiteral("service")};
    const QPoint at = title_of(ui, QStringLiteral("service"), QStringLiteral("Service"));
    const auto press = [&] { QTest::mousePress(ui.window(), Qt::LeftButton, {}, at); };
    const auto move = [&](QPoint to) { QTest::mouseMove(ui.window(), to); };
    const auto release = [&](QPoint to) { QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, to); };

    // Six pixels are a click still: the panel collapses, and opens by the next.
    for (const QStringList& collapsed : {closed, QStringList()}) {
        press();
        move(at + QPoint(6, 0));
        CHECK(held().isEmpty());
        release(at + QPoint(6, 0));
        CHECK(layout->collapsed() == collapsed);
    }
    // Two quick clicks are two.
    const QSignalSpy places(layout, &DockLayout::placesChanged);
    QTest::mouseDClick(ui.window(), Qt::LeftButton, {}, at);
    CHECK(places.count() == 2);
    CHECK(layout->collapsed().isEmpty());

    // Seven are a drag. Let go over the panel itself, it stays, open.
    press();
    move(at + QPoint(7, 0));
    CHECK(held() == QStringLiteral("service"));
    CHECK(pointer() == Qt::ClosedHandCursor);
    release(at + QPoint(7, 0));
    CHECK(held().isEmpty());
    CHECK(pointer() == Qt::OpenHandCursor);
    CHECK(places.count() == 2);

    // Held over another panel, the drag ends when the other button goes down
    // or the mouse is taken away: nothing moves, and the bar can be clicked.
    const QPoint mixer = centre_of(dock_panel(ui, QStringLiteral("mixer")));
    for (const bool other_button : {true, false}) {
        INFO("the other button: " << other_button);
        press();
        move(at + QPoint(7, 0));
        move(mixer);
        REQUIRE_FALSE(area->property("dropTarget").isNull());
        if (other_button) {
            QTest::mousePress(ui.window(), Qt::RightButton, {}, mixer);
            QTest::mouseRelease(ui.window(), Qt::RightButton, {}, mixer);
        } else {
            REQUIRE(ui.window()->mouseGrabberItem() == bars.front());
            bars.front()->ungrabMouse();
        }
        CHECK(held().isEmpty());
        CHECK(pointer() == Qt::OpenHandCursor);
        release(mixer);
        CHECK(layout->state() == DockState::defaults());
    }
    press();
    release(at);
    CHECK(layout->collapsed() == closed);
    ui.check_no_warnings();
}

TEST_CASE("The bottom bar opens Libraries & Profiles and Settings", "[ui][dock]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    QObject* settings = ui.find_component("AppSettingsDialog");
    auto* bar = qobject_cast<QQuickItem*>(ui.find_component("AppBar"));
    REQUIRE(bar != nullptr);

    // The library button names the library and its profile.
    const QString library = facade.libraries()->activeLibraryName();
    REQUIRE_FALSE(library.isEmpty());
    QQuickItem* name = visible_text_under(bar, library);
    REQUIRE(name != nullptr);
    click(ui.window(), centre_of(name));
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("tab").toString() == QStringLiteral("library"));
    REQUIRE(QMetaObject::invokeMethod(settings, "close"));

    QQuickItem* gear = visible_text_under(bar, QStringLiteral("Settings"));
    REQUIRE(gear != nullptr);
    click(ui.window(), centre_of(gear));
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("tab").toString() == QStringLiteral("general"));
    ui.check_no_warnings();
}
