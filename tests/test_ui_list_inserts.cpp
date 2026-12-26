// A row that comes into a library list while it is scrolled takes its place
// with no empty slot left in the list, above or below where it is scrolled. A
// row moved to another place moves there, and the list stays where it is. One
// that comes in first while the panel is folded is seen once it opens.

#include <catch2/catch_test_macros.hpp>

#include "media_library.hpp"
#include "operator_ui.hpp"
#include "facade_all.hpp"
#include "row_signals.hpp"
#include "rundown_adds.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/model/content.hpp>

#include <QAbstractItemModel>
#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QString>
#include <QTest>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

using seventhslide::test::browser_of;
using seventhslide::test::call;
using seventhslide::test::InOwnFolder;
using seventhslide::test::point_in;
using seventhslide::test::row_of;
using seventhslide::test::laid_out;
using seventhslide::test::list_view_of;
using seventhslide::test::made_row;
using seventhslide::test::OperatorUi;
using namespace seventhslide::test::ui;

namespace {

qreal top_of(QQuickItem* view)
{
    return view->property("originY").toReal();
}

qreal most_of(QQuickItem* view)
{
    return top_of(view)
           + std::max(0.0, view->property("contentHeight").toReal() - view->height());
}

void scroll_to(QQuickItem* view, qreal y)
{
    REQUIRE(view->setProperty("contentY", std::clamp(y, top_of(view), most_of(view))));
    laid_out(view->window());
}

/// The rows ``view`` has made, as "index@y", for a failure's message.
std::string made_rows(QQuickItem* view, int rows)
{
    std::ostringstream out;
    for (int i = 0; i < rows; ++i) {
        if (QQuickItem* row = made_row(view, i)) {
            out << i << '@' << row->y() << ' ';
        }
    }
    return out.str();
}

/// Each row ``view`` has made stands one spacing below the row before it,
/// and the rows made fill what the view shows.
void check_rows_close_up(QQuickItem* view, const QAbstractItemModel& model)
{
    laid_out(view->window());
    const int rows = model.rowCount();
    const qreal spacing = view->property("spacing").toReal();
    const qreal top = view->property("contentY").toReal();
    const qreal bottom = top + view->height();
    INFO("contentY " << top << ", rows made: " << made_rows(view, rows));
    QQuickItem* previous = nullptr;
    int first = -1;
    int last = -1;
    int made = 0;
    for (int i = 0; i < rows; ++i) {
        QQuickItem* row = made_row(view, i);
        if (row == nullptr) {
            continue;
        }
        if (previous != nullptr && last == i - 1) {
            INFO("row " << i);
            CHECK(std::abs(row->y() - (previous->y() + previous->height() + spacing)) < 0.5);
        }
        if (first < 0) {
            first = i;
        }
        last = i;
        previous = row;
        ++made;
    }
    // The rows made run unbroken from the first to the last.
    CHECK(made == last - first + 1);
    REQUIRE(first >= 0);
    // Nothing empty at either edge of the view, past the spacing between rows.
    QQuickItem* first_row = made_row(view, first);
    QQuickItem* last_row = made_row(view, last);
    CHECK((first == 0 || first_row->y() <= top + spacing));
    CHECK((last == rows - 1 || last_row->y() + last_row->height() >= bottom - spacing));
}

/// Scrolled down a long list a little at a time, as a wheel scrolls (so the
/// view keeps the rows just gone out of sight above made), a row comes in
/// two above the first row showing, among those rows; then the list is
/// scrolled up past it and back down. ``add(index)`` changes the list so a
/// row lands at ``index``, and it has ``grows`` more rows.
void check_insert_above_view(QQuickItem* view, const QAbstractItemModel& model,
                             const std::function<void(int)>& add, int grows = 1)
{
    laid_out(view->window());
    const int rows = model.rowCount();
    REQUIRE(rows >= 100);
    REQUIRE(view->height() > 100);
    const qreal step = 13;
    const qreal to = most_of(view) - view->height();
    for (qreal y = to - view->height() - 400; y < to; y += step) {
        scroll_to(view, y);
    }
    scroll_to(view, to);
    check_rows_close_up(view, model);

    const qreal top = view->property("contentY").toReal();
    int in_view = -1;
    for (int i = 0; i < rows && in_view < 0; ++i) {
        if (QQuickItem* row = made_row(view, i); row != nullptr && row->y() + row->height() > top) {
            in_view = i;
        }
    }
    REQUIRE(in_view >= 10);
    // The two rows the new one goes between are made, out of sight above.
    const int at = in_view - 2;
    INFO("first row in view " << in_view << ", rows made: " << made_rows(view, rows));
    REQUIRE(made_row(view, at - 1) != nullptr);
    REQUIRE(made_row(view, at) != nullptr);
    REQUIRE(made_row(view, at)->y() + made_row(view, at)->height() <= top);
    // The rows showing stay where they are.
    const QPointer<QQuickItem> showing(made_row(view, in_view));
    const qreal showing_at = showing->y() - top;
    const int buffer = view->property("cacheBuffer").toInt();

    add(at);
    laid_out(view->window());
    REQUIRE(model.rowCount() == rows + grows);
    check_rows_close_up(view, model);
    REQUIRE(showing != nullptr);
    CHECK(showing->y() - view->property("contentY").toReal() == showing_at);
    // And the rows out of sight are made again.
    CHECK(QTest::qWaitFor([&] { return view->property("cacheBuffer").toInt() == buffer; }, 2000));
    laid_out(view->window());
    check_rows_close_up(view, model);

    for (qreal y = view->property("contentY").toReal(); y > to - view->height() - 400; y -= step) {
        scroll_to(view, y);
        check_rows_close_up(view, model);
    }
    for (qreal y = view->property("contentY").toReal(); y < most_of(view); y += step * 7) {
        scroll_to(view, y);
        check_rows_close_up(view, model);
    }
    scroll_to(view, most_of(view));
    check_rows_close_up(view, model);
}

/// Row ``row``'s ``role`` (by its QML name) in ``model``.
QString row_text(const QAbstractItemModel& model, int row, const QByteArray& role)
{
    const auto roles = model.roleNames();
    const int id = roles.key(role, -1);
    REQUIRE(id >= 0);
    return seventhslide::test::cell(model, row, id).toString();
}

std::string three_digits(int n)
{
    const auto text = std::to_string(n);
    return std::string(3 - std::min<std::size_t>(3, text.size()), '0') + text;
}

}  // namespace

