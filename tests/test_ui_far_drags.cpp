// A row dragged while its list scrolls far from it keeps its drag: the list
// keeps the row while it is held, so the drop lands where it is let go, and
// lets it go after. A held row its model drops ends its drag. A row dragged
// out of its panel shows its ghost over the panels it crosses. An entry a drag
// would land beside shows a line on that side.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "facade_all.hpp"
#include "facade_helpers.hpp"
#include "library_models.hpp"
#include "memory_show_setup.hpp"
#include "operator_ui.hpp"
#include "pixel_compare.hpp"
#include "row_signals.hpp"
#include "rundown_adds.hpp"
#include "test_wait.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/theme/theme_library.hpp>

#include <QAbstractItemModel>
#include <QQuickItem>
#include <QRectF>
#include <QTest>
#include <QVariant>

#include <memory>
#include <string>
#include <vector>

using namespace seventhslide::test::rundown_adds;

using seventhslide::test::DiskFacade;
using seventhslide::test::InOwnFolder;
using seventhslide::test::browser_of;
using seventhslide::test::call;
using seventhslide::test::cell;
using seventhslide::test::centre_of;
using seventhslide::test::insert_song;
using seventhslide::test::laid_out;
using seventhslide::test::list_view_of;
using seventhslide::test::made_row;
using seventhslide::test::move_in_steps;
using seventhslide::test::need;
using seventhslide::test::OperatorUi;
using seventhslide::test::need_qml_object;
using seventhslide::test::row_of;
using seventhslide::test::rundown_row;
using seventhslide::test::wait_until;
using namespace seventhslide::test::ui;

namespace {

/// Adds ``count`` pictures to the Images library, named img000.png, img001.png...
void add_pictures(seventhslide::app::SessionFacade& facade, int count)
{
    for (int i = 0; i < count; ++i) {
        const auto name = QStringLiteral("img%1.png").arg(i, 3, 10, QLatin1Char('0')).toStdString();
        seventhslide::test::save_picture(facade.media_root() / "images" / name, {32, 18}, Qt::darkCyan);
        facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, name, name);
    }
}

/// Press at ``from`` in ``view`` and move up past a drag's threshold (in time
/// too: the library's drags wait a moment). The press leaves the view where
/// it was.
void lift(QQuickItem* view, QPoint from)
{
    QQuickWindow* w = view->window();
    const qreal y = view->property("contentY").toReal();
    QTest::mousePress(w, Qt::LeftButton, {}, from);
    QTest::qWait(150);
    CHECK(view->property("contentY").toReal() == y);
    move_in_steps(w, from, from - QPoint(0, 40));
}

/// Scroll ``view`` back to its start, as a drag held at its top edge would,
/// far past the rows it keeps made: the one before row ``held`` is gone, and
/// ``held`` is kept as the view's current row.
void scroll_away(QQuickItem* view, int held)
{
    REQUIRE(QMetaObject::invokeMethod(view, "positionViewAtBeginning"));
    laid_out(view->window());
    CHECK(made_row(view, held - 1) == nullptr);
    CHECK(view->property("currentIndex").toInt() == held);
    CHECK(view->property("currentItem").value<QQuickItem*>() != nullptr);
}

/// Move from where lift left the pointer (above ``from``) to ``to`` and let
/// go there.
void drop(QQuickItem* view, QPoint from, QPoint to)
{
    QQuickWindow* w = view->window();
    move_in_steps(w, from - QPoint(0, 40), to);
    QTest::mouseRelease(w, Qt::LeftButton, {}, to);
    QTest::qWait(30);
}

/// Whether the ghost of ``list``'s drag shows under ``pointer``.
bool ghost_under(const QQuickItem* list, QPoint pointer)
{
    const auto* reorder = list->property("reorder").value<QObject*>();
    REQUIRE(reorder != nullptr);
    const auto* ghost = reorder->property("ghost").value<QQuickItem*>();
    REQUIRE(ghost != nullptr);
    return ghost->isVisible() && ghost->contains(ghost->mapFromScene(pointer));
}

/// A point near the top of ``row``: a drop there lands before it.
QPoint top_of(QQuickItem* row)
{
    return seventhslide::test::point_in(row, [](QSizeF size) { return QPointF(size.width() / 2, 4); });
}

}  // namespace

