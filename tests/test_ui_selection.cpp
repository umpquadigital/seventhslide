// Multi-select in the operator's lists, driven with the mouse: click selects
// one row, Ctrl toggles a row, Shift selects from the anchor (Ctrl+Shift adds
// that range), pressing a selected row keeps the selection until release (so
// it can be dragged), and dragging over empty space draws a marquee.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "facade_helpers.hpp"
#include "operator_ui.hpp"
#include "facade_all.hpp"
#include "row_signals.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <QVariant>

#include <vector>

using seventhslide::test::InOwnFolder;
using seventhslide::test::browser_of;
using seventhslide::test::call;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::drag;
using seventhslide::test::laid_out;
using seventhslide::test::list_view_of;
using seventhslide::test::OperatorUi;
using seventhslide::test::need_qml_object;
using seventhslide::test::point_in;
using seventhslide::test::qml_object;
using seventhslide::test::role_values;
using seventhslide::test::row_of;
using namespace seventhslide::test::ui;


TEST_CASE("Selecting songs in the library", "[ui][selection]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(0);
    QQuickItem* list = list_view_of(panel, facade.library()->songs());
    auto* w = ui.window();
    QObject* tab = need_qml_object(panel, "SongsTab");
    const auto selected = [tab] { return id_set(tab->property("selectedSongIds")); };
    const auto current = [tab] { return tab->property("selectedSongId").toLongLong(); };
    const auto& s = lib.songs;

    click(w, centre_of(row_of(list, 0)));
    CHECK(selected() == ids({s[0]}));
    CHECK(current() == s[0]);
    CHECK(call(tab, "selectedSongTitle").toString() == QStringLiteral("Alpha"));

    click(w, centre_of(row_of(list, 2)), k_ctrl);
    CHECK(selected() == ids({s[0], s[2]}));
    CHECK(current() == s[2]);

    // Shift reaches from the anchor (the last row clicked), and leaves it there.
    click(w, centre_of(row_of(list, 3)), k_shift);
    CHECK(selected() == ids({s[2], s[3]}));
    click(w, centre_of(row_of(list, 1)), k_shift);
    CHECK(selected() == ids({s[1], s[2]}));
    CHECK(current() == s[1]);

    // Ctrl takes a selected row back out.
    click(w, centre_of(row_of(list, 1)), k_ctrl);
    CHECK(selected() == ids({s[2]}));

    // Ctrl+Shift adds the range to what is selected.
    click(w, centre_of(row_of(list, 0)));
    click(w, centre_of(row_of(list, 3)), k_ctrl);
    click(w, centre_of(row_of(list, 1)), k_ctrl | k_shift);
    CHECK(selected() == ids({s[0], s[1], s[2], s[3]}));

    // A plain click on a selected row keeps the selection while pressed (for
    // a drag) and narrows it to that row on release.
    QTest::mousePress(w, Qt::LeftButton, {}, centre_of(row_of(list, 2)));
    QTest::qWait(10);
    CHECK(selected().size() == 4);
    QTest::mouseRelease(w, Qt::LeftButton, {}, centre_of(row_of(list, 2)));
    QTest::qWait(10);
    CHECK(selected() == ids({s[2]}));

    // A marquee from empty space up into row 1 takes rows 1 to 3.
    drag(w, below_rows(list), centre_of(row_of(list, 1)));
    CHECK(selected() == ids({s[1], s[2], s[3]}));
    // With Ctrl it adds to the selection.
    click(w, centre_of(row_of(list, 0)));
    drag(w, below_rows(list), centre_of(row_of(list, 3)), k_ctrl);
    CHECK(selected() == ids({s[0], s[3]}));
}