TEST_CASE("A file that comes into the Audio list above the rows showing leaves no gap",
          "[ui][library-tools][audio]")
{
    InOwnFolder<BuiltFacade> facade;
    const auto audio = facade.media_root() / "audio";
    std::filesystem::create_directories(audio);
    // "Track 000" .. "Track 119": row n is "Track n", and "Track n a" comes
    // after it.
    // Titled without the extension, so "Track 017" sorts before "Track 017 a".
    const auto add_file = [&](const std::string& title) {
        const auto name = title + ".mp3";
        std::ofstream(audio / name) << name;
        facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Audio, name, title);
    };
    for (int n = 0; n < 120; ++n) {
        add_file("Track " + three_digits(n));
    }
    facade.refresh_library();
    facade.media()->setMediaViewMode(QStringLiteral("list"));

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    call(panel, "selectTab", 5);
    QObject* browser = browser_of(panel, "isAudio");
    auto* model = facade.media()->browser(seventhslide::db::MediaKind::Audio);
    laid_out(ui.window());
    QQuickItem* list = list_view_of(browser, model);

    check_insert_above_view(list, *model, [&](int index) {
        const auto title = "Track " + three_digits(index - 1) + " a";
        add_file(title);
        facade.refresh_library();
        REQUIRE(row_text(*model, index, "name") == QString::fromStdString(title));
    });
}

TEST_CASE("A song that comes into the Songs list above the rows showing leaves no gap",
          "[ui][library-tools]")
{
    InOwnFolder<BuiltFacade> facade;  // Alpha, Bravo, Charlie, Delta
    std::vector<seventhslide::model::Song> songs;
    const auto add_song = [&](const std::string& title) {
        seventhslide::model::Song song{.title = title, .lyrics = "[V1]\nLine", .verse_order = "v1"};
        (void)facade.song_repo()->insert(song);
        songs.push_back(song);
    };
    // After the fixture's four: row 4 + n is "Song n", and "Song n a" comes
    // after it.
    for (int n = 0; n < 120; ++n) {
        add_song("Song " + three_digits(n));
    }
    facade.refresh_library();

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    auto* model = facade.library()->songs();
    laid_out(ui.window());
    QQuickItem* list = list_view_of(panel, model);

    SECTION("a new song")
    {
        check_insert_above_view(list, *model, [&](int index) {
            const auto title = "Song " + three_digits(index - 1 - 4) + " a";
            add_song(title);
            facade.refresh_library();
            REQUIRE(row_text(*model, index, "title") == QString::fromStdString(title));
        });
    }
    SECTION("the last song, renamed, in one change that takes it from the end")
    {
        check_insert_above_view(
            list, *model,
            [&](int index) {
                auto song = songs.back();
                REQUIRE(song.id.has_value());
                song.title = "Song " + three_digits(index - 1 - 4) + " a";
                facade.song_repo()->update(song);
                facade.refresh_library();
                REQUIRE(row_text(*model, index, "title") == QString::fromStdString(song.title));
            },
            0);
    }
}