TEST_CASE("A media browser entry dragged far from where it was still drops", "[ui][drag]")
{
    const QString mode = GENERATE(QStringLiteral("list"), QStringLiteral("icons"));
    CAPTURE(mode.toStdString());
    const bool icons = mode == QStringLiteral("icons");
    InOwnFolder<DiskFacade> facade;
    constexpr int count = 300;
    add_pictures(facade, count);
    const auto folder = facade.media_repo()
                            ->folders(seventhslide::db::MediaKind::Image)
                            .create("Backgrounds");
    REQUIRE(folder > 0);
    facade.refresh_library();
    facade.media()->setMediaViewMode(mode);
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list = list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    REQUIRE(list->inherits(icons ? "QQuickGridView" : "QQuickListView"));
    // The folder, then the files.
    REQUIRE(list->property("count").toInt() == count + 1);
    if (icons) {
        // The icon view makes the tiles it shows, not one per file.
        const auto tiles = seventhslide::test::visible_qml_items_of(list, "MediaBrowserTile").size();
        CAPTURE(tiles);
        CHECK(tiles > 0);
        CHECK(tiles < count / 3);
    }

    // The last file, dragged from the end of the list onto the folder at the
    // top, goes into it.
    REQUIRE(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
    laid_out(ui.window());
    REQUIRE(list->property("contentY").toReal() > list->height() + 400);
    const QPoint from = centre_of(row_of(list, count));
    lift(list, from);
    REQUIRE(browser->property("dragging").toBool());
    scroll_away(list, count);
    CHECK(browser->property("dragging").toBool());
    drop(list, from, centre_of(row_of(list, 0)));
    const auto moved = facade.media_repo()->list_folder_tree_filenames(
        seventhslide::db::MediaKind::Image, folder);
    CHECK(moved == std::vector<std::string>{"img299.png"});
    CHECK(list->property("currentIndex").toInt() == -1);

    if (icons) {
        // Back from the list view, no tile is held.
        facade.media()->setMediaViewMode(QStringLiteral("list"));
        laid_out(ui.window());
        facade.media()->setMediaViewMode(mode);
        laid_out(ui.window());
        // The folder, and the files but the one moved into it.
        REQUIRE(list->property("count").toInt() == count);
        CHECK(list->property("currentIndex").toInt() == -1);
    }
}

TEST_CASE("A media browser's entry shows a line where a drag beside it would land", "[ui][drag]")
{
    const QString mode = GENERATE(QStringLiteral("list"), QStringLiteral("icons"));
    CAPTURE(mode.toStdString());
    InOwnFolder<DiskFacade> facade;
    auto images = facade.media_repo()->folders(seventhslide::db::MediaKind::Image);
    const auto first = images.create("Backgrounds");
    REQUIRE(images.create("Notices") > 0);
    facade.refresh_library();
    facade.media()->setMediaViewMode(mode);
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list = list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    QQuickItem* entry = row_of(list, 0);
    const auto* line = need(entry->findChild<QQuickItem*>(QStringLiteral("mediaDropLine")));
    const auto* beside = need(row_of(list, 1)->findChild<QQuickItem*>(QStringLiteral("mediaDropLine")));
    CHECK_FALSE(line->isVisible());

    const QString key = QStringLiteral("folder:%1:").arg(first);
    call(browser, "setDrop", QVariant(), key + QStringLiteral("before"));
    CHECK(line->isVisible());
    CHECK(line->mapRectToItem(entry, line->boundingRect()) == QRectF(0, 0, entry->width(), 2));
    CHECK_FALSE(beside->isVisible());
    call(browser, "setDrop", QVariant(), key + QStringLiteral("after"));
    CHECK(line->isVisible());
    CHECK(line->mapRectToItem(entry, line->boundingRect())
          == QRectF(0, entry->height() - 2, entry->width(), 2));
    // Into the folder: no line.
    call(browser, "setDrop", qint64{first}, QString());
    CHECK_FALSE(line->isVisible());
}

TEST_CASE("A media row dragged out of the Library shows its ghost over the panels it crosses",
          "[ui][drag]")
{
    InOwnFolder<DiskFacade> facade;
    add_pictures(facade, 3);
    facade.refresh_library();
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list = list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    REQUIRE(list->property("count").toInt() == 3);
    auto* controller = need(qobject_cast<QQuickItem*>(ui.find_component("ControllerColumn")));

    QQuickWindow* w = list->window();
    const QPoint from = centre_of(row_of(list, 2));
    lift(list, from);
    REQUIRE(browser->property("dragging").toBool());
    // Out of the Library panel, which clips what is in it, over the Controller.
    const QPoint to = centre_of(controller);
    move_in_steps(w, from - QPoint(0, 40), to);
    REQUIRE(browser->property("dragging").toBool());
    QQuickItem* ghost = nullptr;
    for (QQuickItem* item : w->contentItem()->childItems()) {
        if (seventhslide::test::is_qml_type(item, "DragGhost") && item->isVisible()) {
            ghost = item;
        }
    }
    REQUIRE(ghost != nullptr);
    CHECK_FALSE(ghost->property("label").toString().isEmpty());
    const QRectF shown = ghost->mapRectToScene(QRectF(QPointF(0, 0), ghost->size()));
    INFO("ghost at " << shown.x() << "," << shown.y() << " " << shown.width() << "x" << shown.height());
    CHECK(shown.contains(QPointF(to)));

    QTest::mouseRelease(w, Qt::LeftButton, {}, to);
    CHECK_FALSE(browser->property("dragging").toBool());
    CHECK_FALSE(ghost->isVisible());
}

TEST_CASE("Several media rows dragged over the service say how many they are", "[ui][drag]")
{
    InOwnFolder<BuiltFacade> facade;
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list = list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    QObject* service = ui.find_component("ServicePanel");
    auto* rundown = facade.library_show().rundown();
    QQuickItem* rows = list_view_of(service, rundown->items());

    QQuickWindow* w = ui.window();
    seventhslide::test::click(w, centre_of(row_of(list, 1)));
    seventhslide::test::click(w, centre_of(row_of(list, 2)), k_ctrl);
    const QPoint from = centre_of(row_of(list, 2));
    lift(list, from);
    REQUIRE(browser->property("dragging").toBool());
    const QPoint to = centre_of(row_of(rows, 1));
    move_in_steps(w, from - QPoint(0, 40), to);
    REQUIRE(service->property("libAddDragActive").toBool());
    CHECK(service->property("libAddLabel").toString() == QStringLiteral("2 items"));

    const int before = rundown->items()->rowCount();
    QTest::mouseRelease(w, Qt::LeftButton, {}, to);
    CHECK(rundown->items()->rowCount() == before + 2);
}

TEST_CASE("A media entry held at the edge of its view scrolls it, and lands where the marker went",
          "[ui][drag]")
{
    const QString mode = GENERATE(QStringLiteral("list"), QStringLiteral("icons"));
    CAPTURE(mode.toStdString());
    InOwnFolder<DiskFacade> facade;
    auto images = facade.media_repo()->folders(seventhslide::db::MediaKind::Image);
    for (int i = 0; i < 40; ++i) {
        REQUIRE(images.create(QStringLiteral("Folder %1").arg(i, 2, 10, QLatin1Char('0')).toStdString()) > 0);
    }
    facade.refresh_library();
    facade.media()->setMediaViewMode(mode);
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    auto* model = facade.media()->browser(seventhslide::db::MediaKind::Image);
    QQuickItem* list = list_view_of(browser, model);
    REQUIRE(list->property("count").toInt() == 40);
    const auto top = [&] { return list->property("contentY").toReal(); };
    const auto below = [&] { return list->property("contentHeight").toReal() - list->height() - top(); };
    REQUIRE(below() > 400);
    const auto id_at = [&](int row) {
        return cell(*model, row, seventhslide::app::MediaBrowserModel::IdRole).toLongLong();
    };
    const auto marker = [&] { return browser->property("dropInsertKey").toString(); };

    QQuickWindow* w = list->window();
    const QPoint from = centre_of(row_of(list, 0));
    const qint64 moved = id_at(0);
    lift(list, from);
    REQUIRE(browser->property("dragging").toBool());

    // Held near the foot, the pointer still: down to the last entry, whose
    // foot is then under it.
    const auto near_edge = [&](qreal y) { return list->mapToScene(QPointF(30, y)).toPoint(); };
    QTest::mouseMove(w, near_edge(list->height() - 8));
    REQUIRE(wait_until([&] { return below() < 1; }));
    int last = -1;
    REQUIRE(QMetaObject::invokeMethod(list, "indexAt", Q_RETURN_ARG(int, last), Q_ARG(qreal, 30.0),
                                      Q_ARG(qreal, top() + list->height() - 8)));
    REQUIRE(last > 20);
    CHECK(marker() == QStringLiteral("folder:%1:after").arg(id_at(last)));

    // And near the head: back up to the first, which it is itself.
    const qint64 first = id_at(1);
    QTest::mouseMove(w, near_edge(4));
    REQUIRE(wait_until([&] { return top() < 1; }));
    CHECK(marker() == QStringLiteral("folder:%1:before").arg(moved));
    // Let go at the foot, it lands after the last.
    QTest::mouseMove(w, near_edge(list->height() - 8));
    REQUIRE(wait_until([&] { return below() < 1; }));
    const qint64 beside = id_at(last);
    QTest::mouseRelease(w, Qt::LeftButton, {}, near_edge(list->height() - 8));
    CHECK_FALSE(browser->property("dragging").toBool());
    REQUIRE(id_at(0) == first);
    CHECK(id_at(last - 1) == beside);
    CHECK(id_at(last) == moved);
}

TEST_CASE("A media entry let go goes into the folder that is lit, whatever slid under the pointer",
          "[ui][drag]")
{
    const QString mode = GENERATE(QStringLiteral("list"), QStringLiteral("icons"));
    CAPTURE(mode.toStdString());
    InOwnFolder<DiskFacade> facade;
    constexpr auto kind = seventhslide::db::MediaKind::Image;
    auto images = facade.media_repo()->folders(kind);
    const auto gone = images.create("Gone");
    const auto lit = images.create("Lit");
    const auto under = images.create("Under");
    REQUIRE(under > 0);
    facade.media_repo()->upsert_file(kind, "a.png", "a.png");
    facade.refresh_library();
    facade.media()->setMediaViewMode(mode);
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list = list_view_of(browser, facade.media()->browser(kind));
    REQUIRE(list->property("count").toInt() == 4);

    const QPoint to = centre_of(row_of(list, 1));
    lift(list, centre_of(row_of(list, 3)));
    REQUIRE(browser->property("dragging").toBool());
    QTest::mouseMove(ui.window(), to);
    REQUIRE(browser->property("dropHighlightId").toLongLong() == lit);

    // The folder before it goes: the next one is under the pointer, which is still.
    CHECK(facade.media()->library(seventhslide::app::MediaKindQml::Image)
              ->deleteItems({}, QVariantList{qint64{gone}}).isEmpty());
    laid_out(ui.window());
    REQUIRE(list->property("count").toInt() == 3);
    const QQuickItem* slid = row_of(list, 1);
    REQUIRE(slid->contains(slid->mapFromScene(to)));
    CHECK(browser->property("dropHighlightId").toLongLong() == lit);

    QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, to);
    CHECK(facade.media_repo()->list_folder_tree_filenames(kind, lit) == std::vector<std::string>{"a.png"});
    CHECK(facade.media_repo()->list_folder_tree_filenames(kind, under).empty());
}