TEST_CASE("Selecting Bible verses in the library", "[ui][selection]")
{
    InOwnFolder<BuiltFacade> facade;
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(2);
    QQuickItem* list = list_view_of(panel, facade.bibles()->bibleVerses());
    REQUIRE(list->property("count").toInt() == 5);
    auto* w = ui.window();
    const auto selected = [panel] {
        std::vector<int> out;
        for (const auto& v : qml_object(panel, "BiblesTab")->property("selectedVerses").toList()) {
            out.push_back(v.toInt());
        }
        return out;
    };

    click(w, centre_of(row_of(list, 0)));
    CHECK(selected() == std::vector{16});
    // Verses stay in reading order whatever order they were picked in.
    click(w, centre_of(row_of(list, 4)), k_ctrl);
    click(w, centre_of(row_of(list, 2)), k_ctrl);
    CHECK(selected() == std::vector{16, 18, 20});

    // Shift reaches from the anchor.
    click(w, centre_of(row_of(list, 1)));
    click(w, centre_of(row_of(list, 3)), k_shift);
    CHECK(selected() == std::vector{17, 18, 19});

    drag(w, below_rows(list), centre_of(row_of(list, 2)));
    CHECK(selected() == std::vector{18, 19, 20});
}

TEST_CASE("Selecting items in the service", "[ui][selection]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    OperatorUi ui(facade);
    QObject* column = ui.find_component("ServicePanel");
    QQuickItem* list = list_view_of(column, facade.library_show().rundown()->items());
    auto* w = ui.window();
    const auto selected = [column] { return id_set(column->property("selectedItemIds")); };
    const auto current = [column] { return column->property("selectedItemId").toLongLong(); };
    const auto& it = lib.items;

    click(w, centre_of(row_of(list, 0)));
    CHECK(selected() == ids({it[0]}));
    CHECK(column->property("selectedItemType").toString() == QStringLiteral("song"));
    click(w, centre_of(row_of(list, 2)), k_ctrl);
    CHECK(selected() == ids({it[0], it[2]}));
    CHECK(current() == it[2]);
    click(w, centre_of(row_of(list, 3)), k_shift);
    CHECK(selected() == ids({it[2], it[3]}));
    click(w, centre_of(row_of(list, 1)), k_shift);
    CHECK(selected() == ids({it[1], it[2]}));

    click(w, centre_of(row_of(list, 0)), k_ctrl | k_shift);
    CHECK(selected() == ids({it[0], it[1], it[2]}));

    QTest::mousePress(w, Qt::LeftButton, {}, centre_of(row_of(list, 1)));
    QTest::qWait(10);
    CHECK(selected().size() == 3);
    QTest::mouseRelease(w, Qt::LeftButton, {}, centre_of(row_of(list, 1)));
    QTest::qWait(10);
    CHECK(selected() == ids({it[1]}));

    drag(w, below_rows(list), centre_of(row_of(list, 2)));
    CHECK(selected() == ids({it[2], it[3]}));
}

namespace {

/// The rundown item live on the main stack.
qint64 live_item(const SessionFacade& facade)
{
    return facade.library_show().session().stacks().front().service_item.value_or(-1);
}

/// On section row ``row``: its arrow, or its title just past the arrow's edge.
QPoint on_arrow(QQuickItem* row)
{
    return point_in(row, [](QSizeF size) { return QPointF(26, size.height() - 12); });
}
QPoint on_title(QQuickItem* row)
{
    return on_arrow(row) + QPoint(4, 0);
}

/// A click, and another soon enough after it to be a double click's second.
void click_twice(QQuickWindow* window, QPoint first, QPoint second)
{
    QTest::mouseClick(window, Qt::LeftButton, {}, first, 10);
    QTest::mouseClick(window, Qt::LeftButton, {}, second);
}

}  // namespace