TEST_CASE("A row put first in the rundown while its panel is folded is at the top once it opens",
          "[ui][services]")
{
    InOwnFolder<BuiltFacade> facade;
    // More rows than the panel shows: a list that fits goes to its top as it opens.
    for (int n = 0; n < 40; ++n) {
        REQUIRE(facade.library_show().rundown()->addDivider(QStringLiteral("Part %1").arg(n)));
    }
    OperatorUi ui(facade);
    auto* list = qobject_cast<QQuickItem*>(ui.find_component("ServiceItemList"));
    REQUIRE(list != nullptr);
    laid_out(ui.window());

    ui.dock_layout()->setCollapsed(QStringLiteral("service"), true);
    laid_out(ui.window());
    REQUIRE(list->height() < 0);
    REQUIRE(facade.library_show().rundown()->addDivider(QStringLiteral("Welcome"), 0));
    laid_out(ui.window());
    ui.dock_layout()->setCollapsed(QStringLiteral("service"), false);
    laid_out(ui.window());
    REQUIRE(list->property("contentHeight").toReal() > list->height());

    QQuickItem* first = made_row(list, 0);
    REQUIRE(first != nullptr);
    CHECK(first->property("title").toString() == QStringLiteral("Welcome"));
    CHECK(first->y() == list->property("contentY").toReal());
}

TEST_CASE("A row that comes into the rundown out of sight while another is dragged leaves no gap",
          "[ui][library-tools][drag]")
{
    InOwnFolder<BuiltFacade> facade;
    auto* rundown = facade.library_show().rundown();
    for (int n = 0; n < 120; ++n) {
        REQUIRE(rundown->addDivider(QStringLiteral("Part %1").arg(n)));
    }
    OperatorUi ui(facade);
    auto* model = rundown->items();
    QQuickItem* list = list_view_of(ui.find_component("ServicePanel"), model);
    const auto id_at = [&](int row) { return row_text(*model, row, "itemId").toLongLong(); };

    // Scrolled down a little at a time, the second row whose top shows is
    // picked up, and held over the top of the one two below it.
    laid_out(ui.window());
    for (qreal y = 600; y <= 1200; y += 13) {
        scroll_to(list, y);
    }
    int held = 0;
    while (made_row(list, held) == nullptr || made_row(list, held)->y() < 1200) {
        ++held;
    }
    ++held;
    QTest::mousePress(ui.window(), Qt::LeftButton, {},
                      point_in(row_of(list, held), [](QSizeF s) { return QPointF(60, s.height() - 6); }));
    const QPoint over = point_in(row_of(list, held + 2), QPointF(60, 3));
    QTest::mouseMove(ui.window(), over);
    REQUIRE(list->property("dragActive").toBool());
    const qint64 item = id_at(held);
    const qint64 below = id_at(held + 2);

    // Among the rows out of sight that the view keeps made.
    REQUIRE(made_row(list, held - 4) != nullptr);
    REQUIRE(seventhslide::test::rundown_adds::add_song(*rundown, facade.lib.songs[0], held - 3));
    // The rows showing stay where they are, and so does the line, also when
    // the pointer moves before the list has laid the new row out.
    QTest::mouseMove(ui.window(), over + QPoint(1, 0));
    CHECK(id_at(list->property("reorder").value<QObject*>()->property("insertBefore").toInt()) == below);
    check_rows_close_up(list, *model);
    CHECK(list->property("dragActive").toBool());

    SECTION("it lands where the line shows")
    {
        QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, over);
        CHECK(id_at(held + 2) == item);
        CHECK(id_at(held + 3) == below);
    }
    SECTION("scrolled out of sight itself, it is still held")
    {
        REQUIRE(QMetaObject::invokeMethod(list, "positionViewAtBeginning"));
        laid_out(ui.window());
        REQUIRE(seventhslide::test::rundown_adds::add_song(*rundown, facade.lib.songs[0], 0));
        check_rows_close_up(list, *model);
        CHECK(list->property("dragActive").toBool());
        const QPoint first = point_in(row_of(list, 0), QPointF(60, 3));
        QTest::mouseMove(ui.window(), first);
        QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, first);
        CHECK(id_at(0) == item);
    }
}