TEST_CASE("Media held just outside its view is over no entry there, and lands nowhere", "[ui][drag]")
{
    const QString mode = GENERATE(QStringLiteral("list"), QStringLiteral("icons"));
    const bool above = GENERATE(true, false);
    CAPTURE(mode.toStdString(), above);
    InOwnFolder<DiskFacade> facade;
    constexpr auto kind = seventhslide::db::MediaKind::Image;
    auto images = facade.media_repo()->folders(kind);
    for (int i = 0; i < 60; ++i) {
        REQUIRE(images.create(QStringLiteral("Folder %1").arg(i, 2, 10, QLatin1Char('0')).toStdString()) > 0);
    }
    facade.refresh_library();
    facade.media()->setMediaViewMode(mode);
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    auto* model = facade.media()->browser(kind);
    QQuickItem* list = list_view_of(browser, model);
    REQUIRE(list->property("count").toInt() == 60);
    const auto top = [&] { return list->property("contentY").toReal(); };
    const auto entries = [&] {
        return seventhslide::test::role_values<std::vector<qint64>>(
            *model, seventhslide::app::MediaBrowserModel::IdRole);
    };
    const auto listed = entries();
    // The entry made at ``y`` of the view, in it or not; null for none.
    const auto entry_at = [&](qreal y) {
        QQuickItem* entry = nullptr;
        REQUIRE(QMetaObject::invokeMethod(list, "itemAt", Q_RETURN_ARG(QQuickItem*, entry),
                                          Q_ARG(qreal, 30.0), Q_ARG(qreal, top() + y)));
        return entry != nullptr && entry->contains(entry->mapFromItem(list, QPointF(30, y))) ? entry
                                                                                             : nullptr;
    };

    // Scrolled, the view keeps entries made out of its sight on both sides: one
    // is past where a drag still scrolls (8 px off the edge).
    list->setProperty("contentY", 300);
    laid_out(ui.window());
    qreal outside = 0;
    REQUIRE(wait_until([&] {
        for (int off = 12; off < 60; ++off) {
            outside = above ? -off : list->height() + off;
            if (entry_at(outside) != nullptr) {
                return true;
            }
        }
        return false;
    }));
    qreal inside = list->height() / 2;
    while (entry_at(inside) == nullptr) {
        ++inside;
    }

    QQuickWindow* w = list->window();
    const QPoint from = list->mapToScene(QPointF(30, inside)).toPoint();
    const QPoint to = list->mapToScene(QPointF(30, outside)).toPoint();
    QTest::mousePress(w, Qt::LeftButton, {}, from);
    QTest::mouseMove(w, from - QPoint(0, 40));
    REQUIRE(browser->property("dragging").toBool());
    QTest::mouseMove(w, to);
    CHECK(browser->property("dropHighlightId").isNull());
    CHECK(browser->property("dropInsertKey").toString().isEmpty());
    QTest::mouseRelease(w, Qt::LeftButton, {}, to);
    CHECK_FALSE(browser->property("dragging").toBool());
    CHECK(entries() == listed);

    // Back in the view, over another entry, that takes the drop.
    const QPoint again = centre_of(entry_at(inside));
    qreal other = inside;
    while (entry_at(other) == nullptr || entry_at(other) == entry_at(inside)) {
        --other;
    }
    QTest::mousePress(w, Qt::LeftButton, {}, again);
    QTest::mouseMove(w, again - QPoint(0, 40));
    QTest::mouseMove(w, to);
    QTest::mouseMove(w, centre_of(entry_at(other)));
    CHECK((!browser->property("dropHighlightId").isNull()
           || !browser->property("dropInsertKey").toString().isEmpty()));
    QTest::mouseMove(w, to);
    QTest::mouseRelease(w, Qt::LeftButton, {}, to);
}