TEST_CASE("A section's arrow only opens and shuts it, however fast it is clicked", "[ui][selection]")
{
    InOwnFolder<BuiltFacade> facade;
    auto& show = facade.library_show();
    const auto& it = facade.lib.items;
    REQUIRE(show.rundown()->addDivider(QStringLiteral("Worship"), 3));
    REQUIRE(show.rundown()
                ->set_item_actions(*show.session().service_items()[3].item_id,
                                   {seventhslide::model::MessageAction{"Worship"}})
                .isEmpty());
    REQUIRE(show.live()->selectServiceItem(0, true));
    OperatorUi ui(facade);
    QObject* column = ui.find_component("ServicePanel");
    QQuickItem* list = list_view_of(column, show.rundown()->items());
    auto* w = ui.window();
    const auto selected = [column] { return id_set(column->property("selectedItemIds")); };
    const auto current = [column] { return column->property("selectedItemId").toLongLong(); };
    const auto shut = [list] { return row_of(list, 3)->property("sectionShut").toBool(); };

    // Picked from the last up: the current row is not the last key.
    click(w, centre_of(row_of(list, 2)));
    click(w, centre_of(row_of(list, 0)), k_shift);
    REQUIRE(current() == it[0]);
    REQUIRE(column->property("selectedItemIds").toList().last().toLongLong() == it[2]);

    click(w, on_arrow(row_of(list, 3)));
    CHECK(shut());
    QTest::mouseDClick(w, Qt::LeftButton, {}, on_arrow(row_of(list, 3)));
    CHECK(shut());
    CHECK(selected() == ids({it[0], it[1], it[2]}));
    CHECK(current() == it[0]);
    CHECK(live_item(facade) == it[0]);

    // One click of the two on the arrow, the other on the title beside it.
    const QPoint arrow = on_arrow(row_of(list, 3));
    const QPoint title = on_title(row_of(list, 3));
    click_twice(w, arrow, title);
    CHECK(live_item(facade) == it[0]);
    click_twice(w, title, arrow);
    CHECK(live_item(facade) == it[0]);
    CHECK(show.session().message().empty());

    // As far apart on the title, they run the section's actions, and what is
    // live stays.
    click_twice(w, title, title + QPoint(4, 0));
    CHECK(show.session().message() == "Worship");
    CHECK(live_item(facade) == it[0]);
}

// The list, scrolled to its end, gets shorter as its last section shuts: the
// pointer is then on another row.
TEST_CASE("A row that comes under a section's arrow as it shuts is not sent", "[ui][selection]")
{
    InOwnFolder<BuiltFacade> facade;
    auto& show = facade.library_show();
    const auto song = facade.lib.songs[0];
    for (int n = 0; n < 40; ++n) {
        REQUIRE(seventhslide::test::rundown_adds::add_song(*show.rundown(), song));
    }
    constexpr int section = 44;
    REQUIRE(show.rundown()->addDivider(QStringLiteral("Worship"), section));
    for (int n = 0; n < 4; ++n) {
        REQUIRE(seventhslide::test::rundown_adds::add_song(*show.rundown(), song));
    }
    REQUIRE(show.live()->selectServiceItem(0, true));
    const qint64 live = facade.lib.items[0];
    OperatorUi ui(facade);
    QQuickItem* list = list_view_of(ui.find_component("ServicePanel"), show.rundown()->items());
    auto* w = ui.window();
    laid_out(w);
    REQUIRE(QMetaObject::invokeMethod(list, "positionViewAtEnd"));

    const QPoint at = on_arrow(row_of(list, section));
    const auto row_there = [&] {
        laid_out(w);
        int index = -1;
        const QPointF in = list->property("contentItem").value<QQuickItem*>()->mapFromScene(at);
        REQUIRE(QMetaObject::invokeMethod(list, "indexAt", Q_RETURN_ARG(int, index),
                                          Q_ARG(double, in.x()), Q_ARG(double, in.y())));
        return index;
    };
    REQUIRE(row_there() == section);
    QTest::mouseClick(w, Qt::LeftButton, {}, at, 10);
    const int moved_in = row_there();
    QTest::mouseClick(w, Qt::LeftButton, {}, at);
    REQUIRE(moved_in > 0);
    REQUIRE(moved_in < section);
    CHECK(live_item(facade) == live);

    // A double click of its own sends it.
    QTest::mouseDClick(w, Qt::LeftButton, {}, at);
    CHECK(live_item(facade) == row_of(list, moved_in)->property("itemId").toLongLong());
}