TEST_CASE("A media row dragged to another place in its scrolled list moves there, and the list "
          "stays where it is",
          "[ui][library-tools][drag]")
{
    InOwnFolder<BuiltFacade> facade;
    constexpr auto kind = seventhslide::db::MediaKind::Image;
    // A folder's files keep the order they are put in: "img000" .. "img119".
    std::vector<std::string> files;
    for (int n = 0; n < 120; ++n) {
        files.push_back("img" + three_digits(n) + ".png");
    }
    const auto folder = image_folder(facade, "Backgrounds", files);
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    facade.media()->library_for(kind).setFolder(folder);

    OperatorUi ui(facade);
    auto* model = facade.media()->browser(kind);
    // Tall enough that the list shows rows clear of both edges that scroll a drag.
    ui.window()->resize(ui.window()->width(), 1400);
    QObject* panel = ui.open_library_tab(4);
    QQuickItem* list = list_view_of(panel, model);
    // The way up, then the files.
    REQUIRE(model->rowCount() == 121);
    scroll_to(list, most_of(list) / 2);
    check_rows_close_up(list, *model);

    // The first row showing; the target, the first clear of the top edge
    // that scrolls a drag; the row dragged, the last clear of the bottom one.
    const qreal top = list->property("contentY").toReal();
    constexpr qreal clear_of_edge = 40;
    int in_view = -1;
    int target = -1;
    int moving = -1;
    for (int i = 0; i < model->rowCount(); ++i) {
        QQuickItem* row = made_row(list, i);
        if (row == nullptr) {
            continue;
        }
        if (in_view < 0 && row->y() >= top) {
            in_view = i;
        }
        if (target < 0 && row->y() >= top + clear_of_edge) {
            target = i;
        }
        if (row->y() + row->height() <= top + list->height() - clear_of_edge) {
            moving = i;
        }
    }
    REQUIRE(in_view >= 10);
    REQUIRE(target >= in_view);
    INFO("rows " << in_view << ", " << target << ", " << moving << " in a list "
                 << list->height() << " high");
    REQUIRE(moving >= target + 2);
    const QString moved = row_text(*model, moving, "filename");
    const QString before = row_text(*model, target, "filename");
    // The rows showing stay where they are.
    const QPointer<QQuickItem> showing(made_row(list, in_view));
    const qreal showing_at = showing->y() - top;

    // A row out of sight above the view, moved with the one dragged.
    int above = -1;
    SECTION("the row dragged") {}
    SECTION("the row dragged and one out of sight above") {
        above = in_view - 3;
        QObject* browser = browser_of(panel, "isImage");
        call(browser, "selectFile", row_text(*model, above, "filename"), false);
        call(browser, "selectFile", moved, true);
    }
    const QString lifted = above >= 0 ? row_text(*model, above, "filename") : QString();

    int resets = 0;
    int moves = 0;
    QObject::connect(model, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(model, &QAbstractItemModel::rowsMoved, [&] { ++moves; });
    // Let go near the top of the target: what moves goes before it.
    seventhslide::test::drag(ui.window(), point_in(row_of(list, moving), QPointF(40, 12)),
                             point_in(row_of(list, target), QPointF(40, 3)));
    laid_out(ui.window());

    const auto items = facade.media_repo()->list_folder_filenames(kind, folder);
    REQUIRE(items.size() == 120);
    const auto file_at = [&](int row) {
        return QString::fromStdString(items[static_cast<std::size_t>(row - 1)]);
    };
    if (above < 0) {
        CHECK(row_text(*model, target, "filename") == moved);
        CHECK(row_text(*model, target + 1, "filename") == before);
        CHECK(file_at(target) == moved);
        CHECK(moves == 1);
        CHECK(list->property("contentY").toReal() == top);
    } else {
        // The row from above leaves its place, so the target is a row
        // higher, then the two go before it, in the list's order.
        CHECK(row_text(*model, target - 1, "filename") == lifted);
        CHECK(row_text(*model, target, "filename") == moved);
        CHECK(row_text(*model, target + 1, "filename") == before);
        CHECK(file_at(target - 1) == lifted);
        CHECK(file_at(target) == moved);
        CHECK(moves >= 1);
    }
    CHECK(resets == 0);
    REQUIRE(showing != nullptr);
    CHECK(showing->y() - list->property("contentY").toReal() == showing_at);
    check_rows_close_up(list, *model);
}