TEST_CASE("A rundown row dragged far from where it was still lands", "[ui][drag]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    auto* rundown = facade.library_show().rundown();
    for (int i = 0; i < 200; ++i) {
        REQUIRE(rundown->addDivider(QStringLiteral("Part %1").arg(i)));
    }
    REQUIRE(add_song(*rundown, lib.songs[1]));
    OperatorUi ui(facade);
    QObject* column = ui.find_component("ServicePanel");
    QTest::qWait(50);
    QQuickItem* list = list_view_of(column, rundown->items());
    const int count = rundown->items()->rowCount();
    REQUIRE(list->property("count").toInt() == count);
    const auto id_at = [&facade](int row) {
        return rundown_row(facade, row, seventhslide::app::ServiceItemModel::ItemIdRole).toLongLong();
    };
    const qint64 last = id_at(count - 1);
    // A click holds its row only while pressed.
    seventhslide::test::click(ui.window(), centre_of(row_of(list, 0)));
    CHECK(list->property("currentIndex").toInt() == -1);
    REQUIRE(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
    const QPoint from = centre_of(row_of(list, count - 1));
    lift(list, from);
    REQUIRE(list->property("dragActive").toBool());
    CHECK(ghost_under(list, from - QPoint(0, 40)));
    scroll_away(list, count - 1);

    SECTION("dropped before the first row, it lands there")
    {
        CHECK(list->property("dragActive").toBool());
        drop(list, from, top_of(row_of(list, 0)));
        CHECK(id_at(0) == last);
        CHECK(rundown->items()->rowCount() == count);
    }
    SECTION("its mouse taken away, it drops nothing")
    {
        QQuickItem* grabber = need(ui.window()->mouseGrabberItem());
        grabber->ungrabMouse();
        CHECK(seventhslide::test::wait_until([&] { return !list->property("dragActive").toBool(); }, 5000));
        QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, top_of(row_of(list, 0)));
        QTest::qWait(30);
        CHECK(id_at(count - 1) == last);
    }
    SECTION("taken out of the service, it ends the drag")
    {
        REQUIRE(rundown->removeItems({QVariant::fromValue(last)}).isEmpty());
        // The drag ends once the list has taken the row out.
        CHECK(seventhslide::test::wait_until(
            [&] { return !list->property("dragActive").toBool() && list->property("interactive").toBool(); },
            5000));
        QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, top_of(row_of(list, 0)));
        QTest::qWait(30);
        CHECK(rundown->items()->rowCount() == count - 1);
        CHECK(id_at(0) == lib.items[0]);
    }
    CHECK(list->property("currentIndex").toInt() == -1);
}

