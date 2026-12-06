// A row that comes into a library list while it is scrolled takes its place
// with no empty slot left in the list, above or below where it is scrolled.

#include <catch2/catch_test_macros.hpp>

#include "library_controller.hpp"
#include "media_controller.hpp"
#include "operator_ui.hpp"
#include "facade_all.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/model/content.hpp>

#include <QAbstractItemModel>
#include <QByteArray>
#include <QHash>
#include <QPointer>
#include <QQuickItem>
#include <QString>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

using seventhslide::app::SessionFacade;
using seventhslide::test::laid_out;
using seventhslide::test::list_view_of;
using seventhslide::test::OperatorUi;
using namespace seventhslide::test::ui;

namespace {

/// Row ``index`` of ``view`` if the view has made it, else null.
QQuickItem* made_row(QQuickItem* view, int index)
{
    QQuickItem* item = nullptr;
    REQUIRE(QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, item),
                                      Q_ARG(int, index)));
    return item;
}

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
    return model.data(model.index(row, 0), id).toString();
}

QObject* audio_browser(QObject* panel)
{
    for (QObject* o : panel->findChildren<QObject*>()) {
        if (QByteArray(o->metaObject()->className()).startsWith("MediaBrowser_QMLTYPE_")
            && o->property("isAudio").toBool()) {
            return o;
        }
    }
    return nullptr;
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
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    (void)build(facade, dir.path);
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
    REQUIRE(panel != nullptr);
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 5)));
    QObject* browser = audio_browser(panel);
    REQUIRE(browser != nullptr);
    auto* model = facade.media()->browser(seventhslide::db::MediaKind::Audio);
    laid_out(ui.window());
    QQuickItem* list = list_view_of(browser, model);
    REQUIRE(list != nullptr);

    check_insert_above_view(list, *model, [&](int index) {
        const auto title = "Track " + three_digits(index - 1) + " a";
        add_file(title);
        facade.refresh_library();
        REQUIRE(row_text(*model, index, "name") == QString::fromStdString(title));
    });
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("A song that comes into the Songs list above the rows showing leaves no gap",
          "[ui][library-tools]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    (void)build(facade, dir.path);  // Alpha, Bravo, Charlie, Delta
    std::vector<seventhslide::model::Song> songs;
    const auto add_song = [&](const std::string& title) {
        seventhslide::model::Song song;
        song.title = title;
        song.lyrics = "[V1]\nLine";
        song.verse_order = "v1";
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
    REQUIRE(panel != nullptr);
    auto* model = facade.library()->property("songs").value<QAbstractItemModel*>();
    REQUIRE(model != nullptr);
    laid_out(ui.window());
    QQuickItem* list = list_view_of(panel, model);
    REQUIRE(list != nullptr);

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
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}