TEST_CASE("Selecting images in the media browser", "[ui][selection]")
{
    InOwnFolder<BuiltFacade> facade;
    const auto folder = image_folder(facade, "Backgrounds", {});
    // The browser shows rows or tiles; both select alike.
    const QString mode = GENERATE(QStringLiteral("list"), QStringLiteral("icons"));
    facade.media()->setMediaViewMode(mode);
    INFO("view " << mode.toStdString());
    OperatorUi ui(facade);
    QObject* panel = ui.open_library_tab(4);
    QObject* browser = browser_of(panel, "isImage");
    QObject* model = facade.media()->browser(seventhslide::db::MediaKind::Image);
    QQuickItem* list = list_view_of(browser, model);
    // The folder, then a.png .. d.png.
    REQUIRE(list->property("count").toInt() == 5);
    // Tiles exist only for the icon view.
    const auto tiles_in = [](const auto& self, QQuickItem* item) -> int {
        int n = QByteArray(item->metaObject()->className()).startsWith("MediaBrowserTile_QMLTYPE_");
        for (QQuickItem* child : item->childItems()) {
            n += self(self, child);
        }
        return n;
    };
    auto* browser_item = seventhslide::test::need(qobject_cast<QQuickItem*>(browser));
    CHECK(tiles_in(tiles_in, browser_item) == (mode == QStringLiteral("list") ? 0 : 5));
    auto* w = ui.window();
    const auto files = [browser] {
        QStringList out = browser->property("selectedFilenames").toStringList();
        out.sort();
        return out;
    };
    const auto folders = [browser] { return id_set(browser->property("selectedFolderIds")); };

    click(w, centre_of(row_of(list, 1)));
    CHECK(files() == QStringList{"a.png"});
    CHECK(browser->property("selectedFilename").toString() == QStringLiteral("a.png"));
    click(w, centre_of(row_of(list, 0)), k_ctrl);
    CHECK(folders() == ids({folder}));
    CHECK(files() == QStringList{"a.png"});

    click(w, centre_of(row_of(list, 2)));
    click(w, centre_of(row_of(list, 4)), k_shift);
    CHECK(files() == (QStringList{"b.png", "c.png", "d.png"}));
    CHECK(folders().isEmpty());
    click(w, centre_of(row_of(list, 0)), k_shift);
    CHECK(files() == (QStringList{"a.png", "b.png"}));
    CHECK(folders() == ids({folder}));

    QTest::mousePress(w, Qt::LeftButton, {}, centre_of(row_of(list, 1)));
    QTest::qWait(10);
    CHECK(files().size() == 2);
    QTest::mouseRelease(w, Qt::LeftButton, {}, centre_of(row_of(list, 1)));
    QTest::qWait(10);
    CHECK(files() == QStringList{"a.png"});
    CHECK(folders().isEmpty());

    if (mode == QStringLiteral("list")) {
        drag(w, below_rows(list), centre_of(row_of(list, 3)));
        CHECK(files() == (QStringList{"c.png", "d.png"}));
    } else {
        // Tiles: a box from empty space to the far corner of the last tile
        // covers just that tile.
        QQuickItem* last = row_of(list, 4);
        const QPoint corner =
            last->mapToScene(QPointF(last->width() - 4, last->height() - 4)).toPoint();
        drag(w, corner + QPoint(0, 30), corner);
        CHECK(files() == QStringList{"d.png"});
    }
}

// Rows of the rundown move by dragging; a selected group moves together.
TEST_CASE("Dragging rundown rows reorders the service", "[ui][selection][drag]")
{
    InOwnFolder<BuiltFacade> facade;
    const Library& lib = facade.lib;
    OperatorUi ui(facade);
    QObject* column = ui.find_component("ServicePanel");
    QQuickItem* list = list_view_of(column, facade.library_show().rundown()->items());
    auto* w = ui.window();
    const auto order = [&facade] {
        return role_values<std::vector<qint64>>(*facade.library_show().rundown()->items(),
                                                seventhslide::app::ServiceItemModel::ItemIdRole);
    };
    // Of a row from row_of, which waits for the list's layout.
    const auto lower_half = [](QQuickItem* row) {
        return row->mapToScene(QPointF(row->width() / 2, row->height() * 0.8)).toPoint();
    };
    const auto& it = lib.items;

    drag(w, centre_of(row_of(list, 0)), lower_half(row_of(list, 2)));
    CHECK(order() == std::vector{it[1], it[2], it[0], it[3]});

    // Rows 0 and 1 (items 1 and 2) selected, dragged by row 1 to the end.
    click(w, centre_of(row_of(list, 0)));
    click(w, centre_of(row_of(list, 1)), k_ctrl);
    drag(w, centre_of(row_of(list, 1)), lower_half(row_of(list, 3)));
    CHECK(order() == std::vector{it[0], it[3], it[1], it[2]});
}