TEST_CASE("A rundown row held while others come and go is the row that moves, to where the line shows",
          "[ui][drag]")
{
    InOwnFolder<BuiltFacade> facade;
    const auto& it = facade.lib.items;
    REQUIRE(it.size() == 4);
    auto* rundown = facade.library_show().rundown();
    OperatorUi ui(facade);
    QObject* service = ui.find_component("ServicePanel");
    QQuickItem* list = list_view_of(service, rundown->items());
    QQuickWindow* w = ui.window();
    const auto order = [&] {
        return seventhslide::test::role_values<std::vector<qint64>>(
            *rundown->items(), seventhslide::app::ServiceItemModel::ItemIdRole);
    };
    const auto line_slot = [&] {
        return list->property("reorder").value<QObject*>()->property("insertBefore").toInt();
    };
    // The row the drop line is drawn before, by its item.
    const auto line_before = [&] {
        const int slot = line_slot();
        const auto ids = order();
        return slot >= 0 && slot < static_cast<int>(ids.size()) ? ids[static_cast<std::size_t>(slot)] : -1;
    };
    // Row ``row`` picked up and held at the top of row ``at``.
    const auto hold = [&](int row, int at) {
        const QPoint from = centre_of(row_of(list, row));
        const QPoint to = top_of(row_of(list, at));
        QTest::mousePress(w, Qt::LeftButton, {}, from);
        QTest::mouseMove(w, to);
        REQUIRE(list->property("dragActive").toBool());
        REQUIRE(line_before() == it[static_cast<std::size_t>(at)]);
        return to;
    };
    const auto let_go = [&](QPoint at) {
        QTest::mouseRelease(w, Qt::LeftButton, {}, at);
        CHECK_FALSE(list->property("dragActive").toBool());
    };
    // As another computer adds a row at the top.
    const auto add_above = [&] {
        REQUIRE(add_song(*rundown, facade.lib.songs[0], 0));
        return order().front();
    };
    const auto remove = [&](qint64 item) {
        REQUIRE(rundown->removeItems({QVariant::fromValue(item)}).isEmpty());
    };

    const auto select_last_two = [&] {
        call(service->property("itemSelection").value<QObject*>(), "set",
             QVariant(QVariantList{it[2], it[3]}), QVariant(), QVariant());
        REQUIRE(service->property("itemSelectionCount").toInt() == 2);
    };

    SECTION("a row comes in above it")
    {
        const QPoint at = hold(3, 1);
        const auto added = add_above();
        laid_out(w);
        CHECK(line_before() == it[1]);
        let_go(at);
        CHECK(order() == std::vector{added, it[0], it[3], it[1], it[2]});
    }
    SECTION("a row above it goes")
    {
        const QPoint at = hold(3, 2);
        remove(it[0]);
        laid_out(w);
        CHECK(line_before() == it[2]);
        let_go(at);
        CHECK(order() == std::vector{it[1], it[3], it[2]});
    }
    SECTION("the row the line is before goes: the line is before the next")
    {
        const QPoint at = hold(3, 1);
        remove(it[1]);
        CHECK(line_before() == it[2]);
        let_go(at);
        CHECK(order() == std::vector{it[0], it[3], it[2]});
    }
    SECTION("held past the last row, it lands after the last there is")
    {
        const QPoint from = centre_of(row_of(list, 0));
        const QPoint to = centre_of(row_of(list, 3)) + QPoint(0, 60);
        QTest::mousePress(w, Qt::LeftButton, {}, from);
        QTest::mouseMove(w, to);
        REQUIRE(add_song(*rundown, facade.lib.songs[0]));
        const auto added = order().back();
        let_go(to);
        CHECK(order() == std::vector{it[1], it[2], it[3], added, it[0]});
    }
    SECTION("several rows selected move together")
    {
        select_last_two();
        const QPoint at = hold(3, 1);
        const auto added = add_above();
        let_go(at);
        CHECK(order() == std::vector{added, it[0], it[2], it[3], it[1]});
    }
    SECTION("the row itself goes: nothing moves")
    {
        const bool several = GENERATE(false, true);
        CAPTURE(several);
        if (several) {
            select_last_two();
        }
        const QPoint at = hold(2, 0);
        // Let go before the list has laid the change out, with its row still made.
        remove(it[2]);
        REQUIRE(list->property("dragActive").toBool());
        SECTION("let go at once") {}
        SECTION("moved on first")
        {
            QTest::mouseMove(w, at + QPoint(1, 0));
            CHECK(line_before() == -1);
        }
        let_go(at);
        CHECK(order() == std::vector{it[0], it[1], it[3]});
    }
    SECTION("an item from the Library lands under the pointer among other rows altogether")
    {
        const QPoint at = top_of(row_of(list, 3));
        const auto scene = QVariant::fromValue(w->contentItem());
        const auto payload = payload_of("songs", "songIds", {facade.lib.songs[1]});
        REQUIRE(call(service, "beginLibAddDrag", payload, QStringLiteral("Bravo"), 0, 0, true).toBool());
        call(service, "updateLibAddDragFrom", scene, at.x(), at.y());
        REQUIRE(line_before() == it[3]);
        // As another service opened: the list has nothing of the one before.
        REQUIRE(rundown->removeItems({it[0], it[1], it[2], it[3]}).isEmpty());
        REQUIRE(add_song(*rundown, facade.lib.songs[0]));
        const auto added = order().front();
        CHECK(line_slot() == -1);
        CHECK(call(service, "finishLibAddDragFrom", scene, at.x(), at.y(), false).toBool());
        const auto now = order();
        REQUIRE(now.size() == 2);
        CHECK(now.front() == added);
    }
    SECTION("an item from the Library lands where the line shows")
    {
        const QPoint at = top_of(row_of(list, 2));
        const auto scene = QVariant::fromValue(w->contentItem());
        const auto payload = payload_of("songs", "songIds", {facade.lib.songs[1]});
        REQUIRE(call(service, "beginLibAddDrag", payload, QStringLiteral("Bravo"), 0, 0, true).toBool());
        call(service, "updateLibAddDragFrom", scene, at.x(), at.y());
        REQUIRE(line_before() == it[2]);
        const auto added = add_above();
        laid_out(w);
        CHECK(line_before() == it[2]);
        CHECK(call(service, "finishLibAddDragFrom", scene, at.x(), at.y(), false).toBool());
        const auto now = order();
        REQUIRE(now.size() == 6);
        CHECK(now == std::vector{added, it[0], it[1], now[3], it[2], it[3]});
        CHECK(rundown_row(facade, 3, seventhslide::app::ServiceItemModel::TitleRole).toString()
              == QStringLiteral("Bravo"));
    }
}

TEST_CASE("An output card dragged far from where it was still lands", "[ui][drag]")
{
    InOwnFolder<DiskFacade> facade;
    auto setup = std::make_unique<seventhslide::test::MemoryShowSetup>();
    constexpr int count = 16;
    for (int i = 0; i < count; ++i) {
        setup->outputs.push_back(
            seventhslide::theme::new_output("Screen " + std::to_string(i), setup->outputs));
    }
    auto& kept = *setup;
    OperatorUi ui(facade);
    auto* show = need(facade.open_show(std::move(setup)));
    QTest::qWait(50);
    QObject* panel = ui.find_component("OutputsPanel");
    QAbstractItemModel* on = show->outputsOn();
    QQuickItem* list = list_view_of(panel, on);
    REQUIRE(list->property("count").toInt() == count);
    const auto name_at = [on](int row) {
        return cell(*on, row, seventhslide::app::OutputListModel::NameRole).toString();
    };
    const QString last = name_at(count - 1);

    // The last card, dragged by its title from the end of the list to the
    // top of the first.
    REQUIRE(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
    const QPoint from = seventhslide::test::point_in(row_of(list, count - 1), QPointF(20, 12));
    lift(list, from);
    REQUIRE(list->property("dragActive").toBool());
    CHECK(ghost_under(list, from - QPoint(0, 40)));
    scroll_away(list, count - 1);
    CHECK(list->property("dragActive").toBool());
    drop(list, from, seventhslide::test::point_in(row_of(list, 0), QPointF(20, 4)));
    CHECK(QTest::qWaitFor([&] { return name_at(0) == last; }, 2000));
    CHECK(on->rowCount() == count);
    CHECK(list->property("currentIndex").toInt() == -1);

    // An order that cannot be kept is told of.
    kept.refuse = true;
    const QPoint second = seventhslide::test::point_in(row_of(list, 1), QPointF(20, 12));
    lift(list, second);
    drop(list, second, seventhslide::test::point_in(row_of(list, 0), QPointF(20, 4)));
    QObject* told = need(seventhslide::test::dialog_titled(ui.window(), QStringLiteral("That did not work")));
    CHECK(told->property("open").toBool());
    CHECK_FALSE(told->property("blurb").toString().isEmpty());
}

TEST_CASE("A rundown row held outside its list lands at the edge of what shows", "[ui][drag]")
{
    const bool above = GENERATE(true, false);
    CAPTURE(above);
    InOwnFolder<BuiltFacade> facade;
    auto* rundown = facade.library_show().rundown();
    for (int i = 0; i < 100; ++i) {
        REQUIRE(rundown->addDivider(QStringLiteral("Part %1").arg(i)));
    }
    OperatorUi ui(facade);
    QQuickItem* list = list_view_of(ui.find_component("ServicePanel"), rundown->items());
    // The list has its size before it is scrolled.
    laid_out(ui.window());
    REQUIRE(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, 50),
                                      Q_ARG(int, 1 /* ListView.Center */)));

    const QPoint from = centre_of(row_of(list, 50));
    QTest::mousePress(ui.window(), Qt::LeftButton, {}, from);
    QTest::mouseMove(ui.window(), from - QPoint(0, 40));
    REQUIRE(list->property("dragActive").toBool());
    const qreal top = list->property("contentY").toReal();
    const QPointF outside(list->width() / 2, above ? -120 : list->height() + 120);
    QTest::mouseMove(ui.window(), list->mapToScene(outside).toPoint());
    const int slot = list->property("reorder").value<QObject*>()->property("insertBefore").toInt();
    const QQuickItem* row = row_of(list, slot);
    CAPTURE(slot, row->y(), top, list->height());
    CHECK(row->y() + row->height() > top);
    CHECK(row->y() < top + list->height() + row->height());
    // Held there, it scrolls that way.
    CHECK((list->property("contentY").toReal() < top) == above);
    QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, list->mapToScene(outside).toPoint());
}

TEST_CASE("A verse dragged far from where it was in the song editor still lands", "[ui][drag]")
{
    InOwnFolder<DiskFacade> facade;
    std::string lyrics;
    constexpr int count = 60;
    for (int v = 1; v <= count; ++v) {
        lyrics += "---[Verse:" + std::to_string(v) + "]---\nWords of verse " + std::to_string(v) + "\n";
    }
    const auto id = insert_song(facade, "Many Verses", lyrics);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    call(state, "setLyricsMode", QStringLiteral("guided"));
    QTest::qWait(50);
    QObject* pane = need_qml_object(dialog, "SongVerseList");
    auto* list = need(pane->property("list").value<QQuickItem*>());
    REQUIRE(list->property("count").toInt() == count);
    const auto first_words = [state] {
        const auto verses = state->property("verses").toList();
        return verses.isEmpty() ? QString()
                                : verses.front().toMap().value(QStringLiteral("content")).toString();
    };

    // The last verse, dragged from the end of the list to the top of the
    // first.
    REQUIRE(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
    const QPoint from = centre_of(row_of(list, count - 1));
    lift(list, from);
    REQUIRE(state->property("verseDragActive").toBool());
    scroll_away(list, count - 1);
    CHECK(state->property("verseDragActive").toBool());
    drop(list, from, top_of(row_of(list, 0)));
    CHECK(first_words().contains(QStringLiteral("Words of verse 60")));
    CHECK(state->property("verses").toList().size() == count);
    CHECK(list->property("currentIndex").toInt() == -1);
}
