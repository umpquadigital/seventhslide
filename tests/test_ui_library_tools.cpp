// The library toolbar acts on the selection of the tab showing: add to the
// service, edit, duplicate, delete, save as Freeform. Each test selects with
// the mouse and reads the result from the session.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "facade_helpers.hpp"
#include "fake_ffmpeg.hpp"
#include "fake_live_receiver.hpp"
#include "fake_pointer_confinement.hpp"
#include "fake_tool.hpp"
#include "fake_web_renderer.hpp"
#include "live_controller.hpp"
#include "live_library_controller.hpp"
#include "live_sources.hpp"
#include "web_sources.hpp"
#include "slide_edit_session.hpp"
#include "freeform_library_controller.hpp"
#include "glyphs.hpp"
#include "icon_image_provider.hpp"
#include "media_controller.hpp"
#include "media_import_helpers.hpp"
#include "operator_ui.hpp"
#include "rundown_adds.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "tools_controller.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <QCoreApplication>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickItem>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QVariantList>
#include <QFileInfo>
#include <QUrl>
#include <QWheelEvent>

#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/session/session.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using seventhslide::test::DiskFacade;
using seventhslide::test::browser_of;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::insert_song;
using seventhslide::test::laid_out;
using seventhslide::test::list_view_of;
using seventhslide::app::MediaBrowserModel;
using seventhslide::test::open_dialog;
using seventhslide::test::OperatorUi;
using seventhslide::test::need_qml_object;
using seventhslide::test::rundown_adds::payload_of;
using seventhslide::test::qml_object;
using seventhslide::test::row_of;
using seventhslide::test::type_text;
using seventhslide::test::visible_button_under;
using seventhslide::test::visible_items_of;
using seventhslide::test::visible_named;
using seventhslide::test::visible_text_under;
using seventhslide::test::wait_until;
using namespace seventhslide::test::ui;

namespace {

QStringList rundown_titles(SessionFacade& facade)
{
    QStringList out;
    auto* m = facade.library_show().rundown()->items();
    for (int r = 0; r < m->rowCount(); ++r) {
        out.push_back(m->data(m->index(r, 0), seventhslide::app::ServiceItemModel::TitleRole)
                          .toString());
    }
    return out;
}

void call(QObject* o, const char* method)
{
    INFO("method " << method);
    REQUIRE(QMetaObject::invokeMethod(o, method));
}

/// Run ``tab``'s way ``id`` to convert, as its button or its menu does.
void convert_by(QObject* tab, const char* id)
{
    REQUIRE(QMetaObject::invokeMethod(tab, "convertChosen",
                                      Q_ARG(QVariant, QVariant(QString::fromLatin1(id)))));
}

/// The tab the library panel is showing (a LibraryTab), whose toolbar
/// actions the buttons run.
QObject* active_tab(QObject* panel)
{
    QObject* tab = panel->property("activeTab").value<QObject*>();
    REQUIRE(tab != nullptr);
    return tab;
}

/// Wait until the ``type`` dialog under ``root`` is open, and give it. It is
/// made when it is first opened.
QObject* opened(QObject* root, const char* type)
{
    INFO("dialog " << type);
    QObject* made = nullptr;
    REQUIRE(wait_until(
        [&] {
            made = qml_object(root, type);
            return made != nullptr && made->property("open").toBool();
        },
        5000));
    return made;
}

/// Ask the toolbar to delete, and accept the confirm it shows.
void delete_confirmed(QObject* panel)
{
    call(panel, "toolDelete");
    REQUIRE(wait_until([&] { return open_dialog(panel, "AppDialog") != nullptr; }, 5000));
    QObject* confirm = open_dialog(panel, "AppDialog");
    call(confirm, "submit");
    REQUIRE(wait_until([&] { return !confirm->property("open").toBool(); }, 5000));
}

/// How many notes that a list is empty show under ``root``, once ``ui`` has
/// laid out what changed: a view tells its count as it lays out.
qsizetype empty_notes(const OperatorUi& ui, QQuickItem* root)
{
    laid_out(ui.window());
    const auto items = visible_items_of(root, "QQuickItem");
    return std::ranges::count_if(items, [](const QQuickItem* item) {
        return seventhslide::test::is_qml_type(item, "EmptyListNote");
    });
}

/// The id of a web page saved for ``url``.
qint64 save_page(SessionFacade& facade, const QString& url)
{
    const auto saved = facade.webLibrary()->savePage(-1, {{QStringLiteral("url"), url}});
    REQUIRE(saved.contains(QStringLiteral("id")));
    return saved.value(QStringLiteral("id")).toLongLong();
}

std::vector<seventhslide::model::LiveSource> two_cameras()
{
    return {{"ndi", "STAGE (Camera 1)"}, {"ndi", "STAGE (Camera 2)"}};
}

/// The window on the Library's Live tab, which finds what ``finder`` gives.
struct LiveTab {
    seventhslide::test::FakeLiveReceivers receivers;
    OperatorUi ui;
    QObject* panel = nullptr;
    QObject* tab = nullptr;
    QQuickItem* list = nullptr;

    LiveTab(SessionFacade& facade, seventhslide::app::LiveLibraryController::Finder finder)
        : ui(with_sources(facade, std::move(finder)), QStringLiteral("live"))
    {
        laid_out(ui.window());
        panel = ui.find_component("LibraryPanel");
        tab = panel->property("activeTab").value<QObject*>();
        REQUIRE(tab != nullptr);
        list = qobject_cast<QQuickItem*>(tab->findChild<QObject*>(QStringLiteral("liveSourceList")));
        REQUIRE(list != nullptr);
    }

private:
    /// ``facade``, set up before the window is made: that looks for sources at once.
    SessionFacade& with_sources(SessionFacade& facade,
                                seventhslide::app::LiveLibraryController::Finder finder)
    {
        facade.liveLibrary()->set_finder(std::move(finder));
        facade.set_live_receiver_factory(receivers.factory());
        return facade;
    }
};

}  // namespace

TEST_CASE("Library toolbar on songs", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const Library& lib = facade.lib;
    // Not in the service, so it can be deleted.
    const auto echo = insert_song(facade, "Echo", "[V1]\nLine", "");
    facade.refresh_library();
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 0));
    laid_out(ui.window());
    QQuickItem* list = list_view_of(panel, facade.library()->property("songs").value<QObject*>());
    REQUIRE(list != nullptr);
    auto* w = ui.window();

    // Add: the selected songs go to the end of the service.
    click(w, centre_of(row_of(list, 0)));
    click(w, centre_of(row_of(list, 2)), k_ctrl);
    REQUIRE(panel->property("canAdd").toBool());
    const int before = facade.library_show().rundown()->items()->rowCount();
    call(panel, "toolAdd");
    REQUIRE(wait_until([&] { return rundown_titles(facade).size() == before + 2; }, 5000));
    const QStringList titles = rundown_titles(facade);
    CHECK(titles.mid(before) == (QStringList{"Alpha", "Charlie"}));

    // Insert adds what is selected, as Add does.
    click(w, centre_of(row_of(list, 3)));
    QTest::keyClick(w, Qt::Key_Insert);
    CHECK(rundown_titles(facade).size() == before + 3);
    // And so does Ctrl+Return (Command+Return), for a keyboard with no Insert.
    QTest::keyClick(w, Qt::Key_Return, Qt::ControlModifier);
    CHECK(rundown_titles(facade).size() == before + 4);

    // Edit opens the song editor on the one selected.
    click(w, centre_of(row_of(list, 1)));
    REQUIRE(panel->property("canEdit").toBool());
    call(active_tab(panel), "editSelected");
    QObject* editor = opened(panel, "SongEditDialog");
    REQUIRE(QMetaObject::invokeMethod(editor, "close"));
    REQUIRE(wait_until([&] { return !editor->property("visible").toBool(); }, 5000));

    // Delete asks first. Refused, it says why, and the song stays selected.
    click(w, centre_of(row_of(list, 4)));
    REQUIRE(panel->property("canDelete").toBool());
    auto* database = facade.open_library().database();
    database->exec("CREATE TEMP TRIGGER refuse BEFORE DELETE ON songs "
                   "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    delete_confirmed(panel);
    QObject* why = seventhslide::test::open_dialog(panel, "AppDialog");
    REQUIRE(why != nullptr);
    CHECK(why->property("title").toString() == QStringLiteral("Could not delete"));
    CHECK_FALSE(why->property("blurb").toString().isEmpty());
    const auto selected = active_tab(panel)->property("selectedSongIds").toList();
    REQUIRE(selected.size() == 1);
    CHECK(selected.front().toLongLong() == echo);
    call(why, "close");
    database->exec("DROP TRIGGER refuse");

    // It deletes the selection, and nothing is selected then.
    delete_confirmed(panel);
    REQUIRE(wait_until(
        [&] {
            return facade.library()->getSong(echo).value(QStringLiteral("title")).toString().isEmpty()
                   && panel->property("activeTab").value<QObject*>()->property("selectedSongIds")
                          .toList()
                          .isEmpty();
        },
        5000));

    // Save as Freeform: one song, named after it. (It opens the save dialog.)
    click(w, centre_of(row_of(list, 1)));
    REQUIRE(panel->property("canConvert").toBool());
    QSignalSpy convert(panel, SIGNAL(requestSaveAsFreeform(int, QString)));
    convert_by(active_tab(panel), "freeform");
    REQUIRE(wait_until([&] { return !convert.isEmpty(); }, 5000));
    REQUIRE(convert.size() == 1);
    CHECK(convert.front().at(0).toLongLong() == lib.songs[1]);
    CHECK(convert.front().at(1).toString() == QStringLiteral("Bravo (edit)"));
    ui.check_no_warnings();
}

// Every list of the library answers the same keys once a press gives it them:
// Return does what a double-click does (live with Shift), Insert or
// Ctrl+Return adds, Delete asks, F2 edits; a media tab adds Backspace for up.
TEST_CASE("The library's lists answer the list keys", "[ui][library-tools][keys]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const auto folder = facade.media_repo()
                            ->folders(seventhslide::db::MediaKind::Image)
                            .create("Backgrounds");
    REQUIRE(folder > 0);
    facade.refresh_library();
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 0));
    laid_out(ui.window());
    auto* songs = facade.library()->property("songs").value<QAbstractItemModel*>();
    QQuickItem* list = list_view_of(panel, songs);
    REQUIRE(list != nullptr);
    auto* w = ui.window();
    const int songs_before = songs->rowCount();

    // Return sends the song, as a double-click does; Shift+Return straight
    // live.
    click(w, centre_of(row_of(list, 1)));
    QTest::keyClick(w, Qt::Key_Return);
    REQUIRE(wait_until(
        [&] { return facade.library_show().live()->current_title() == QStringLiteral("Bravo"); }, 5000));
    click(w, centre_of(row_of(list, 2)));
    QTest::keyClick(w, Qt::Key_Return, Qt::ShiftModifier);
    REQUIRE(wait_until(
        [&] { return facade.library_show().live()->current_title() == QStringLiteral("Charlie"); }, 5000));

    // Delete asks first, and nothing goes until it is answered.
    QTest::keyClick(w, Qt::Key_Delete);
    REQUIRE(wait_until([&] { return open_dialog(panel, "AppDialog") != nullptr; }, 5000));
    QObject* confirm = open_dialog(panel, "AppDialog");
    CHECK(songs->rowCount() == songs_before);
    REQUIRE(QMetaObject::invokeMethod(confirm, "close"));
    REQUIRE(wait_until([&] { return !confirm->property("open").toBool(); }, 5000));
    CHECK(songs->rowCount() == songs_before);

    // F2 edits the song.
    click(w, centre_of(row_of(list, 0)));
    QTest::keyClick(w, Qt::Key_F2);
    QObject* editor = opened(panel, "SongEditDialog");
    REQUIRE(QMetaObject::invokeMethod(editor, "close"));
    REQUIRE(wait_until([&] { return !editor->property("visible").toBool(); }, 5000));

    // Ctrl+Return in the search field adds, as it does in the list.
    auto* search = panel->findChild<QQuickItem*>(QStringLiteral("librarySearch"));
    REQUIRE(search != nullptr);
    click(w, centre_of(row_of(list, 3)));
    search->forceActiveFocus();
    REQUIRE(search->hasActiveFocus());
    const int items_before = rundown_titles(facade).size();
    QTest::keyClick(w, Qt::Key_Return, Qt::ControlModifier);
    REQUIRE(rundown_titles(facade).size() == items_before + 1);
    CHECK(rundown_titles(facade).back() == QStringLiteral("Delta"));
    // So does Insert.
    REQUIRE(search->hasActiveFocus());
    QTest::keyClick(w, Qt::Key_Insert);
    REQUIRE(rundown_titles(facade).size() == items_before + 2);
    CHECK(rundown_titles(facade).back() == QStringLiteral("Delta"));

    // A tab hidden with the keys keeps them but answers none.
    click(w, centre_of(row_of(list, 0)));
    auto* songs_tab = qobject_cast<QQuickItem*>(active_tab(panel));
    REQUIRE(songs_tab != nullptr);
    const QString sent = facade.library_show().live()->current_title();
    REQUIRE(sent != QStringLiteral("Alpha"));
    REQUIRE(panel->setProperty("tabIndex", 4));
    REQUIRE(songs_tab->hasActiveFocus());
    QTest::keyClick(w, Qt::Key_Return);
    QCoreApplication::processEvents();
    CHECK(facade.library_show().live()->current_title() == sent);

    // A tab left from the strip keeps no keys: the next one has them.
    REQUIRE(panel->setProperty("tabIndex", 0));
    click(w, centre_of(row_of(list, 0)));
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 4)));
    QObject* browser = browser_of(panel, "isImage");
    REQUIRE(wait_until([&] { return qobject_cast<QQuickItem*>(browser)->hasActiveFocus(); }, 5000));

    // In a media tab Return goes into a folder and Backspace back up.
    QQuickItem* files =
        list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    REQUIRE(files != nullptr);
    click(w, centre_of(row_of(files, 0)));
    REQUIRE(browser->property("selectedFolderId").toLongLong() == folder);
    QTest::keyClick(w, Qt::Key_Return);
    REQUIRE(wait_until([&] { return browser->property("currentFolderId").toLongLong() == folder; },
                       5000));
    QTest::keyClick(w, Qt::Key_Backspace);
    REQUIRE(wait_until([&] { return browser->property("currentFolderId").toLongLong() < 0; },
                       5000));

    // A file: Return sends it, Insert adds it.
    laid_out(w);
    click(w, centre_of(row_of(files, 1)));
    REQUIRE(browser->property("selectedFilename").toString() == QStringLiteral("a.png"));
    QTest::keyClick(w, Qt::Key_Return);
    const auto image_sent = [&] {
        const auto& program = facade.library_show().session().focused_stack().program;
        return program.occupied() && program.content_kind() == seventhslide::model::ContentKind::Image;
    };
    REQUIRE(wait_until(image_sent, 5000));
    QTest::keyClick(w, Qt::Key_Insert);
    REQUIRE(rundown_titles(facade).size() == items_before + 3);
    CHECK(rundown_titles(facade).back().contains(QStringLiteral("a.png")));
    ui.check_no_warnings();
}

// The rundown answers Return and F2 once pressed in; Delete is not one of its
// keys, as an entry taken out cannot be put back.
TEST_CASE("The rundown answers Return and F2, not Delete", "[ui][library-tools][keys]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* column = ui.find_component("ServicePanel");
    laid_out(ui.window());
    QQuickItem* list = list_view_of(column, facade.library_show().rundown()->items());
    REQUIRE(list != nullptr);
    auto* w = ui.window();
    const int before = rundown_titles(facade).size();

    click(w, centre_of(row_of(list, 2)));
    QTest::keyClick(w, Qt::Key_Return);
    REQUIRE(wait_until(
        [&] { return facade.library_show().live()->current_title() == QStringLiteral("Charlie"); }, 5000));

    QTest::keyClick(w, Qt::Key_Delete);
    CHECK(rundown_titles(facade).size() == before);
    CHECK(open_dialog(column, "AppDialog") == nullptr);

    // Insert there adds what the library has selected.
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 0));
    laid_out(w);
    QQuickItem* songs = list_view_of(panel, facade.library()->property("songs").value<QObject*>());
    REQUIRE(songs != nullptr);
    click(w, centre_of(row_of(songs, 3)));
    click(w, centre_of(row_of(list, 2)));
    QTest::keyClick(w, Qt::Key_Insert);
    REQUIRE(rundown_titles(facade).size() == before + 1);
    CHECK(rundown_titles(facade).back() == QStringLiteral("Delta"));

    QTest::keyClick(w, Qt::Key_F2);
    QObject* editor = opened(column, "SongEditDialog");
    REQUIRE(QMetaObject::invokeMethod(editor, "close"));
    REQUIRE(wait_until([&] { return !editor->property("visible").toBool(); }, 5000));
    ui.check_no_warnings();
}

TEST_CASE("One song file imports at once, several ask which", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const auto unreadable = dir.path / "Sunday set.pro";
    {
        std::ofstream out(unreadable, std::ios::binary);
        out.write("\x0a\x05hi\0\x12", 6);
    }
    const auto fixtures = std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / "songs" / "import";
    const auto path_of = [](const std::filesystem::path& p) {
        return QString::fromStdString(p.string());
    };
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 0));
    laid_out(ui.window());
    QObject* tab = ui.find_component("SongsTab");
    QObject* window = ui.find_component("SongImportDialog");
    auto* songs = facade.library()->songs();
    const int before = songs->rowCount();

    // One file: no window.
    const auto pick = [&](const QStringList& paths) {
        REQUIRE(QMetaObject::invokeMethod(tab, "importPicked", Q_ARG(QVariant, QVariant(paths))));
    };
    pick({path_of(fixtures / "songselect_2023.txt")});
    REQUIRE(seventhslide::test::wait_until([&] { return songs->rowCount() == before + 1; }));
    CHECK_FALSE(window->property("open").toBool());

    // One file that gives no song says why, with no window either.
    pick({path_of(unreadable)});
    auto* report = tab->findChild<QObject*>(QStringLiteral("libraryNotes"));
    REQUIRE(report != nullptr);
    REQUIRE(seventhslide::test::wait_until([&] { return report->property("open").toBool(); }));
    CHECK_FALSE(window->property("open").toBool());
    CHECK(report->property("title").toString() == QStringLiteral("Nothing was imported"));
    CHECK(report->property("blurb").toString()
          == QStringLiteral("Sunday set.pro (ProPresenter 7): Format not supported"));
    REQUIRE(QMetaObject::invokeMethod(report, "close"));

    // A tab has one notice: a newer one takes the place of one still open,
    // and Escape closes it.
    const auto gone = insert_song(facade, "Echo", "[V1]\nLine");
    facade.refresh_library();
    REQUIRE(QMetaObject::invokeMethod(tab->property("songSelection").value<QObject*>(), "selectOnly",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(gone))));
    REQUIRE(facade.song_repo()->remove(gone));
    delete_confirmed(panel);
    REQUIRE(report->property("open").toBool());
    CHECK(report->property("title").toString() == QStringLiteral("Could not delete"));
    CHECK(report->property("blurb").toString()
          == QStringLiteral("That song is no longer in the library."));
    pick({path_of(unreadable)});
    REQUIRE(seventhslide::test::wait_until(
        [&] { return report->property("title").toString() == QStringLiteral("Nothing was imported"); }));
    CHECK(report->property("blurb").toString()
          == QStringLiteral("Sunday set.pro (ProPresenter 7): Format not supported"));
    CHECK(seventhslide::test::open_dialog(panel, "AppDialog") == report);
    ui.window()->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(ui.window()));
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK(seventhslide::test::open_dialog(panel, "AppDialog") == nullptr);
    facade.refresh_library();
    REQUIRE(songs->rowCount() == before + 1);

    // Several: a row each, the unreadable first, nothing saved yet.
    pick({path_of(fixtures / "environments.cho"), path_of(unreadable),
          path_of(fixtures / "holy_holy.usr")});
    REQUIRE(seventhslide::test::wait_until([&] { return window->property("open").toBool(); }));
    CHECK(songs->rowCount() == before + 1);
    auto* list = window->findChild<QQuickItem*>(QStringLiteral("songImportList"));
    REQUIRE(list != nullptr);
    auto* w = ui.window();
    auto* window_item = qobject_cast<QQuickItem*>(window);
    REQUIRE(window_item != nullptr);
    CHECK(window->property("title").toString() == QStringLiteral("Import songs"));
    CHECK(window->property("acceptLabel").toString() == QStringLiteral("Import songs"));
    const auto selected = [&](const char* text) {
        return visible_text_under(window_item, QString::fromLatin1(text)) != nullptr;
    };
    REQUIRE(wait_until([&] { return selected("2 of 3"); }, 5000));
    // The rows come once the list has laid out the files read.
    REQUIRE(seventhslide::test::wait_until(
        [&] { return visible_text_under(list, QStringLiteral("Sunday set.pro")) != nullptr; }));
    REQUIRE(visible_text_under(list, QStringLiteral("ProPresenter 7")) != nullptr);
    REQUIRE(visible_text_under(list, QStringLiteral("Format not supported")) != nullptr);
    REQUIRE(visible_text_under(list, QStringLiteral("ChordPro")) != nullptr);

    // The unreadable row cannot be checked; a song's row can be unchecked.
    click(w, centre_of(row_of(list, 0)));
    CHECK(selected("2 of 3"));
    click(w, centre_of(row_of(list, 1)));
    CHECK(selected("1 of 3"));

    // The box on the bar: all, then none, which Import cannot take.
    auto* all = window->findChild<QQuickItem*>(QStringLiteral("songImportAll"));
    REQUIRE(all != nullptr);
    click(w, centre_of(all));
    CHECK(selected("2 of 3"));
    click(w, centre_of(all));
    CHECK(selected("0 of 3"));
    CHECK_FALSE(window->property("acceptEnabled").toBool());
    click(w, centre_of(row_of(list, 2)));
    CHECK(selected("1 of 3"));

    // Import saves what is checked, once.
    REQUIRE(QMetaObject::invokeMethod(window, "submit"));
    CHECK_FALSE(window->property("open").toBool());
    CHECK(songs->rowCount() == before + 2);

    // Cancel saves nothing.
    pick({path_of(fixtures / "environments.cho"), path_of(fixtures / "holy_holy.usr")});
    REQUIRE(QMetaObject::invokeMethod(window, "close"));
    QTest::qWait(50);
    CHECK(songs->rowCount() == before + 2);
    ui.check_no_warnings();
}

TEST_CASE("Library rows are one of two heights, by their lines", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Aaron", .lyrics = "[V1]\nLine",
                                   .authors = {seventhslide::model::Author("John Newton", {{"words", ""}})}};
    (void)facade.song_repo()->insert(song);
    std::vector<seventhslide::model::BibleVerse> verses;
    for (int n = 9; n <= 11; ++n) {
        verses.push_back({.book = "Mark", .chapter = 1, .verse_num = n,
                          .text = n == 11 ? std::string(400, 'w').replace(200, 1, " ") : "Verse"});
    }
    REQUIRE(facade.bibles()->selectBible(facade.bible_repo()->import_bible("Mark", "", verses)));
    REQUIRE(facade.bibles()->resolveBibleRef(QStringLiteral("Mark 1"))
                .value(QStringLiteral("success"))
                .toBool());
    facade.refresh_library();

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 0));
    laid_out(ui.window());
    QQuickItem* songs = list_view_of(panel, facade.library()->property("songs").value<QObject*>());
    REQUIRE(songs != nullptr);
    REQUIRE(visible_text_under(row_of(songs, 0), QStringLiteral("John Newton")) != nullptr);
    CHECK(row_of(songs, 0)->height() == 44);
    CHECK(row_of(songs, 1)->height() == 32);
    // A song's row leads with its glyph, in a box the size of a media row's
    // thumbnail, and either height starts the title at one place after it.
    namespace glyphs = seventhslide::app::glyphs;
    REQUIRE(glyphs::find("tile/song") != nullptr);
    auto* style = qmlEngine(ui.window())->singletonInstance<QObject*>("SeventhSlide", "Style");
    REQUIRE(style != nullptr);
    const QString glyph = seventhslide::app::svg_icon_url(glyphs::svg(
        "tile/song", seventhslide::app::Icons::ink_name(style->property("textCaption"))));
    const auto title_x = [&](int at, const char* title) {
        QQuickItem* row = row_of(songs, at);
        const auto images = visible_items_of(row, "QQuickImage");
        REQUIRE(images.size() == 1);
        CHECK(images[0]->property("source").toUrl() == QUrl(glyph));
        QQuickItem* box = images[0]->parentItem();
        CHECK(box->width() == style->property("listRowThumbW").toReal());
        CHECK(box->height() == style->property("listRowThumbH").toReal());
        QQuickItem* text = visible_text_under(row, QString::fromLatin1(title));
        REQUIRE(text != nullptr);
        const qreal x = text->mapToItem(row, QPointF()).x();
        CHECK(x > box->mapToItem(row, QPointF(box->width(), 0)).x());
        return x;
    };
    CHECK(title_x(0, "Aaron") == title_x(1, "Alpha"));
    // The rundown draws a song with the same glyph.
    QVariant in_rundown;
    REQUIRE(QMetaObject::invokeMethod(ui.find_component("ServicePanel"), "iconUrl",
                                      Q_RETURN_ARG(QVariant, in_rundown),
                                      Q_ARG(QVariant, QStringLiteral("song")),
                                      Q_ARG(QVariant, style->property("textCaption"))));
    CHECK(in_rundown.toString() == glyph);

    REQUIRE(panel->setProperty("tabIndex", 2));
    laid_out(ui.window());
    QQuickItem* list =
        list_view_of(panel, facade.bibles()->property("bibleVerses").value<QObject*>());
    REQUIRE(list != nullptr);
    REQUIRE(list->property("count").toInt() == 3);
    CHECK(row_of(list, 0)->height() == 32);
    CHECK(row_of(list, 1)->height() == 32);
    CHECK(row_of(list, 2)->height() > 44);
    // Verse 9's words start where verse 10's do.
    const auto words_x = [&](int at) {
        QQuickItem* words = visible_text_under(row_of(list, at), QStringLiteral("Verse"));
        REQUIRE(words != nullptr);
        return words->x();
    };
    CHECK(words_x(0) == words_x(1));
    ui.check_no_warnings();
}

TEST_CASE("Library toolbar on Bible verses", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 2));
    laid_out(ui.window());
    QQuickItem* list =
        list_view_of(panel, facade.bibles()->property("bibleVerses").value<QObject*>());
    REQUIRE(list != nullptr);
    auto* w = ui.window();

    // Two runs of verses: two passages, and no single passage to convert.
    click(w, centre_of(row_of(list, 0)));
    click(w, centre_of(row_of(list, 1)), k_ctrl);
    click(w, centre_of(row_of(list, 3)), k_ctrl);
    CHECK(active_tab(panel)->property("addItemCount").toInt() == 2);
    CHECK_FALSE(panel->property("canConvert").toBool());
    const int before = facade.library_show().rundown()->items()->rowCount();
    call(panel, "toolAdd");
    REQUIRE(wait_until(
        [&] { return facade.library_show().rundown()->items()->rowCount() == before + 2; }, 5000));

    click(w, centre_of(row_of(list, 0)));
    click(w, centre_of(row_of(list, 1)), k_shift);
    REQUIRE(panel->property("canConvert").toBool());
    QSignalSpy convert(panel, SIGNAL(requestSaveBibleAsFreeform(int, int, QString)));
    convert_by(active_tab(panel), "freeform");
    REQUIRE(wait_until([&] { return !convert.isEmpty(); }, 5000));
    REQUIRE(convert.size() == 1);
    CHECK(convert.front().at(0).toInt() == 16);
    CHECK(convert.front().at(1).toInt() == 17);
    CHECK(convert.front().at(2).toString().endsWith(QStringLiteral(" (edit)")));
    ui.check_no_warnings();
}

TEST_CASE("The Bibles tab's book suggestions sit evenly in their list", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 2));
    laid_out(ui.window());
    QObject* tab = active_tab(panel);
    QObject* popup = tab->findChild<QObject*>(QStringLiteral("bookSuggestions"));
    REQUIRE(popup != nullptr);

    // No more room under the rows than over them.
    tab->setProperty("suggestions", QVariantList{QStringLiteral("John")});
    REQUIRE(QTest::qWaitFor([&] { return popup->property("opened").toBool(); }, 2000));
    laid_out(ui.window());
    auto* body = popup->findChild<QQuickItem*>(QStringLiteral("bookSuggestionsList"));
    REQUIRE(body != nullptr);
    auto* face = popup->property("background").value<QQuickItem*>();
    REQUIRE(face != nullptr);
    const qreal rows = body->property("contentHeight").toReal();
    const auto over_rows = [&] { return body->mapToItem(face, QPointF()).y(); };
    CHECK(over_rows() > 0);
    CHECK(popup->property("height").toReal() - over_rows() - rows == over_rows());

    // As many as the search can suggest stop at the list's height and scroll.
    QVariantList many;
    for (int i = 0; i < 12; ++i) {
        many.push_back(QStringLiteral("Book %1").arg(i));
    }
    tab->setProperty("suggestions", many);
    REQUIRE(QTest::qWaitFor([&] { return body->property("contentHeight").toReal() > rows; }, 2000));
    laid_out(ui.window());
    CHECK(popup->property("height").toReal() == 180);
    CHECK(body->property("interactive").toBool());
    const auto bar = [&]() -> QQuickItem* {
        for (QQuickItem* child : body->childItems()) {
            if (child->property("barShown").isValid()) {
                return child;
            }
        }
        return nullptr;
    };
    REQUIRE(bar() != nullptr);
    REQUIRE(QTest::qWaitFor([&] { return bar()->property("barShown").toBool(); }, 2000));

    // The same books again, from a list scrolled down: they start at the top,
    // the first one highlighted, though the view sees no new model. Set as
    // the search sets them, a new array of equal books.
    body->setProperty("contentY", 40);
    tab->setProperty("suggestIndex", 5);
    QQmlExpression again(qmlContext(tab), tab, QStringLiteral("suggestions = suggestions.slice()"));
    (void)again.evaluate();
    REQUIRE_FALSE(again.hasError());
    CHECK(body->property("contentY").toReal() == 0);
    CHECK(tab->property("suggestIndex").toInt() == 0);

    // Back to one book, from a list scrolled down: nothing to scroll, and no
    // bar or gutter left over from the long list to scroll under it with.
    body->setProperty("contentY", 40);
    tab->setProperty("suggestions", QVariantList{QStringLiteral("John")});
    REQUIRE(QTest::qWaitFor([&] { return !bar()->property("barShown").toBool(); }, 2000));
    CHECK_FALSE(body->property("interactive").toBool());
    CHECK(body->property("bottomMargin").toReal() == 0);
    CHECK(body->property("contentY").toReal() == 0);
    CHECK(body->property("contentHeight").toReal() == rows);
    laid_out(ui.window());
    CHECK(popup->property("height").toReal() - over_rows() - rows == over_rows());

    // The wheel over the one book moves nothing, and goes no further than
    // the popup: not to the verses under it.
    QQuickItem* verses =
        list_view_of(panel, facade.bibles()->property("bibleVerses").value<QObject*>());
    REQUIRE(verses != nullptr);
    auto* w = ui.window();
    const QPointF over = body->mapToScene(QPointF(body->width() / 2, body->height() / 2));
    REQUIRE(verses->contains(verses->mapFromScene(over)));
    QWheelEvent wheel(over, w->mapToGlobal(over), QPoint(), QPoint(0, -120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    wheel.setAccepted(false);
    QCoreApplication::sendEvent(w, &wheel);
    CHECK(wheel.isAccepted());
    CHECK(body->property("contentY").toReal() == 0);

    // Closed after a long list and opened with one book: the long list's
    // gutter is gone from the first frame, not once the bar's timer runs.
    tab->setProperty("suggestions", many);
    REQUIRE(QTest::qWaitFor([&] { return bar()->property("barShown").toBool(); }, 2000));
    tab->setProperty("suggestions", QVariantList{});
    REQUIRE(QTest::qWaitFor([&] { return !popup->property("visible").toBool(); }, 2000));
    tab->setProperty("suggestions", QVariantList{QStringLiteral("John")});
    REQUIRE(popup->property("visible").toBool());
    CHECK_FALSE(bar()->property("barShown").toBool());
    CHECK(bar()->property("reservedWidth").toInt() == 0);
    ui.check_no_warnings();
}

TEST_CASE("The book suggestions open inside the window, clear of the field",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 2));
    laid_out(ui.window());
    QObject* tab = active_tab(panel);
    auto* popup = tab->findChild<QObject*>(QStringLiteral("bookSuggestions"));
    REQUIRE(popup != nullptr);
    auto* field = tab->property("searchAnchor").value<QQuickItem*>();
    REQUIRE(field != nullptr);
    auto* w = ui.window();

    QVariantList many;
    for (int i = 0; i < 12; ++i) {
        many.push_back(QStringLiteral("Book %1").arg(i));
    }
    tab->setProperty("suggestions", many);
    REQUIRE(QTest::qWaitFor([&] { return popup->property("opened").toBool(); }, 2000));
    auto* overlay = popup->property("parent").value<QQuickItem*>();
    REQUIRE(overlay != nullptr);
    const auto in_place = [&] {
        laid_out(w);
        const qreal top = popup->property("y").toReal();
        const qreal bottom = top + popup->property("height").toReal();
        const QRectF at = overlay->mapRectFromItem(field, field->boundingRect());
        UNSCOPED_INFO("list " << top << "-" << bottom << " in " << overlay->height()
                              << ", field " << at.top() << "-" << at.bottom());
        return top >= 0 && bottom <= overlay->height()
               && (bottom <= at.top() || top >= at.bottom());
    };
    CHECK(in_place());
    CHECK(popup->property("height").toReal() == 180);

    // A window resized under it closes it: the field moves only after.
    // Opened again, it is placed for the window as it is: here one that
    // leaves less than the whole list under the field.
    const QSize size = w->size();
    const QRectF at = overlay->mapRectFromItem(field, field->boundingRect());
    const int shorter = static_cast<int>(at.bottom()) + 100;
    REQUIRE(shorter < size.height());
    w->resize(size.width(), shorter);
    REQUIRE(QTest::qWaitFor([&] { return !popup->property("visible").toBool(); }, 2000));
    CHECK(tab->property("suggestions").toList().isEmpty());
    laid_out(w);
    tab->setProperty("suggestions", many);
    REQUIRE(QTest::qWaitFor([&] { return popup->property("opened").toBool(); }, 2000));
    CHECK(in_place());
    // Over the field, or shortened under it.
    const qreal field_top = overlay->mapRectFromItem(field, field->boundingRect()).top();
    CHECK((popup->property("y").toReal() < field_top || popup->property("height").toReal() < 180));

    w->resize(size);
    REQUIRE(QTest::qWaitFor([&] { return !popup->property("visible").toBool(); }, 2000));
    laid_out(w);
    tab->setProperty("suggestions", many);
    REQUIRE(QTest::qWaitFor([&] { return popup->property("opened").toBool(); }, 2000));
    CHECK(in_place());
    CHECK(popup->property("height").toReal() == 180);

    // Under a field near the window's foot there is room for one book but not
    // for a full list: one opens over the field, and more grow up from there.
    tab->setProperty("suggestions", QVariantList{});
    QQuickItem low;
    low.setParentItem(w->contentItem());
    low.setPosition(QPointF(0, w->height() - 100));
    low.setSize(QSizeF(200, 24));
    REQUIRE(tab->setProperty("searchAnchor", QVariant::fromValue(&low)));
    const auto foot = [&] {
        laid_out(w);
        return popup->property("y").toReal() + popup->property("height").toReal();
    };
    tab->setProperty("suggestions", QVariantList{QStringLiteral("John")});
    REQUIRE(popup->property("visible").toBool());
    CHECK(foot() == low.y() - 4);
    CHECK(popup->property("height").toReal() < 180);
    tab->setProperty("suggestions", many);
    CHECK(foot() == low.y() - 4);
    CHECK(popup->property("height").toReal() == 180);
    tab->setProperty("suggestions", QVariantList{});
    REQUIRE(tab->setProperty("searchAnchor", QVariant::fromValue(field)));
    ui.check_no_warnings();
}

TEST_CASE("The search field keeps the keyboard as its book suggestions close", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 2));
    laid_out(ui.window());
    QObject* tab = active_tab(panel);
    auto* w = ui.window();
    QObject* popup = tab->findChild<QObject*>(QStringLiteral("bookSuggestions"));
    REQUIRE(popup != nullptr);
    auto* books = popup->findChild<QQuickItem*>(QStringLiteral("bookSuggestionsList"));
    REQUIRE(books != nullptr);
    auto* search = panel->findChild<QQuickItem*>(QStringLiteral("librarySearch"));
    REQUIRE(search != nullptr);
    const auto shown = [&] { return popup->property("visible").toBool(); };
    const auto typed = [&] { return search->property("text").toString(); };
    QQuickItem* verses =
        list_view_of(panel, facade.bibles()->property("bibleVerses").value<QObject*>());
    REQUIRE(verses != nullptr);

    // Opened while a verse has the keyboard, then the field pressed: it is the
    // field's from there on, not the verse's again.
    click(w, centre_of(row_of(verses, 0)));
    REQUIRE_FALSE(search->hasActiveFocus());
    tab->setProperty("suggestions", QVariantList{QStringLiteral("John")});
    REQUIRE(shown());
    click(w, centre_of(search));
    CHECK(search->hasActiveFocus());
    tab->setProperty("suggestions", QVariantList{});
    REQUIRE_FALSE(shown());
    CHECK(search->hasActiveFocus());

    // A book picked with the mouse goes into the reference.
    type_text(w, QStringLiteral("Jo"));
    REQUIRE(shown());
    laid_out(w);
    QQuickItem* john = visible_text_under(books, QStringLiteral("John"));
    REQUIRE(john != nullptr);
    click(w, centre_of(john));
    CHECK_FALSE(shown());
    CHECK(typed() == QStringLiteral("John "));
    CHECK(search->hasActiveFocus());

    // Escape closes the list alone: the words stay.
    for (int i = 0; i < 3; ++i) {
        QTest::keyClick(w, Qt::Key_Backspace);
    }
    REQUIRE(shown());
    QTest::keyClick(w, Qt::Key_Escape);
    CHECK_FALSE(shown());
    CHECK(typed() == QStringLiteral("Jo"));
    CHECK(search->hasActiveFocus());
    ui.check_no_warnings();
}

TEST_CASE("Coming back to the Bibles tab does not open the book suggestions over the window's keys",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    auto* w = ui.window();
    w->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(w));
    QObject* panel = ui.find_component("LibraryPanel");
    const auto select_tab = [&](int tab) {
        REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, tab)));
        laid_out(w);
    };
    select_tab(2);
    REQUIRE(facade.library_show().live()->playBible(16, 20, true));
    QObject* tab = active_tab(panel);
    QObject* popup = tab->findChild<QObject*>(QStringLiteral("bookSuggestions"));
    REQUIRE(popup != nullptr);
    const auto shown = [&] { return popup->property("visible").toBool(); };
    auto* search = panel->findChild<QQuickItem*>(QStringLiteral("librarySearch"));
    REQUIRE(search != nullptr);
    click(w, centre_of(search));
    type_text(w, QStringLiteral("Jo"));
    REQUIRE(shown());

    select_tab(0);
    select_tab(2);
    REQUIRE(search->property("text").toString() == QStringLiteral("Jo"));
    CHECK_FALSE(shown());
    auto* program = facade.library_show().program();
    const int line = program->lineCursor();
    QTest::keyClick(w, Qt::Key_Right);
    CHECK(program->lineCursor() == line + 1);
    // Nor with another translation picked.
    REQUIRE(QMetaObject::invokeMethod(tab, "pickBible",
                                      Q_ARG(QVariant, facade.bibles()->property("selectedBibleId"))));
    CHECK_FALSE(shown());

    // Return in the field, and typing on, offer them.
    click(w, centre_of(search));
    QTest::keyClick(w, Qt::Key_Return);
    CHECK(shown());
    QTest::keyClick(w, Qt::Key_Escape);
    REQUIRE_FALSE(shown());
    type_text(w, QStringLiteral("h"));
    CHECK(shown());
    ui.check_no_warnings();
}

TEST_CASE("The arrow keys keep the highlighted book suggestion in sight", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 2));
    laid_out(ui.window());
    QObject* tab = active_tab(panel);
    auto* w = ui.window();
    auto* field = tab->property("searchAnchor").value<QQuickItem*>();
    REQUIRE(field != nullptr);
    click(w, centre_of(field));
    QObject* popup = tab->findChild<QObject*>(QStringLiteral("bookSuggestions"));
    REQUIRE(popup != nullptr);

    const auto books = [](const QString& name) {
        QVariantList out;
        for (int i = 0; i < 12; ++i) {
            out.push_back(name.arg(i));
        }
        return out;
    };
    tab->setProperty("suggestions", books(QStringLiteral("Book %1")));
    REQUIRE(QTest::qWaitFor([&] { return popup->property("opened").toBool(); }, 2000));
    auto* body = popup->findChild<QQuickItem*>(QStringLiteral("bookSuggestionsList"));
    REQUIRE(body != nullptr);
    const auto index = [&] { return tab->property("suggestIndex").toInt(); };
    const auto top = [&] { return body->property("contentY").toReal(); };
    const auto press = [&](Qt::Key key) {
        QTest::keyClick(w, key);
        QTest::qWait(30);
    };
    const auto highlighted_in_sight = [&] {
        const QString name = QStringLiteral("Book %1").arg(index());
        QQuickItem* row = visible_text_under(w->contentItem(), name);
        if (row == nullptr) {
            return false;
        }
        const QRectF at = body->mapRectFromItem(row, row->boundingRect());
        return at.top() >= 0 && at.bottom() <= body->height();
    };

    // Down to the last book, then back up to the first.
    for (int i = 1; i < 12; ++i) {
        press(Qt::Key_Down);
        CHECK(index() == i);
        CHECK(highlighted_in_sight());
    }
    CHECK(top() > 0);
    press(Qt::Key_Down);
    CHECK(index() == 11);
    for (int i = 10; i >= 0; --i) {
        press(Qt::Key_Up);
        CHECK(index() == i);
        CHECK(highlighted_in_sight());
    }
    CHECK(top() == 0);

    // Rows sliding under a mouse left on the list do not take the highlight.
    const QPointF middle = body->mapToScene(QPointF(body->width() / 2, body->height() / 2));
    QTest::mouseMove(w, middle.toPoint());
    QTest::qWait(30);
    int expected = index();
    while (expected < 11) {
        press(Qt::Key_Down);
        ++expected;
        CHECK(index() == expected);
        CHECK(highlighted_in_sight());
    }
    CHECK(top() > 0);

    // Moving the mouse takes the highlight to the row it is on.
    const QPoint higher = middle.toPoint() - QPoint(0, 46);
    QTest::mouseMove(w, higher);
    QTest::mouseMove(w, higher + QPoint(2, 0));
    const QPointF pointer(higher + QPoint(2, 0));
    REQUIRE(wait_until(
        [&] {
            QQuickItem* row =
                visible_text_under(w->contentItem(), QStringLiteral("Book %1").arg(index()));
            return index() < 11 && row != nullptr && row->contains(row->mapFromScene(pointer));
        },
        5000));

    // The wheel scrolling the list under a still mouse does take it: Return
    // must not accept a book scrolled out of sight.
    const qreal before_wheel = top();
    seventhslide::test::wheel(w, pointer, 120);
    // Scrolled, come to rest, and the row under the mouse highlighted.
    REQUIRE(QTest::qWaitFor(
        [&] {
            QQuickItem* row =
                visible_text_under(w->contentItem(), QStringLiteral("Book %1").arg(index()));
            return top() < before_wheel && !body->property("moving").toBool() && row != nullptr
                   && row->contains(row->mapFromScene(pointer));
        },
        2000));

    // Another list starts at its top.
    tab->setProperty("suggestions", books(QStringLiteral("Other %1")));
    QTest::qWait(30);
    CHECK(popup->property("opened").toBool());
    CHECK(top() == 0);
    ui.check_no_warnings();
}

TEST_CASE("Several kinds of library item dropped together land in order as one change",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const Library& lib = facade.lib;
    const auto folder = facade.media_repo()->folders(seventhslide::db::MediaKind::Image).create("Set");
    REQUIRE(facade.media_repo()->add_folder_item(seventhslide::db::MediaKind::Image, folder, "c.png"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("ServicePanel");
    const auto drop = [panel](const QVariantMap& payload, int at) {
        QVariant added;
        REQUIRE(QMetaObject::invokeMethod(panel, "applyLibAddPayload", Q_RETURN_ARG(QVariant, added),
                                          Q_ARG(QVariant, payload), Q_ARG(QVariant, at)));
        return added.toBool();
    };
    const QStringList before = rundown_titles(facade);
    QSignalSpy changed(facade.library_show().rundown(), &seventhslide::app::RundownController::liveChanged);

    CHECK(drop(payload_of("batch", "items",
                          {payload_of("songs", "songIds", {lib.songs[3], lib.songs[0]}),
                           payload_of("image_folder", "folderIds", {qint64{folder}}),
                           payload_of("image", "filenames", {QStringLiteral("b.png"), QStringLiteral("a.png")})}),
               1));
    QStringList expected = before;
    expected.insert(1, QStringLiteral("Delta"));
    expected.insert(2, QStringLiteral("Alpha"));
    expected.insert(3, QStringLiteral("c.png"));
    expected.insert(4, QStringLiteral("b.png"));
    expected.insert(5, QStringLiteral("a.png"));
    CHECK(rundown_titles(facade) == expected);
    CHECK(changed.count() == 1);

    // Nothing there to add: said to whoever dropped it, and nothing changes.
    CHECK_FALSE(drop(payload_of("songs", "songIds", {qint64{9999}}), 0));
    CHECK(rundown_titles(facade) == expected);
    CHECK(changed.count() == 1);
    ui.check_no_warnings();
}

TEST_CASE("Library toolbar on images", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 4));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list =
        list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    REQUIRE(list != nullptr);
    auto* w = ui.window();

    click(w, centre_of(row_of(list, 0)));
    click(w, centre_of(row_of(list, 1)), k_ctrl);
    const int before = facade.library_show().rundown()->items()->rowCount();
    call(panel, "toolAdd");
    REQUIRE(wait_until(
        [&] {
            const QString added = rundown_titles(facade).mid(before).join(' ');
            return added.contains(QStringLiteral("a.png")) && added.contains(QStringLiteral("b.png"));
        },
        5000));

    click(w, centre_of(row_of(list, 2)));
    REQUIRE(panel->property("canDelete").toBool());
    delete_confirmed(panel);
    REQUIRE(wait_until(
        [&] {
            return !facade.media_repo()->get_file(seventhslide::db::MediaKind::Image, "c.png").has_value()
                   && browser->property("selectedFilenames").toStringList().isEmpty();
        },
        5000));
    const auto kept = facade.media_repo()->get_file(seventhslide::db::MediaKind::Image, "d.png");
    REQUIRE(kept.has_value());
    CHECK(kept->library_visible);
    ui.check_no_warnings();
}

TEST_CASE("Edit on an image renames its title, and Import asks for the tab's own files",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 4));
    laid_out(ui.window());
    QObject* browser = active_tab(panel);

    // The prompt holds the title without its extension, which it keeps.
    REQUIRE(QMetaObject::invokeMethod(browser, "selectFile", Q_ARG(QVariant, QStringLiteral("b.png")),
                                      Q_ARG(QVariant, false)));
    REQUIRE(panel->property("canEdit").toBool());
    call(browser, "editSelected");
    QObject* prompt = opened(browser, "AppPromptDialog");
    CHECK(prompt->property("title").toString() == QStringLiteral("Rename image"));
    CHECK(prompt->property("value").toString() == QStringLiteral("b"));
    CHECK(prompt->property("suffix").toString() == QStringLiteral(".png"));
    REQUIRE(prompt->setProperty("value", QStringLiteral("Sunrise")));
    call(prompt, "submit");
    CHECK_FALSE(prompt->property("open").toBool());
    const auto file = facade.media_repo()->get_file(seventhslide::db::MediaKind::Image, "b.png");
    REQUIRE(file.has_value());
    CHECK(file->title() == "Sunrise.png");
    CHECK(browser->property("selectedFilenames").toStringList() == QStringList{QStringLiteral("b.png")});

    // A new folder has no extension to keep.
    call(browser, "newFolder");
    REQUIRE(prompt->property("open").toBool());
    CHECK(prompt->property("title").toString() == QStringLiteral("New folder"));
    CHECK(prompt->property("suffix").toString().isEmpty());
    call(prompt, "close");

    // The file chooser, made and not shown.
    QObject* chooser = OperatorUi::component_under(browser, "FileDialog");
    REQUIRE(chooser != nullptr);
    CHECK(chooser->property("title").toString() == QStringLiteral("Import images"));
    const auto filters = chooser->property("nameFilters").toStringList();
    REQUIRE(filters.size() == 2);
    CHECK(filters.front().startsWith(QStringLiteral("Images (*")));
    ui.check_no_warnings();
}

TEST_CASE("The Images tab's Convert offers Save as Freeform, and is that alone for a folder",
          "[ui][library-tools][convert]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const auto folder = facade.media_repo()
                            ->folders(seventhslide::db::MediaKind::Image)
                            .create("Backgrounds");
    REQUIRE(facade.media_repo()->add_folder_item(seventhslide::db::MediaKind::Image, folder, "c.png"));
    facade.refresh_library();
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 4));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list =
        list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    REQUIRE(list != nullptr);
    auto* w = ui.window();
    QQuickItem* convert = visible_button_under(w->contentItem(), QStringLiteral("convertButton"));
    REQUIRE(convert != nullptr);
    CHECK(convert->property("hint").toString() == QStringLiteral("Convert"));

    CHECK_FALSE(convert->isEnabled());
    QObject* menu = w->findChild<QObject*>(QStringLiteral("convertMenu"));
    REQUIRE(menu != nullptr);
    QSignalSpy save(panel, SIGNAL(requestSaveImagesAsFreeform(QVariant, QVariant, QString)));
    REQUIRE(save.isValid());

    // The folder is the first row, the files after it. A file: a menu of the
    // two ways.
    click(w, centre_of(row_of(list, 1)));
    REQUIRE(browser->property("selectedFilenames").toStringList().size() == 1);
    const QString file = browser->property("selectedFilename").toString();
    CHECK(panel->property("canConvert").toBool());
    CHECK(convert->isEnabled());
    click(w, centre_of(convert));
    CHECK(menu->property("visible").toBool());
    QStringList ways;
    for (const auto& choice : browser->property("convertChoices").toList()) {
        ways.push_back(choice.toMap().value(QStringLiteral("id")).toString());
    }
    CHECK(ways == QStringList{QStringLiteral("files"), QStringLiteral("freeform")});
    CHECK(save.isEmpty());
    REQUIRE(wait_until([&] { return menu->property("opened").toBool(); }, 5000));
    laid_out(w);
    auto* ways_shown = menu->property("contentItem").value<QQuickItem*>();
    REQUIRE(ways_shown != nullptr);
    QQuickItem* row = visible_text_under(ways_shown, QStringLiteral("Save as Freeform…"));
    REQUIRE(row != nullptr);
    click(w, centre_of(row));
    REQUIRE(wait_until([&] { return !menu->property("visible").toBool(); }, 5000));
    REQUIRE(save.size() == 1);
    CHECK(save.front().at(0).value<QVariant>().toStringList() == QStringList{file});
    CHECK(save.front().at(2).toString() == QFileInfo(file).completeBaseName() + QStringLiteral(" (edit)"));
    QObject* prompt = ui.built_component("SaveAsFreeformDialog");
    REQUIRE(prompt != nullptr);
    CHECK(prompt->property("open").toBool());
    REQUIRE(QMetaObject::invokeMethod(prompt, "close"));
    REQUIRE(wait_until([&] { return !prompt->property("open").toBool(); }, 5000));

    // A folder with a file: both, as one item.
    laid_out(w);
    click(w, centre_of(row_of(list, 0)));
    click(w, centre_of(row_of(list, 1)), Qt::ControlModifier);
    CHECK(convert->property("hint").toString() == QStringLiteral("Save as Freeform"));
    click(w, centre_of(convert));
    REQUIRE(save.size() == 2);
    CHECK(save.back().at(0).value<QVariant>().toStringList() == QStringList{file});
    CHECK(save.back().at(1).value<QVariant>().toList().size() == 1);
    REQUIRE(QMetaObject::invokeMethod(prompt, "close"));
    REQUIRE(wait_until([&] { return !prompt->property("open").toBool(); }, 5000));

    // A folder: Save as Freeform, at once, named for it.
    laid_out(w);
    click(w, centre_of(row_of(list, 0)));
    REQUIRE(browser->property("selectedFolderIds").toList().size() == 1);
    CHECK(convert->property("hint").toString() == QStringLiteral("Save as Freeform"));
    REQUIRE(convert->isEnabled());
    click(w, centre_of(convert));
    CHECK_FALSE(menu->property("visible").toBool());
    REQUIRE(save.size() == 3);
    CHECK(save.back().at(1).value<QVariant>().toList().size() == 1);
    CHECK(save.back().at(2).toString() == QStringLiteral("Backgrounds (edit)"));
    CHECK(prompt->property("open").toBool());
    // Accepted, it is a Freeform item with a slide for the folder's image.
    REQUIRE(QMetaObject::invokeMethod(prompt, "submit"));
    REQUIRE(wait_until([&] { return !facade.freeform_repo()->list_items().empty(); }, 5000));
    const auto items = facade.freeform_repo()->list_items();
    CHECK(std::ranges::any_of(items, [](const auto& item) { return item.name == "Backgrounds (edit)"; }));

    ui.check_no_warnings();
}

TEST_CASE("The Videos tab's Convert is for files, not folders", "[ui][library-tools][convert]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const auto folder =
        facade.media_repo()->folders(seventhslide::db::MediaKind::Video).create("Loops");
    facade.refresh_library();
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 3));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isVideo");
    CHECK(browser->property("convertChoices").toList().size() == 1);
    REQUIRE(QMetaObject::invokeMethod(browser, "selectFolder",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(folder)),
                                      Q_ARG(QVariant, false)));
    REQUIRE(browser->property("selectedEntryCount").toInt() == 1);
    CHECK_FALSE(panel->property("canConvert").toBool());
    CHECK(browser->property("convertHint").toString() == QStringLiteral("Convert"));
    ui.check_no_warnings();
}

TEST_CASE("Deleting an image still on its way says it goes everywhere", "[ui][library-tools][sync]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 4));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isImage");
    QQuickItem* list =
        list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Image));
    REQUIRE(list != nullptr);
    click(ui.window(), centre_of(row_of(list, 2)));
    const auto picked = browser->property("selectedFilename").toString();
    REQUIRE_FALSE(picked.isEmpty());

    // What the confirm asks.
    const auto asked = [&] {
        call(panel, "toolDelete");
        QObject* confirm = nullptr;
        REQUIRE(wait_until([&] { return (confirm = open_dialog(panel, "AppDialog")) != nullptr; }, 5000));
        const auto text = confirm->property("blurb").toString();
        call(confirm, "close");
        REQUIRE(wait_until([&] { return !confirm->property("open").toBool(); }, 5000));
        return text;
    };
    CHECK_FALSE(asked().contains(QStringLiteral("every computer")));

    using seventhslide::app::FileArrival;
    facade.media()->set_arrivals({{"images/" + picked.toStdString(), {FileArrival::State::Queued, 0, 0}}});
    const auto warned = asked();
    CHECK(warned.contains(QStringLiteral("delete this image")));
    CHECK(warned.contains(QStringLiteral("on its way")));
    CHECK(warned.contains(QStringLiteral("every computer")));
    // Asked, not done.
    QTest::qWait(10);  // time for a delete to come, which must not
    const auto still_there =
        facade.media_repo()->get_file(seventhslide::db::MediaKind::Image, picked.toStdString());
    REQUIRE(still_there.has_value());
    CHECK(still_there->library_visible);
    ui.check_no_warnings();
}

TEST_CASE("Library toolbar on audio", "[ui][library-tools][audio]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);  // a service is open
    const auto audio = facade.media_root() / "audio";
    std::filesystem::create_directories(audio);
    for (const char* name : {"hymn.mp3", "postlude.flac", "prelude.wav"}) {
        std::ofstream(audio / name) << name;
        facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Audio, name, name);
    }
    facade.refresh_library();
    facade.media()->setMediaViewMode(QStringLiteral("list"));

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 5)));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isAudio");
    REQUIRE(active_tab(panel) == browser);
    CHECK(browser->property("title").toString() == QStringLiteral("Audio"));
    QQuickItem* list =
        list_view_of(browser, facade.media()->browser(seventhslide::db::MediaKind::Audio));
    REQUIRE(list != nullptr);
    auto* w = ui.window();

    click(w, centre_of(row_of(list, 0)));
    CHECK(browser->property("selectedFilenames").toStringList()
          == QStringList{QStringLiteral("hymn.mp3")});
    CHECK(panel->property("canEdit").toBool());
    CHECK(panel->property("canDelete").toBool());

    // The Service button adds the file as an audio item.
    REQUIRE(panel->property("canAdd").toBool());
    const int before = facade.library_show().rundown()->items()->rowCount();
    call(panel, "toolAdd");
    REQUIRE(wait_until(
        [&] { return facade.library_show().rundown()->items()->rowCount() == before + 1; }, 5000));
    const auto added = facade.library_show().rundown()->items()->index(before, 0);
    CHECK(facade.library_show().rundown()->items()->data(added, seventhslide::app::ServiceItemModel::TitleRole).toString()
          == QStringLiteral("hymn.mp3"));
    CHECK(facade.library_show().rundown()->items()->data(added, seventhslide::app::ServiceItemModel::ItemTypeRole).toString()
          == QStringLiteral("audio"));

    // Opening a file plays it on the audio stack, sound only.
    REQUIRE(QMetaObject::invokeMethod(browser, "activateEntry",
                                      Q_ARG(QVariant, QStringLiteral("file")), Q_ARG(QVariant, -1),
                                      Q_ARG(QVariant, QStringLiteral("hymn.mp3")),
                                      Q_ARG(QVariant, false)));
    REQUIRE(wait_until(
        [&] {
            const auto& program = facade.library_show().session().focused_stack().program;
            return program.audio_mode_active() && program.playback().filename == "hymn.mp3"
                   && facade.library_show().program()->mediaTransport();
        },
        5000));
    CHECK_FALSE(facade.library_show().program()->videoMode());

    // A file a service plays is hidden when deleted, kept on disk; one that
    // none plays goes, both in one step.
    click(w, centre_of(row_of(list, 2)));
    click(w, centre_of(row_of(list, 0)), Qt::ControlModifier);
    REQUIRE(browser->property("selectedFilenames").toStringList()
            == (QStringList{QStringLiteral("prelude.wav"), QStringLiteral("hymn.mp3")}));
    delete_confirmed(panel);
    REQUIRE(wait_until(
        [&] {
            return !std::filesystem::exists(audio / "prelude.wav")
                   && facade.media()->browser(seventhslide::db::MediaKind::Audio)->rowCount() == 1
                   && browser->property("selectedFilenames").toStringList().isEmpty();
        },
        5000));
    CHECK(std::filesystem::exists(audio / "hymn.mp3"));
    ui.check_no_warnings();
}

TEST_CASE("A media tab's empty text goes when a file arrives in either view",
          "[ui][library-tools][audio]")
{
    for (const auto* mode : {"icons", "list"}) {
        INFO("view " << mode);
        const seventhslide::test::TempDir dir;
        DiskFacade facade(dir.path);
        facade.media()->setMediaViewMode(QString::fromLatin1(mode));
        OperatorUi ui(facade);
        QObject* panel = ui.find_component("LibraryPanel");
        REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 5)));
        REQUIRE(wait_until(
            [&] {
                return visible_text_under(ui.window()->contentItem(), QStringLiteral("No audio"))
                       != nullptr;
            },
            5000));
        (void)browser_of(panel, "isAudio");  // it is there
        auto* content = ui.window()->contentItem();

        const auto src = dir.path / "hymn.mp3";
        std::ofstream(src) << "x";
        (void)seventhslide::test::wait_for_import(
            *facade.media(),
            facade.media()->import_files(seventhslide::db::MediaKind::Audio,
                                         {QString::fromStdString(src.string())}));
        REQUIRE(wait_until(
            [&] {
                return facade.media()->browser(seventhslide::db::MediaKind::Audio)->rowCount() == 1
                       && visible_text_under(content, QStringLiteral("No audio")) == nullptr;
            },
            5000));
        ui.check_no_warnings();
    }
}

TEST_CASE("The Bibles tab stops saying none are imported once one is",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 2)));
    REQUIRE(wait_until(
        [&] {
            return visible_text_under(ui.window()->contentItem(), QStringLiteral("No Bibles imported"))
                   != nullptr;
        },
        5000));
    auto* content = ui.window()->contentItem();

    const seventhslide::model::BibleVerse verse{.book = "John", .chapter = 3, .verse_num = 16,
                                                .text = "For God so loved the world"};
    (void)facade.bible_repo()->import_bible("Test Bible", "", {verse});
    facade.bibles()->refresh_bibles();
    REQUIRE(wait_until(
        [&] { return visible_text_under(content, QStringLiteral("No Bibles imported")) == nullptr; },
        5000));
    ui.check_no_warnings();
}

TEST_CASE("The translation menu offers the Bibles switched on", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    auto& bibles = *facade.bibles();
    const auto alpha = facade.bible_repo()->import_bible("Alpha Bible", "", {});
    const auto beta = facade.bible_repo()->import_bible("Beta Bible", "", {});
    const auto gamma = facade.bible_repo()->import_bible("Gamma Bible", "", {});
    REQUIRE(bibles.setBibleEnabled(beta, false).isEmpty());
    OperatorUi ui(facade);
    REQUIRE(ui.find_component("LibraryPanel")->setProperty("tabIndex", 2));
    laid_out(ui.window());
    auto* content = ui.window()->contentItem();

    click(ui.window(), centre_of(visible_text_under(content, QStringLiteral("Alpha Bible"))));
    const auto rows = [&] { return seventhslide::test::visible_qml_items_of(content, "MenuItemRow"); };
    REQUIRE(wait_until([&] { return rows().size() == 2; }, 5000));
    CHECK(rows()[0]->property("label").toString() == QStringLiteral("Alpha Bible"));
    CHECK(rows()[0]->property("checked").toBool());
    CHECK(rows()[1]->property("label").toString() == QStringLiteral("Gamma Bible"));
    CHECK_FALSE(rows()[1]->property("checked").toBool());
    click(ui.window(), centre_of(rows()[1]));
    CHECK(bibles.selectedBibleId() == gamma);
    CHECK(wait_until([&] { return rows().isEmpty(); }, 5000));

    REQUIRE(bibles.setBibleEnabled(alpha, false).isEmpty());
    REQUIRE(bibles.setBibleEnabled(gamma, false).isEmpty());
    CHECK(wait_until(
        [&] { return visible_text_under(content, QStringLiteral("Every Bible is switched off")) != nullptr; }, 5000));
    ui.check_no_warnings();
}

TEST_CASE("Library toolbar on Freeform", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 1));
    laid_out(ui.window());
    auto* model = facade.freeformLibrary()->property("browser").value<QAbstractItemModel*>();
    REQUIRE(model != nullptr);
    REQUIRE(model->rowCount() == 0);

    // New: an untitled item, open in the editor.
    call(active_tab(panel), "createItem");
    REQUIRE(wait_until([&] { return model->rowCount() == 1 && facade.slideEdit()->active(); }, 5000));
    facade.slideEdit()->cancel();
    REQUIRE(wait_until([&] { return !facade.slideEdit()->active(); }, 5000));
    laid_out(ui.window());

    QQuickItem* list = list_view_of(browser_of(panel, "isFreeform"), model);
    REQUIRE(list != nullptr);
    click(ui.window(), centre_of(row_of(list, 0)));
    REQUIRE(panel->property("canDuplicate").toBool());
    call(active_tab(panel), "duplicateSelected");
    REQUIRE(wait_until([&] { return model->rowCount() == 2; }, 5000));

    // Both deleted from the tab.
    QObject* browser = browser_of(panel, "isFreeform");
    for (int r = 0; r < model->rowCount(); ++r) {
        REQUIRE(QMetaObject::invokeMethod(browser, "selectItem",
                                          Q_ARG(QVariant, model->data(model->index(r, 0), MediaBrowserModel::IdRole)),
                                          Q_ARG(QVariant, r > 0)));
    }
    // Both exported as images: counted, under the tab's glyph, the file
    // named for the tab.
    REQUIRE(QMetaObject::invokeMethod(browser, "exportChosen", Q_ARG(QVariant, QStringLiteral("images"))));
    QObject* ask = need_qml_object(browser, "ExportImagesDialog");
    CHECK(ask->property("open").toBool());
    CHECK(ask->property("subject").toString() == QStringLiteral("2 items"));
    CHECK(ask->property("detail").toString() == QStringLiteral("Freeform"));
    CHECK(ask->property("icon").toString() == QStringLiteral("freeform"));
    CHECK(ask->property("fileTitle").toString() == QStringLiteral("Freeform"));
    REQUIRE(QMetaObject::invokeMethod(ask, "close"));
    QVariant refused;
    REQUIRE(QMetaObject::invokeMethod(browser, "deleteSelected", Q_RETURN_ARG(QVariant, refused)));
    CHECK(refused.toString().isEmpty());
    CHECK(model->rowCount() == 0);
    ui.check_no_warnings();
}

// Convert on Videos: its dialog offers what the ffmpeg found can make.
TEST_CASE("Library toolbar on videos converts to what ffmpeg has encoders for",
          "[ui][library-tools][convert]")
{
    namespace fs = std::filesystem;
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const fs::path bin = dir.path / "bin";
    seventhslide::test::need_fake_tool(
        bin, "ffprobe",
        "echo '{\"streams\":[{\"codec_type\":\"video\",\"width\":1920,\"height\":1080},"
        "{\"codec_type\":\"audio\"}],\"format\":{\"duration\":\"2.0\"}}'");
    // It answers once it may: the dialog is looked at before and after.
    const fs::path may_answer = dir.path / "may-answer";
    seventhslide::test::need_fake_tool(
        bin, "ffmpeg",
        "n=0\nwhile [ \"$2\" = -encoders ] && [ ! -f '" + may_answer.generic_string()
            + "' ] && [ $n -lt 300 ]; do sleep 0.1; n=$((n+1)); done\n"
            + seventhslide::test::answer_encoders(
                seventhslide::test::encoder_listing({"libx264", "libx265", "libsvtav1"})));
    facade.tools()->set_search(
        {.path_env = bin.string(), .platform_id = seventhslide::test::tool_platform()});
    const fs::path clip = dir.path / "clip.mp4";
    std::ofstream{clip} << "source bytes";
    const auto imported = seventhslide::test::wait_for_import(
        *facade.media(),
        facade.media()->import_files(seventhslide::db::MediaKind::Video,
                                     {QString::fromStdString(clip.string())}, -1));
    REQUIRE(imported.value(QStringLiteral("ok")).toBool());
    const QString filename = imported.value(QStringLiteral("filenames")).toStringList().front();

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 3));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isVideo");
    REQUIRE(QMetaObject::invokeMethod(browser, "pick",
                                      Q_ARG(QVariant, QVariant(QStringLiteral("file:") + filename)),
                                      Q_ARG(QVariant, false)));
    REQUIRE(panel->property("canConvert").toBool());
    convert_by(active_tab(panel), "files");
    QTest::qWait(10);  // time for Convert to come on, which it must not yet
    QObject* dialog = ui.find_component("ConvertDialog");
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    std::ofstream{may_answer} << "yes";
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("acceptEnabled").toBool(); },
                            seventhslide::test::k_tool_wait_ms));
    // MP4 was to start with, and nothing in it can be made.
    CHECK(dialog->property("format").toString() == QStringLiteral("webm"));
    CHECK(dialog->property("missingEncoders").toStringList()
          == QStringList{"libx264", "libx265", "libsvtav1"});
    ui.check_no_warnings();
}

// Freeform's Import: the file is read, the window shows its items and where
// each of its outputs goes, and Import brings the item into the library.
TEST_CASE("Library toolbar on Freeform imports a Freeform file", "[ui][library-tools][freeform-files]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 1));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isFreeform");
    const auto has_choice = [](QObject* tab, const char* list, const QString& id) {
        for (const auto& c : tab->property(list).toList()) {
            if (c.toMap().value(QStringLiteral("id")).toString() == id) {
                return true;
            }
        }
        return false;
    };
    CHECK(has_choice(browser, "createChoices", QStringLiteral("importFile")));
    CHECK(has_choice(browser, "exportChoices", QStringLiteral("file")));

    // A file of one item, for this library's outputs.
    namespace ex = seventhslide::exchange;
    ex::BundleSource source;
    std::vector<std::string> ids;
    for (const auto& oc : facade.library_show().session().outputs()) {
        source.outputs.push_back({oc.id, oc.name, seventhslide::model::output_canvas(oc)});
        ids.push_back(oc.id);
    }
    source.items.push_back({"Welcome", {}, {}, seventhslide::freeform::make_document("Welcome", ids), {}});
    const auto file = dir.path / "Welcome.ssff";
    REQUIRE(ex::write_bundle(source, file, {}).ok);

    REQUIRE(QMetaObject::invokeMethod(browser, "freeformImportDialog"));
    QObject* window = need_qml_object(browser, "FreeformImportDialog");
    REQUIRE(QMetaObject::invokeMethod(window, "read", Q_ARG(QVariant, QUrl::fromLocalFile(QString::fromStdString(file.string())).toString())));
    REQUIRE(QTest::qWaitFor([&] { return window->property("open").toBool(); }, 10000));
    CHECK(window->property("items").toList().size() == 1);
    const auto mapping = window->property("mapping").toList();
    REQUIRE(mapping.size() == static_cast<qsizetype>(ids.size()));
    CHECK(mapping[0].toString().toStdString() == ids[0]);
    CHECK(window->property("acceptEnabled").toBool());

    auto* model = facade.freeformLibrary()->property("browser").value<QAbstractItemModel*>();
    REQUIRE(model != nullptr);
    const int before = model->rowCount();
    // Enter in the folder field imports, as Import does.
    auto* folder = window->findChild<QQuickItem*>(QStringLiteral("freeformImportFolder"));
    REQUIRE(folder != nullptr);
    QQuickItem* folder_input = nullptr;
    for (auto* item : folder->findChildren<QQuickItem*>()) {
        if (item->inherits("QQuickTextInput")) {
            folder_input = item;
        }
    }
    REQUIRE(folder_input != nullptr);
    folder_input->forceActiveFocus();
    REQUIRE(folder_input->hasActiveFocus());
    QTest::keyClick(ui.window(), Qt::Key_Return);
    CHECK(QTest::qWaitFor([&] { return model->rowCount() == before + 1; }, 10000));
    CHECK_FALSE(window->property("open").toBool());
    ui.check_no_warnings();
}

// What the Import window asks of a service's package: where it goes, and an
// output for its items, those that no output here fits first.
TEST_CASE("The Import window asks where a service and its items go", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 1));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isFreeform");
    REQUIRE(QMetaObject::invokeMethod(browser, "freeformImportDialog"));
    QObject* window = need_qml_object(browser, "FreeformImportDialog");
    auto* card = qobject_cast<QQuickItem*>(window);
    REQUIRE(card != nullptr);
    const auto shown = [&](const char* text) {
        return visible_text_under(card, QString::fromUtf8(text)) != nullptr;
    };

    const auto item = [](int index, const char* name, const char* refusal) {
        return QVariantMap{{"index", index}, {"name", QString::fromLatin1(name)}, {"preview", QString()},
                           {"refusal", QString::fromLatin1(refusal)}};
    };
    const QVariantList choices{QVariantMap{{"id", "a"}, {"name", "Main"}, {"size", QStringLiteral("1920×1080")}}};
    const QVariantMap main{{"name", "Projector"}, {"shape", "16:9"}, {"choices", choices}, {"suggested", "a"}};
    const QVariantMap wall{{"name", "Wall"}, {"shape", "32:9"}, {"choices", QVariantList{}}, {"suggested", ""}};
    const QVariantMap service{{"name", "Easter Sunday"}, {"notes", QStringList{"No stack."}}};
    QVariantMap summary{{"defaultFolderName", "Easter"},
                        {"items", QVariantList{item(0, "Welcome", ""), item(1, "Notices", "It is damaged.")}},
                        {"outputs", QVariantList{main, wall}},
                        {"notIncluded", QStringList{}},
                        {"service", service}};
    const auto show = [&] {
        REQUIRE(QMetaObject::invokeMethod(window, "show", Q_ARG(QVariant, summary)));
        laid_out(ui.window());
    };
    show();
    CHECK(shown("Service"));
    CHECK(shown("Easter Sunday"));
    CHECK(shown("1 of 2"));
    CHECK(shown("It is damaged."));
    CHECK(shown("No 32:9 output"));
    CHECK(shown("No stack."));
    const auto rows = window->property("outputRows").toList();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].toMap().value(QStringLiteral("place")).toInt() == 1);
    CHECK(rows[1].toMap().value(QStringLiteral("place")).toInt() == 0);

    // Both to begin with; the services alone need no folder.
    CHECK(window->property("addService").toBool());
    CHECK(window->property("addItems").toBool());
    auto* folder = window->findChild<QQuickItem*>(QStringLiteral("freeformImportFolder"));
    REQUIRE(folder != nullptr);
    CHECK(folder->isVisible());
    auto* add_to = window->findChild<QObject*>(QStringLiteral("freeformImportAddTo"));
    REQUIRE(add_to != nullptr);
    REQUIRE(QMetaObject::invokeMethod(add_to, "chosen", Q_ARG(int, 0)));
    CHECK(window->property("addService").toBool());
    CHECK_FALSE(window->property("addItems").toBool());
    CHECK_FALSE(folder->isVisible());
    REQUIRE(QMetaObject::invokeMethod(add_to, "chosen", Q_ARG(int, 1)));
    CHECK_FALSE(window->property("addService").toBool());
    CHECK(window->property("addItems").toBool());

    // Items need an output; the service without them needs none.
    CHECK(window->property("acceptEnabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(window, "choose", Q_ARG(QVariant, 0), Q_ARG(QVariant, QString())));
    CHECK_FALSE(window->property("acceptEnabled").toBool());
    CHECK(shown("Choose at least one output."));
    auto* ticks = window->findChild<QObject*>(QStringLiteral("freeformImportTicks"));
    REQUIRE(ticks != nullptr);
    REQUIRE(QMetaObject::invokeMethod(ticks, "setAll", Q_ARG(QVariant, false)));
    CHECK_FALSE(window->property("acceptEnabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(add_to, "chosen", Q_ARG(int, 2)));
    CHECK(window->property("acceptEnabled").toBool());

    // With no output here that fits, the service can come without its items.
    const char* const without = "Untick the items to import the service without them.";
    summary.insert(QStringLiteral("outputs"), QVariantList{wall});
    show();
    CHECK_FALSE(window->property("acceptEnabled").toBool());
    CHECK(shown(without));
    REQUIRE(QMetaObject::invokeMethod(add_to, "chosen", Q_ARG(int, 1)));
    CHECK_FALSE(shown(without));

    // Items that cannot come leave only the service to add.
    summary.insert(QStringLiteral("items"), QVariantList{item(0, "Notices", "It is damaged.")});
    show();
    CHECK(window->property("acceptEnabled").toBool());
    CHECK_FALSE(folder->isVisible());

    // Many outputs scroll with the rows above them; the card grows no taller.
    QVariantList many;
    for (int i = 0; i < 12; ++i) {
        many.push_back(main);
    }
    summary.insert(QStringLiteral("items"), QVariantList{item(0, "Welcome", ""), item(1, "Notices", "")});
    summary.insert(QStringLiteral("outputs"), many);
    show();
    auto* side = window->findChild<QQuickItem*>(QStringLiteral("freeformImportSide"));
    REQUIRE(side != nullptr);
    CHECK(side->height() < 480);
    CHECK(side->property("contentHeight").toDouble() > side->height());

    // One item alone is named, with no list to tick.
    summary.remove(QStringLiteral("service"));
    summary.insert(QStringLiteral("items"), QVariantList{item(0, "Welcome", "")});
    summary.insert(QStringLiteral("outputs"), QVariantList{main});
    show();
    CHECK(shown("Welcome"));
    CHECK(shown("Output"));
    CHECK_FALSE(ticks->property("visible").toBool());
    CHECK(window->property("acceptEnabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(window, "close"));
    ui.check_no_warnings();
}

// Switching tabs from the strip: a song search stays, a media search starts
// empty each time its tab shows, and the Bibles tab names its translation.
TEST_CASE("Library tab strip keeps and resets each tab's search", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);  // a Bible selected
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    const auto select_tab = [panel](int idx) {
        REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, idx)));
        QTest::qWait(10);
    };
    auto* songs = facade.library()->property("songs").value<QAbstractItemModel*>();
    auto* images = facade.media()->browser(seventhslide::db::MediaKind::Image);
    REQUIRE(songs != nullptr);
    REQUIRE(images != nullptr);
    const int all_songs = songs->rowCount();
    const int all_images = images->rowCount();
    REQUIRE(all_images > 0);

    select_tab(0);
    REQUIRE(active_tab(panel)->setProperty("search", QStringLiteral("Alpha")));
    CHECK(songs->rowCount() == 1);

    select_tab(4);
    CHECK(active_tab(panel)->property("search").toString().isEmpty());
    REQUIRE(active_tab(panel)->setProperty("search", QStringLiteral("no such image")));
    CHECK(images->rowCount() == 0);

    // Back on Songs the search is still there; the image search is not.
    select_tab(0);
    CHECK(active_tab(panel)->property("search").toString() == QStringLiteral("Alpha"));
    CHECK(songs->rowCount() == 1);
    CHECK(images->rowCount() == all_images);
    select_tab(4);
    CHECK(active_tab(panel)->property("search").toString().isEmpty());

    select_tab(2);
    CHECK(active_tab(panel)->property("translationLabel").toString()
          == facade.bibles()->property("selectedBibleName").toString());
    CHECK(all_songs > 1);
    ui.check_no_warnings();
}

TEST_CASE("Browser and Live are on the tab strip's second page; the tab showing is remembered",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);

    {
        OperatorUi ui(facade);
        auto* w = ui.window();
        laid_out(w);
        QObject* panel = ui.find_component("LibraryPanel");
        auto* strip = qobject_cast<QQuickItem*>(qml_object(panel, "PanelTabStrip"));
        REQUIRE(strip != nullptr);
        CHECK(strip->property("pageCount").toInt() == 2);
        CHECK(strip->property("page").toInt() == 0);
        CHECK(panel->property("tabIndex").toInt() == 0);
        // The strip on ``page`` and slid there.
        const auto turned_to = [&](int page) {
            return QTest::qWaitFor(
                [&] {
                    return strip->property("page").toInt() == page
                           && strip->property("slide").toDouble() == page;
                },
                5000);
        };

        // The arrow turns the page and opens nothing.
        auto* arrow = strip->findChild<QQuickItem*>(QStringLiteral("moreTabsArrow"));
        REQUIRE(arrow != nullptr);
        REQUIRE(arrow->isVisible());
        click(w, centre_of(arrow));
        CHECK(turned_to(1));
        CHECK(panel->property("tabIndex").toInt() == 0);

        // A tab on it opens like any other, with its own search and tools.
        QQuickItem* browser = visible_text_under(strip, QStringLiteral("Browser"));
        REQUIRE(browser != nullptr);
        click(w, centre_of(browser));
        REQUIRE(wait_until(
            [&] {
                return panel->property("tabIndex").toInt() == 6
                       && facade.libraryTabLayout()->shownTab() == QStringLiteral("browser");
            },
            5000));
        CHECK(active_tab(panel)->property("title").toString() == QStringLiteral("Browser"));
        CHECK(active_tab(panel)->property("searchPlaceholder").toString()
              == QStringLiteral("Search browser…"));
        CHECK(active_tab(panel)->property("offersCreate").toBool());
        CHECK_FALSE(panel->property("canAdd").toBool());

        // Back turns the page and leaves the tab open.
        auto* back = strip->findChild<QQuickItem*>(QStringLiteral("moreTabsBack"));
        REQUIRE(back != nullptr);
        click(w, centre_of(back));
        CHECK(turned_to(0));
        CHECK(panel->property("tabIndex").toInt() == 6);

        QQuickItem* songs = visible_text_under(strip, QStringLiteral("Songs"));
        REQUIRE(songs != nullptr);
        click(w, centre_of(songs));
        REQUIRE(wait_until(
            [&] {
                return panel->property("tabIndex").toInt() == 0
                       && facade.libraryTabLayout()->shownTab() == QStringLiteral("songs");
            },
            5000));

        // The page follows a tab opened another way.
        REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 7)));
        CHECK(turned_to(1));
        CHECK(facade.libraryTabLayout()->shownTab() == QStringLiteral("live"));
        ui.check_no_warnings();
    }

    // Kept on this computer, so a new session reads it.
    {
        SessionFacade again;
        CHECK(again.libraryTabLayout()->shownTab() == QStringLiteral("live"));
    }

    // The window opens on the tab remembered, on its page.
    {
        OperatorUi ui(facade, QStringLiteral("live"));
        QObject* panel = ui.find_component("LibraryPanel");
        CHECK(panel->property("tabIndex").toInt() == 7);
        CHECK(qml_object(panel, "PanelTabStrip")->property("page").toInt() == 1);
        ui.check_no_warnings();
    }
    // One it has no tab for (from a newer version, say) opens Songs.
    {
        OperatorUi ui(facade, QStringLiteral("nope"));
        QObject* panel = ui.find_component("LibraryPanel");
        CHECK(panel->property("tabIndex").toInt() == 0);
        ui.check_no_warnings();
    }
}

TEST_CASE("The tab strip pages by what fits, and no title runs into the next",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    auto* strip = qobject_cast<QQuickItem*>(qml_object(panel, "PanelTabStrip"));
    REQUIRE(strip != nullptr);

    const qreal min_w = strip->property("tabMinW").toReal();
    const qreal arrow_w = strip->property("arrowW").toReal();
    REQUIRE(min_w > 0);

    const auto places = [&] { return strip->property("places").toList(); };
    const auto page_of = [&](const QVariant& place) { return place.toMap()["page"].toInt(); };

    for (const qreal width : {600.0, 360.0, 240.0, 150.0, 100.0, 40.0}) {
        strip->setWidth(width);
        INFO("strip width " << width);
        const auto all = places();
        REQUIRE(all.size() == 8);
        int previous_page = 0;
        qreal previous_end = 0;
        int on_page = 0;
        for (const auto& place : all) {
            const auto p = place.toMap();
            const int page = p["page"].toInt();
            if (page != previous_page) {
                CHECK(page == previous_page + 1);
                previous_end = 0;
                on_page = 0;
            }
            ++on_page;
            CHECK(on_page <= 6);
            // Each page's tabs in a row, inside the strip, leaving its arrows.
            const qreal x = p["x"].toReal();
            const qreal end = x + p["width"].toReal();
            CHECK(x >= previous_end - 0.001);
            CHECK(x >= (page > 0 ? arrow_w : 0) - 0.001);
            CHECK(end <= width - (page < page_of(all.back()) ? arrow_w : 0) + 0.001);
            // Room for the title, whenever a page has room for a tab at all.
            if (width - 2 * arrow_w >= min_w) {
                CHECK(p["width"].toReal() >= min_w - 0.001);
            }
            previous_page = page;
            previous_end = end;
        }
    }

    // At the column's default width all six first tabs fit, the widest title
    // in bold whole, and Browser and Live are on the next page.
    strip->setWidth(360);
    const auto default_places = places();
    CHECK(page_of(default_places.at(5)) == 0);
    CHECK(page_of(default_places.at(6)) == 1);
    CHECK(page_of(default_places.at(7)) == 1);
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 1)));
    QQuickItem* freeform = visible_text_under(strip, QStringLiteral("Freeform"));
    REQUIRE(freeform != nullptr);
    laid_out(ui.window());
    CHECK_FALSE(freeform->property("truncated").toBool());
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 0)));

    // The narrower, the more pages; the open tab's page shows.
    strip->setWidth(100);
    const int pages = strip->property("pageCount").toInt();
    CHECK(pages > 2);
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 7)));
    CHECK(strip->property("page").toInt() == pages - 1);
    CHECK(strip->property("currentIndex").toInt() == 7);

    // Wide enough again, the page follows the tab back: it is not left past the end.
    strip->setWidth(400);
    CHECK(strip->property("page").toInt() == strip->property("pageCount").toInt() - 1);
    CHECK(strip->property("pageCount").toInt() == 2);

    // Arrows at the ends: none going back from the first page, none on from the last.
    auto* back = strip->findChild<QQuickItem*>(QStringLiteral("moreTabsBack"));
    auto* on = strip->findChild<QQuickItem*>(QStringLiteral("moreTabsArrow"));
    REQUIRE(back != nullptr);
    REQUIRE(on != nullptr);
    CHECK(back->isVisible());
    CHECK_FALSE(on->isVisible());
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 0)));
    CHECK_FALSE(back->isVisible());
    CHECK(on->isVisible());
    ui.check_no_warnings();
}

TEST_CASE("The service toolbar edits, deletes and adds a divider, then Live", "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    OperatorUi ui(facade);
    laid_out(ui.window());
    auto* toolbar = qobject_cast<QQuickItem*>(ui.find_component("ServiceToolbar"));
    REQUIRE(toolbar != nullptr);

    QStringList icons;
    const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
        for (QQuickItem* child : item->childItems()) {
            if (seventhslide::test::is_qml_type(child, "AppButton")) {
                icons.push_back(child->property("icon").toString());
            }
            walk(child);
        }
    };
    walk(toolbar);
    INFO(icons.join(QLatin1Char(',')).toStdString());
    // clock and exit are hidden outside a schedule.
    CHECK(icons == QStringList{"pen", "trash", "clock", "exit", "divider", "broadcast"});
    ui.check_no_warnings();
}

TEST_CASE("Settings arrange the Library's tabs: hide, reorder, and a hidden tab closes",
          "[ui][library-tools][settings]")
{
    seventhslide::test::ensure_qt_application();
    // QSettings outlives a test: another's strip must not be arranged by this.
    struct Forget {
        Forget() { forget(); }
        ~Forget() { forget(); }
        static void forget()
        {
            QSettings().remove(QStringLiteral("library/tabOrder"));
            QSettings().remove(QStringLiteral("library/hiddenTabs"));
            QSettings().remove(QStringLiteral("library/tabsShown"));
        }
    } const forget;
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);

    {
        OperatorUi ui(facade);
        QObject* panel = ui.find_component("LibraryPanel");
        QObject* dialog = ui.find_component("AppSettingsDialog");
        QObject* general = need_qml_object(dialog, "SettingsGeneralState");
        auto* strip = qobject_cast<QQuickItem*>(qml_object(panel, "PanelTabStrip"));
        REQUIRE(strip != nullptr);
        const auto titles = [&] { return strip->property("titles").toStringList(); };

        // Settings and the panel name the tabs alike, in the same default order.
        CHECK(titles()
              == QStringList{"Songs", "Freeform", "Bibles", "Videos", "Images", "Audio", "Browser",
                             "Live"});
        REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
        laid_out(ui.window());
        QStringList labelled;
        for (QQuickItem* row :
             seventhslide::test::visible_qml_items_of(qobject_cast<QQuickItem*>(dialog), "GroupRow")) {
            if (row->objectName() == QStringLiteral("libraryTabRow")) {
                labelled.push_back(row->property("labelText").toString());
            }
        }
        CHECK(labelled == titles());

        // Nothing changes until Save.
        REQUIRE(QMetaObject::invokeMethod(general, "toggleTab", Q_ARG(QVariant, "songs")));
        CHECK(general->property("hiddenTabs").toStringList() == QStringList{"songs"});
        CHECK(titles().first() == QStringLiteral("Songs"));
        CHECK(panel->property("tabIndex").toInt() == 0);

        // The tab showing was hidden: the strip's first takes over.
        general->setProperty("tabOrder", QStringList{"live", "bibles", "songs", "freeform",
                                                     "videos", "images", "audio", "browser"});
        REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
        REQUIRE(wait_until(
            [&] {
                return titles().first() == QStringLiteral("Live")
                       && facade.libraryTabLayout()->shownTab() == QStringLiteral("live");
            },
            5000));
        CHECK(titles()
              == QStringList{"Live", "Bibles", "Freeform", "Videos", "Images", "Audio", "Browser"});
        CHECK(active_tab(panel)->property("title").toString() == QStringLiteral("Live"));
        CHECK(strip->property("currentIndex").toInt() == 0);

        // A click on the strip opens the tab it shows, wherever that sits.
        QQuickItem* bibles = visible_text_under(strip, QStringLiteral("Bibles"));
        REQUIRE(bibles != nullptr);
        click(ui.window(), centre_of(bibles));
        REQUIRE(wait_until(
            [&] {
                return panel->property("activeTab").value<QObject*>()->property("title").toString()
                           == QStringLiteral("Bibles")
                       && strip->property("currentIndex").toInt() == 1;
            },
            5000));

        // A row moves by its tile, which shows its tab's own glyph; the switch
        // takes a real click. Nothing moves until Save.
        REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
        laid_out(ui.window());
        auto* sheet = qobject_cast<QQuickItem*>(dialog);
        auto* page = qobject_cast<QQuickItem*>(qml_object(dialog, "SettingsGeneralPanel"));
        REQUIRE(page != nullptr);
        page->setProperty("contentY", page->property("contentHeight").toReal() - page->height());
        laid_out(ui.window());
        std::vector<QQuickItem*> handles;
        QSet<QString> glyphs;
        for (QQuickItem* item : visible_items_of(sheet, "QQuickItem")) {
            if (item->objectName() == QStringLiteral("libraryTabHandle")) {
                handles.push_back(item);
                glyphs.insert(item->property("iconSource").toString());
                CHECK(item->property("text").toString().isEmpty());
            }
        }
        REQUIRE(handles.size() == 8);
        CHECK(glyphs.size() == 8);
        // Images, after the order above, dropped in the upper half of the row
        // before it.
        REQUIRE(general->property("tabOrder").toStringList().at(5) == QStringLiteral("images"));
        seventhslide::test::drag(ui.window(), centre_of(handles.at(5)),
                                 centre_of(handles.at(4)) - QPoint(0, 8));
        QTest::qWait(30);
        CHECK(general->property("tabOrder").toStringList()
              == QStringList{"live", "bibles", "songs", "freeform", "images", "videos", "audio",
                             "browser"});
        CHECK(titles()
              == QStringList{"Live", "Bibles", "Freeform", "Videos", "Images", "Audio", "Browser"});

        QQuickItem* switched = nullptr;
        for (QQuickItem* item : visible_items_of(sheet, "QQuickItem")) {
            if (item->objectName() == QStringLiteral("libraryTabToggle")) {
                switched = item;  // the last row's: Browser
            }
        }
        REQUIRE(switched != nullptr);
        click(ui.window(), centre_of(switched));
        REQUIRE(wait_until(
            [&] {
                return general->property("hiddenTabs").toStringList()
                       == QStringList{"songs", "browser"};
            },
            5000));
        REQUIRE(QMetaObject::invokeMethod(general, "toggleTab", Q_ARG(QVariant, "browser")));

        // How many show at once is one of as many choices as there are tabs.
        CHECK(general->property("tabsShown").toInt() == 6);
        CHECK(general->property("tabsShownOptions").toList().size() == 8);
        general->setProperty("tabsShown", 3);
        CHECK(strip->property("pageLimit").toInt() == 6);
        REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
        REQUIRE(wait_until(
            [&] {
                return facade.libraryTabLayout()->tabsShown() == 3
                       && strip->property("pageLimit").toInt() == 3;
            },
            5000));
        strip->setWidth(500);
        {
            const auto places = strip->property("places").toList();
            CHECK(places.at(2).toMap()["page"].toInt() == 0);
            CHECK(places.at(3).toMap()["page"].toInt() == 1);
        }
        // All of them, with room: one page and no arrow.
        REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
        CHECK(general->property("tabsShown").toInt() == 3);
        general->setProperty("hiddenTabs", QStringList{});
        general->setProperty("tabsShown", 8);
        REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
        REQUIRE(wait_until(
            [&] {
                return facade.libraryTabLayout()->tabsShown() == 8
                       && facade.libraryTabLayout()->hiddenTabs().isEmpty();
            },
            5000));
        strip->setWidth(500);
        CHECK(strip->property("pageCount").toInt() == 1);
        CHECK_FALSE(strip->findChild<QQuickItem*>(QStringLiteral("moreTabsArrow"))->isVisible());
        // And a narrow panel still shows fewer, whatever was asked for.
        strip->setWidth(220);
        CHECK(strip->property("pageCount").toInt() > 1);
        REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
        general->setProperty("hiddenTabs", QStringList{"songs"});
        REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
        REQUIRE(wait_until(
            [&] { return facade.libraryTabLayout()->hiddenTabs() == QStringList{"songs"}; }, 5000));

        // Hiding all but one: the last can't be switched off.
        REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
        for (const char* id : {"live", "bibles", "freeform", "videos", "images", "audio"}) {
            REQUIRE(QMetaObject::invokeMethod(general, "toggleTab", Q_ARG(QVariant, id)));
        }
        REQUIRE(QMetaObject::invokeMethod(general, "toggleTab", Q_ARG(QVariant, "browser")));
        CHECK(general->property("hiddenTabs").toStringList().size() == 7);
        REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
        REQUIRE(wait_until([&] { return titles() == QStringList{"Browser"}; }, 5000));
        CHECK(strip->property("pageCount").toInt() == 1);
        ui.check_no_warnings();
    }

    // Kept on this computer, and read by a new session.
    {
        SessionFacade again;
        CHECK(again.libraryTabLayout()->hiddenTabs().size() == 7);
        CHECK(again.libraryTabLayout()->tabOrder().first() == QStringLiteral("live"));
        CHECK(again.libraryTabLayout()->tabsShown() == 8);
    }

    // Nonsense kept for how many show at once is the default.
    QSettings().setValue(QStringLiteral("library/tabsShown"), 0);
    {
        SessionFacade again;
        CHECK(again.libraryTabLayout()->tabsShown() == 6);
    }

    // A tab it no longer knows is dropped; one it does not yet is added at the
    // end; all hidden shows them all. The window opens on the first if the one
    // remembered is hidden.
    facade.libraryTabLayout()->setTabOrder({"gone", "audio"});
    facade.libraryTabLayout()->setHiddenTabs({"songs"});
    {
        OperatorUi ui(facade, QStringLiteral("songs"));
        QObject* panel = ui.find_component("LibraryPanel");
        auto* strip = qml_object(panel, "PanelTabStrip");
        CHECK(strip->property("titles").toStringList()
              == QStringList{"Audio", "Freeform", "Bibles", "Videos", "Images", "Browser", "Live"});
        CHECK(active_tab(panel)->property("title").toString() == QStringLiteral("Audio"));
        ui.check_no_warnings();
    }
    // One still showing is remembered, wherever Songs has gone.
    {
        OperatorUi ui(facade, QStringLiteral("bibles"));
        QObject* panel = ui.find_component("LibraryPanel");
        CHECK(active_tab(panel)->property("title").toString() == QStringLiteral("Bibles"));
        CHECK(facade.libraryTabLayout()->shownTab() == QStringLiteral("bibles"));
        ui.check_no_warnings();
    }
    facade.libraryTabLayout()->setHiddenTabs({"songs", "freeform", "bibles", "videos", "images", "audio",
                                     "browser", "live"});
    {
        OperatorUi ui(facade);
        QObject* panel = ui.find_component("LibraryPanel");
        CHECK(qml_object(panel, "PanelTabStrip")->property("titles").toStringList().size() == 8);
        ui.check_no_warnings();
    }
}

TEST_CASE("Library toolbar on Browser: web pages are added, edited, filed and deleted",
          "[ui][library-tools][web]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    facade.media()->setMediaViewMode(QStringLiteral("list"));

    OperatorUi ui(facade);
    laid_out(ui.window());
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, 6)));
    laid_out(ui.window());
    QObject* browser = browser_of(panel, "isWeb");
    REQUIRE(active_tab(panel) == browser);
    CHECK(browser->property("title").toString() == QStringLiteral("Browser"));
    CHECK_FALSE(browser->property("offersConvert").toBool());
    auto* pages = facade.webLibrary()->browser();
    CHECK(pages->rowCount() == 0);

    // + opens the page dialog, empty; an address that is not one keeps Add off.
    call(active_tab(panel), "createItem");
    QObject* dialog = opened(browser, "WebPageDialog");
    dialog->setProperty("url", QStringLiteral("not an address"));
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    dialog->setProperty("url", QStringLiteral("example.com/countdown"));
    dialog->setProperty("name", QStringLiteral("Countdown"));
    REQUIRE(dialog->property("acceptEnabled").toBool());
    call(dialog, "submit");
    REQUIRE(wait_until(
        [&] {
            return pages->rowCount() == 1 && panel->property("canEdit").toBool()
                   && panel->property("canAdd").toBool();
        },
        5000));
    const auto first = pages->index(0);
    CHECK(pages->data(first, MediaBrowserModel::NameRole).toString() == QStringLiteral("Countdown"));
    const auto id = pages->data(first, MediaBrowserModel::IdRole).toLongLong();
    const auto stored = facade.webLibrary()->page(id);
    CHECK(stored.value(QStringLiteral("url")).toString()
          == QStringLiteral("https://example.com/countdown"));
    CHECK(stored.value(QStringLiteral("width")).toInt() == 1920);
    // The new page is selected, so Edit opens it, and Add puts it in the
    // service under its name.
    const int before = facade.library_show().rundown()->items()->rowCount();
    call(panel, "toolAdd");
    REQUIRE(wait_until([&] { return rundown_titles(facade).size() == before + 1; }, 5000));
    CHECK(rundown_titles(facade).last() == QStringLiteral("Countdown"));

    call(panel->property("activeTab").value<QObject*>(), "editSelected");
    REQUIRE(wait_until(
        [&] {
            return dialog->property("open").toBool()
                   && dialog->property("pageUid").toString() == stored.value(QStringLiteral("uid")).toString();
        },
        5000));
    CHECK(dialog->property("url").toString() == QStringLiteral("https://example.com/countdown"));
    dialog->setProperty("customSize", true);
    // Larger than 4K is allowed, with a warning of its cost.
    dialog->setProperty("pageWidth", 7680);
    dialog->setProperty("pageHeight", 4320);
    CHECK(dialog->property("acceptEnabled").toBool());
    CHECK(dialog->property("sizeHeavy").toBool());
    auto* heavy = dialog->findChild<QQuickItem*>(QStringLiteral("webPageHeavy"));
    REQUIRE(heavy != nullptr);
    CHECK(heavy->isVisible());
    dialog->setProperty("pageWidth", 3840);
    dialog->setProperty("pageHeight", 2160);
    CHECK_FALSE(dialog->property("sizeHeavy").toBool());
    dialog->setProperty("pageWidth", 1080);
    dialog->setProperty("pageHeight", 1920);
    dialog->setProperty("zoom", 150);
    // Enter in the size's last field saves, as Save does.
    auto* height = dialog->findChild<QQuickItem*>(QStringLiteral("webPageHeight"));
    REQUIRE(height != nullptr);
    REQUIRE(QMetaObject::invokeMethod(height, "focusInput"));
    REQUIRE(height->property("inputFocused").toBool());
    QTest::keyClick(ui.window(), Qt::Key_Return);
    REQUIRE(wait_until(
        [&] {
            const auto saved = facade.webLibrary()->page(id);
            return saved.value(QStringLiteral("width")).toInt() == 1080
                   && saved.value(QStringLiteral("height")).toInt() == 1920;
        },
        5000));
    const auto edited = facade.webLibrary()->page(id);
    CHECK(edited.value(QStringLiteral("zoom")).toDouble() == 1.5);
    CHECK(pages->rowCount() == 1);

    // Filed in a folder, and found there by a search for its address.
    const auto folder = facade.webLibrary()->createFolder(QStringLiteral("Screens"));
    REQUIRE(folder >= 0);

    // A folder goes into a service as its pages, one item each.
    const auto second = save_page(facade, QStringLiteral("example.com"));
    REQUIRE(QMetaObject::invokeMethod(browser, "selectFolder", Q_ARG(QVariant, QVariant(folder)),
                                      Q_ARG(QVariant, false)));
    CHECK(panel->property("canAdd").toBool());
    QVariant payload;
    REQUIRE(QMetaObject::invokeMethod(browser, "dragPayload", Q_RETURN_ARG(QVariant, payload)));
    CHECK(payload.toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("web_folder"));

    // A drag of two pages says how many move.
    REQUIRE(QMetaObject::invokeMethod(browser, "selectItem", Q_ARG(QVariant, QVariant(id)),
                                      Q_ARG(QVariant, false)));
    REQUIRE(QMetaObject::invokeMethod(browser, "selectItem", Q_ARG(QVariant, QVariant(second)),
                                      Q_ARG(QVariant, true)));
    // Not pressed in the view: no row of it is held (-1).
    REQUIRE(QMetaObject::invokeMethod(browser, "beginDragFrom", Q_ARG(QVariant, QStringLiteral("file")),
                                      Q_ARG(QVariant, QVariant(id)), Q_ARG(QVariant, QString()),
                                      Q_ARG(QVariant, -1)));
    REQUIRE(QMetaObject::invokeMethod(browser, "updateDragAt",
                                      Q_ARG(QVariant, QVariant::fromValue<QObject*>(browser)),
                                      Q_ARG(QVariant, 20), Q_ARG(QVariant, 20),
                                      Q_ARG(QVariant, QStringLiteral("Countdown"))));
    CHECK(browser->property("dragGhostLabel").toString() == QStringLiteral("2 items"));
    REQUIRE(QMetaObject::invokeMethod(browser, "clearDrag"));
    // Duplicated and deleted from the tab.
    const int had = pages->rowCount();
    REQUIRE(QMetaObject::invokeMethod(browser, "selectItem", Q_ARG(QVariant, QVariant(second)),
                                      Q_ARG(QVariant, false)));
    REQUIRE(QMetaObject::invokeMethod(browser, "duplicateSelected"));
    REQUIRE(pages->rowCount() == had + 1);
    qint64 copy = -1;
    for (int r = 0; r < pages->rowCount(); ++r) {
        const auto row = pages->data(pages->index(r), MediaBrowserModel::IdRole).toLongLong();
        if (pages->data(pages->index(r), MediaBrowserModel::KindRole).toString() == QStringLiteral("file")
            && row != id && row != second) {
            copy = row;
        }
    }
    REQUIRE(copy >= 0);
    REQUIRE(QMetaObject::invokeMethod(browser, "selectItem", Q_ARG(QVariant, QVariant(copy)),
                                      Q_ARG(QVariant, true)));
    QVariant refused;
    REQUIRE(QMetaObject::invokeMethod(browser, "deleteSelected", Q_RETURN_ARG(QVariant, refused)));
    CHECK(refused.toString().isEmpty());
    CHECK(pages->rowCount() == had - 1);
    CHECK(facade.webLibrary()->page(second).isEmpty());
    CHECK(facade.webLibrary()->moveItems({QVariant::fromValue<qint64>(id)}, folder).isEmpty());
    facade.webLibrary()->setFolder(folder);
    CHECK(browser->property("currentFolderId").toLongLong() == folder);
    browser->setProperty("search", QStringLiteral("countdown"));
    QTest::qWait(10);
    bool found = false;
    for (int r = 0; r < pages->rowCount(); ++r) {
        found = found || pages->data(pages->index(r), MediaBrowserModel::IdRole).toLongLong() == id;
    }
    CHECK(found);
    browser->setProperty("search", QString());

    // Opened (a double-click), the page goes live, and the Controller shows
    // it, its address above the buttons, and Reload and Previous in place of
    // the slide steps.
    facade.webLibrary()->thumbs().set_settle_ms(0);
    seventhslide::test::FakeWebRenderers renderers{facade};

    // The page has its thumbnail in the list once drawn.
    const auto thumb_of = [&] {
        for (int r = 0; r < pages->rowCount(); ++r) {
            if (pages->data(pages->index(r), MediaBrowserModel::IdRole).toLongLong() == id) {
                return pages->data(pages->index(r), MediaBrowserModel::ThumbUrlRole).toString();
            }
        }
        return QString();
    };
    REQUIRE(wait_until([&] { return !thumb_of().isEmpty(); }, 5000));
    CHECK(thumb_of().startsWith(QStringLiteral("file://")));

    REQUIRE(QMetaObject::invokeMethod(browser, "activateEntry", Q_ARG(QVariant, QStringLiteral("file")),
                                      Q_ARG(QVariant, QVariant(id)), Q_ARG(QVariant, QString()),
                                      Q_ARG(QVariant, false)));
    // One renderer for the outputs (the thumbnails have their own).
    REQUIRE(wait_until(
        [&] {
            auto* bar = seventhslide::test::program_well(ui.window())
                            ->findChild<QQuickItem*>(QStringLiteral("webAddress"));
            return facade.library_show().program()->webMode()
                   && facade.library_show().web_sources()->count() == 1 && bar != nullptr
                   && bar->isVisible()
                   && bar->property("text").toString() == QStringLiteral("https://example.com/countdown");
        },
        5000));
    auto* live_page = dynamic_cast<seventhslide::test::FakeWebRenderer*>(
        facade.library_show().web_sources()->renderer(facade.library_show().program()->webSource().toStdString()));
    REQUIRE(live_page != nullptr);
    QObject* content = ui.window();
    auto* preview = seventhslide::test::program_well(content)->findChild<QQuickItem*>(QStringLiteral("liveWebPreview"));
    REQUIRE(preview != nullptr);
    CHECK(preview->isVisible());
    const auto transport = [&ui](const char* action) {
        return visible_named(ui.window()->contentItem(), QStringLiteral("transport_") + QLatin1String(action));
    };
    CHECK(transport("prev") == nullptr);
    CHECK(transport("next") == nullptr);
    auto* address = seventhslide::test::program_well(content)->findChild<QQuickItem*>(QStringLiteral("webAddress"));
    REQUIRE(address != nullptr);
    auto* reload = transport("webReload");
    REQUIRE(reload != nullptr);
    // Each step drawn beside its word, as the web remote's are.
    CHECK_FALSE(reload->property("iconSource").toString().isEmpty());
    CHECK_FALSE(reload->property("iconAfter").toBool());
    click(ui.window(), centre_of(reload));
    CHECK(live_page->reloads_ == 1);

    // A link followed: the address follows it, and Previous goes back.
    auto* previous = transport("webBack");
    REQUIRE(previous != nullptr);
    CHECK_FALSE(previous->property("iconSource").toString().isEmpty());
    CHECK_FALSE(previous->isEnabled());
    live_page->follow(QUrl(QStringLiteral("https://example.com/next")));
    REQUIRE(wait_until(
        [&] {
            return address->property("text").toString() == QStringLiteral("https://example.com/next")
                   && previous->isEnabled();
        },
        5000));
    click(ui.window(), centre_of(previous));
    CHECK(address->property("text").toString() == QStringLiteral("https://example.com/countdown"));
    CHECK_FALSE(previous->isEnabled());

    // The page is left alone until clicked into: a pointer passing over it
    // is not the page's.
    QQuickItem* live_web = nullptr;
    for (auto* item : preview->findChildren<QQuickItem*>()) {
        if (QByteArray(item->metaObject()->className()).contains("LiveWebItem")) {
            live_web = item;
        }
    }
    REQUIRE(live_web != nullptr);
    REQUIRE(live_web->width() > 0);
    auto& inputs = live_page->inputs_;
    const auto heard = [&inputs](QEvent::Type type) {
        return std::ranges::any_of(inputs, [type](const auto& in) { return in.type == type; });
    };
    // (Hover is sent to the view itself: the test's window makes none of its own.)
    const QPointF over = live_web->mapToScene(QPointF(live_web->width() / 2, live_web->height() / 2));
    const auto hover_over = [&] {
        QHoverEvent move(QEvent::HoverMove, over, over, over);
        QCoreApplication::sendEvent(live_web, &move);
    };
    inputs.clear();
    hover_over();
    CHECK(inputs.empty());
    CHECK_FALSE(live_web->property("interacting").toBool());

    // The page is delivered its input in a window of its own, as the real
    // renderer's is: a click there must not take the click from the view here.
    QQuickWindow page_window;
    page_window.setGeometry(0, 0, 1080, 1920);
    struct PageArea : QQuickItem {
        int presses = 0;
        int releases = 0;
        PageArea() { setAcceptedMouseButtons(Qt::LeftButton); }
        void mousePressEvent(QMouseEvent* e) override
        {
            ++presses;
            e->accept();
        }
        void mouseReleaseEvent(QMouseEvent* e) override
        {
            ++releases;
            e->accept();
        }
    } page_area;
    page_area.setParentItem(page_window.contentItem());
    page_area.setSize(QSizeF(1080, 1920));
    live_page->page_window_ = &page_window;

    // The pointer is held as the windowing system would hold it.
    seventhslide::test::PointerHoldLog holds;
    facade.set_pointer_confinement(
        std::make_unique<seventhslide::test::FakePointerConfinement>(holds));
    const auto page_area_now = [live_web] {
        return live_web->mapRectToScene(QRectF(0, 0, live_web->width(), live_web->height()));
    };

    // The first click takes the page and goes no further; the tab on the
    // rim says how to give it back.
    click(ui.window(), centre_of(live_web));
    CHECK(live_web->property("interacting").toBool());
    CHECK(live_web->hasActiveFocus());
    CHECK_FALSE(heard(QEvent::MouseButtonPress));
    auto* tab = preview->findChild<QQuickItem*>(QStringLiteral("webPageTab"));
    REQUIRE(tab != nullptr);
    CHECK(tab->isVisible());
    const QString using_page = QStringLiteral("Using the page ·");
    CHECK(visible_text_under(tab, using_page) != nullptr);

    // While it is taken, the pointer is held on the page, and follows it
    // where the layout moves it.
    REQUIRE(holds.holds.size() == 1);
    CHECK(holds.holds[0].held);
    CHECK(holds.holds[0].window == ui.window());
    CHECK(holds.holds[0].area == page_area_now());
    const QSize window_size = ui.window()->size();
    const QRectF area_before = page_area_now();
    ui.window()->resize(window_size.width() - 160, window_size.height() - 80);
    REQUIRE(wait_until(
        [&] {
            return page_area_now() != area_before && holds.holds[0].moves >= 1
                   && holds.holds[0].area == page_area_now();
        },
        5000));
    const QRectF area_shrunk = page_area_now();
    const auto moves_shrunk = holds.holds[0].moves;
    ui.window()->resize(window_size);
    REQUIRE(wait_until(
        [&] {
            return page_area_now() != area_shrunk && holds.holds[0].moves > moves_shrunk
                   && holds.holds[0].area == page_area_now();
        },
        5000));

    // From then on a click lands on the same place on the page, press and
    // release both, and the keys go to the page, not to the app's shortcuts.
    inputs.clear();
    click(ui.window(), centre_of(live_web));
    const auto press = std::ranges::find_if(inputs, [](const auto& in) {
        return in.type == QEvent::MouseButtonPress;
    });
    REQUIRE(press != inputs.end());
    // The page is 1080 x 1920 (portrait, as edited above).
    CHECK(std::abs(press->at.x() - 540) < 4);
    CHECK(std::abs(press->at.y() - 960) < 4);
    CHECK(heard(QEvent::MouseButtonRelease));
    CHECK(page_area.presses == 1);
    CHECK(page_area.releases == 1);
    live_page->page_window_ = nullptr;
    QTest::keyClick(ui.window(), Qt::Key_B);
    CHECK(std::ranges::any_of(inputs, [](const auto& in) {
        return in.type == QEvent::KeyPress && in.key == Qt::Key_B;
    }));
    CHECK_FALSE(facade.library_show().live()->global_blank());

    // The pointer passing over the page, and leaving the view, it hears.
    inputs.clear();
    hover_over();
    QHoverEvent leave(QEvent::HoverLeave, QPointF(-1, -1), QPointF(-1, -1), over);
    QCoreApplication::sendEvent(live_web, &leave);
    CHECK(heard(QEvent::MouseMove));
    CHECK(heard(QEvent::Leave));

    // Escape alone is the page's (its pop-ups, a video's full screen).
    inputs.clear();
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK(live_web->property("interacting").toBool());
    CHECK(std::ranges::any_of(inputs, [](const auto& in) {
        return in.type == QEvent::KeyPress && in.key == Qt::Key_Escape;
    }));

    // Shift+Escape gives the page back (it is not the page's), and the page
    // loses the keys; it hears nothing more until clicked into again.
    inputs.clear();
    QTest::keyClick(ui.window(), Qt::Key_Escape, Qt::ShiftModifier);
    CHECK_FALSE(live_web->property("interacting").toBool());
    CHECK(heard(QEvent::FocusOut));
    CHECK((!tab->isVisible() || visible_text_under(tab, using_page) == nullptr));
    // Given back, the pointer goes where it likes.
    CHECK_FALSE(holds.holds[0].held);
    CHECK_FALSE(std::ranges::any_of(inputs, [](const auto& in) {
        return in.type == QEvent::KeyPress && in.key == Qt::Key_Escape;
    }));
    inputs.clear();
    hover_over();
    CHECK(inputs.empty());

    // So does a click anywhere else. (The page is portrait: there is room
    // beside it in the frame.)
    click(ui.window(), centre_of(live_web));
    REQUIRE(live_web->property("interacting").toBool());
    const QPointF beside = preview->mapToScene(QPointF(4, preview->height() / 2));
    REQUIRE_FALSE(live_web->contains(live_web->mapFromScene(beside)));
    click(ui.window(), beside.toPoint());
    CHECK_FALSE(live_web->property("interacting").toBool());
    CHECK_FALSE(holds.holds.back().held);

    // The system letting the pointer go (the person broke the hold) gives
    // the page back too.
    click(ui.window(), centre_of(live_web));
    REQUIRE(live_web->property("interacting").toBool());
    REQUIRE(holds.live != nullptr);
    holds.live->system_lets_go();
    REQUIRE(wait_until([&] { return !live_web->property("interacting").toBool(); }, 5000));

    // So does the page going out of sight: the pointer is never held over
    // nothing.
    click(ui.window(), centre_of(live_web));
    REQUIRE(live_web->property("interacting").toBool());
    REQUIRE(holds.holds.back().held);
    live_web->setVisible(false);
    CHECK_FALSE(live_web->property("interacting").toBool());
    CHECK_FALSE(holds.holds.back().held);
    facade.set_pointer_confinement(nullptr);

    // Deleted with the toolbar.
    REQUIRE(QMetaObject::invokeMethod(browser, "selectItem", Q_ARG(QVariant, QVariant(id)),
                                      Q_ARG(QVariant, false)));
    delete_confirmed(panel);
    REQUIRE(wait_until([&] { return facade.webLibrary()->page(id).isEmpty(); }, 5000));
    ui.check_no_warnings();
}

TEST_CASE("The controller's address bar sends the live page where it is typed",
          "[ui][library-tools][web]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    seventhslide::test::FakeWebRenderers renderers{facade};
    const auto countdown = save_page(facade, QStringLiteral("example.com/countdown"));
    const auto welcome = save_page(facade, QStringLiteral("example.com/welcome"));

    OperatorUi ui(facade);
    REQUIRE(QTest::qWaitForWindowExposed(ui.window()));
    auto* w = ui.window();
    w->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(w));
    REQUIRE(facade.library_show().live()->playWebPage(countdown));
    REQUIRE(wait_until(
        [&] {
            auto* bar = seventhslide::test::program_well(w)->findChild<QQuickItem*>(
                QStringLiteral("webAddress"));
            return bar != nullptr && bar->isVisible()
                   && bar->property("text").toString() == QStringLiteral("https://example.com/countdown");
        },
        5000));
    auto* live_page = dynamic_cast<seventhslide::test::FakeWebRenderer*>(
        facade.library_show().web_sources()->renderer(facade.library_show().program()->webSource().toStdString()));
    REQUIRE(live_page != nullptr);
    auto* address = seventhslide::test::program_well(w)->findChild<QQuickItem*>(QStringLiteral("webAddress"));
    REQUIRE(address != nullptr);
    const auto text = [address] { return address->property("text").toString(); };
    auto* problem = seventhslide::test::program_well(w)->findChild<QObject*>(QStringLiteral("webAddressProblem"));
    REQUIRE(problem != nullptr);
    const auto transport = [w](const char* action) {
        return visible_named(w->contentItem(), QStringLiteral("transport_") + QLatin1String(action));
    };
    auto* previous = transport("webBack");
    REQUIRE(previous != nullptr);
    const auto stack = facade.library_show().stacks()->focusedStackId();
    const auto& session = facade.library_show().session();

    // The first click takes the whole address, so what is typed replaces it,
    // and the keys typed are the bar's, not the app's shortcuts: an output's
    // number, B and F, with Shift or not, type, and the slide steps' keys do
    // nothing.
    click(w, centre_of(address));
    REQUIRE(address->hasActiveFocus());
    CHECK(address->property("selectedText").toString()
          == QStringLiteral("https://example.com/countdown"));
    type_text(w, QStringLiteral("example.org/1bf"));
    // A capital typed with Shift, as the keyboard sends it.
    QTest::keyClick(w, 'B', Qt::ShiftModifier);
    QTest::keyClick(w, 'F', Qt::ShiftModifier);
    CHECK(text() == QStringLiteral("example.org/1bfBF"));
    CHECK_FALSE(facade.library_show().live()->global_blank());
    CHECK_FALSE(facade.library_show().live()->global_freeze());
    CHECK_FALSE(session.stack_is_blank(stack.toStdString()));
    CHECK_FALSE(session.stack_is_frozen(stack.toStdString()));
    for (const auto key : {Qt::Key_Up, Qt::Key_Down, Qt::Key_PageUp, Qt::Key_PageDown}) {
        QTest::keyClick(w, key);
    }
    CHECK(address->hasActiveFocus());
    CHECK(text() == QStringLiteral("example.org/1bfBF"));

    // The page moving on meanwhile, or the stack blanked from elsewhere,
    // leaves what is typed.
    live_page->follow(QUrl(QStringLiteral("https://example.com/elsewhere")));
    REQUIRE(facade.library_show().stacks()->toggleStackBlank(stack));
    REQUIRE(facade.library_show().stacks()->toggleStackBlank(stack));
    QTest::qWait(10);
    CHECK(text() == QStringLiteral("example.org/1bfBF"));

    // So does going to another window (to copy an address from) and back.
    QWindow other;
    other.resize(200, 100);
    other.show();
    other.requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(&other));
    CHECK_FALSE(address->hasActiveFocus());
    CHECK(text() == QStringLiteral("example.org/1bfBF"));
    other.hide();
    w->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(w));
    CHECK(address->hasActiveFocus());
    CHECK(text() == QStringLiteral("example.org/1bfBF"));

    // Enter sends the page there, as a link followed there would: the bar
    // gives up the keys and shows where the page is, and Previous comes back.
    QTest::keyClick(w, Qt::Key_Return);
    REQUIRE(live_page->navigations_.size() == 1);
    CHECK(live_page->navigations_.back() == QUrl(QStringLiteral("https://example.org/1bfBF")));
    CHECK_FALSE(address->hasActiveFocus());
    CHECK(text() == QStringLiteral("https://example.org/1bfBF"));
    click(w, centre_of(previous));
    CHECK(text() == QStringLiteral("https://example.com/elsewhere"));
    click(w, centre_of(previous));
    CHECK(text() == QStringLiteral("https://example.com/countdown"));
    CHECK_FALSE(previous->isEnabled());

    // Enter with nothing typed only leaves the bar: the page is not loaded
    // again on the outputs.
    click(w, centre_of(address));
    REQUIRE(address->hasActiveFocus());
    QTest::keyClick(w, Qt::Key_Return);
    CHECK_FALSE(address->hasActiveFocus());
    CHECK(live_page->navigations_.size() == 1);
    CHECK(live_page->reloads_ == 0);

    // The page moving on before anything is typed: the bar shows where it
    // is, still all taken, so a paste would replace it.
    click(w, centre_of(address));
    REQUIRE(address->hasActiveFocus());
    live_page->follow(QUrl(QStringLiteral("https://example.com/next")));
    REQUIRE(wait_until(
        [&] {
            return text() == QStringLiteral("https://example.com/next")
                   && address->property("selectedText").toString()
                          == QStringLiteral("https://example.com/next");
        },
        5000));
    QTest::keyClick(w, Qt::Key_Escape);
    live_page->go_back();
    REQUIRE(wait_until([&] { return text() == QStringLiteral("https://example.com/countdown"); },
                       5000));

    // What is not an address is refused, kept to be put right, and says why;
    // Escape puts back where the page is.
    click(w, centre_of(address));
    REQUIRE(address->hasActiveFocus());
    type_text(w, QStringLiteral("two words"));
    QTest::keyClick(w, Qt::Key_Return);
    CHECK(live_page->navigations_.size() == 1);
    CHECK(address->hasActiveFocus());
    CHECK(text() == QStringLiteral("two words"));
    CHECK(problem->property("visible").toBool());
    CHECK(problem->property("text").toString().contains(QStringLiteral("web address")));
    QTest::keyClick(w, Qt::Key_Escape);
    CHECK_FALSE(address->hasActiveFocus());
    CHECK_FALSE(problem->property("visible").toBool());
    CHECK(text() == QStringLiteral("https://example.com/countdown"));

    // Working anything else (a transport button takes no keys) gives the
    // keys back to the app's shortcuts.
    click(w, centre_of(address));
    REQUIRE(address->hasActiveFocus());
    auto* reload = transport("webReload");
    REQUIRE(reload != nullptr);
    click(w, centre_of(reload));
    CHECK(live_page->reloads_ == 1);
    CHECK_FALSE(address->hasActiveFocus());
    QTest::keyClick(w, Qt::Key_B);
    CHECK(facade.library_show().live()->global_blank());
    QTest::keyClick(w, Qt::Key_B);
    CHECK_FALSE(facade.library_show().live()->global_blank());
    CHECK(text() == QStringLiteral("https://example.com/countdown"));

    // Another page going live drops what was typed for this one, so Enter
    // cannot send that page where this one was meant to go.
    click(w, centre_of(address));
    REQUIRE(address->hasActiveFocus());
    type_text(w, QStringLiteral("example.org"));
    REQUIRE(facade.library_show().live()->playWebPage(welcome));
    REQUIRE(wait_until(
        [&] {
            return !address->hasActiveFocus()
                   && text() == QStringLiteral("https://example.com/welcome");
        },
        5000));
    ui.check_no_warnings();
}

TEST_CASE("A page cued in Preview is worked in the Preview well, the live one left as it is",
          "[ui][library-tools][web][preview]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    seventhslide::test::FakeWebRenderers renderers{facade};
    const auto live_id = save_page(facade, QStringLiteral("example.com/live"));
    const auto cued_id = save_page(facade, QStringLiteral("example.com/cued"));
    const auto stack = facade.library_show().stacks()->focusedStackId();
    REQUIRE(facade.library_show().stacks()->setStackPreview(stack, true).isEmpty());

    OperatorUi ui(facade);
    REQUIRE(QTest::qWaitForWindowExposed(ui.window()));
    auto* w = ui.window();
    w->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(w));
    REQUIRE(facade.library_show().live()->playWebPage(live_id, /*live=*/true));
    REQUIRE(facade.library_show().live()->playWebPage(cued_id));
    REQUIRE(wait_until(
        [&] {
            auto* in_preview = w->findChild<QQuickItem*>(QStringLiteral("previewWell"));
            auto* bar = in_preview != nullptr
                            ? in_preview->findChild<QQuickItem*>(QStringLiteral("webAddress"))
                            : nullptr;
            return bar != nullptr && bar->isVisible()
                   && bar->property("text").toString() == QStringLiteral("https://example.com/cued");
        },
        5000));
    const auto page_of = [&](const seventhslide::app::SideView* view) {
        return dynamic_cast<seventhslide::test::FakeWebRenderer*>(
            facade.library_show().web_sources()->renderer(view->webSource().toStdString()));
    };
    auto* live_page = page_of(facade.library_show().program());
    auto* cued_page = page_of(facade.library_show().preview());
    REQUIRE(live_page != nullptr);
    REQUIRE(cued_page != nullptr);
    REQUIRE(live_page != cued_page);

    // The Preview well shows the cued page and its address.
    auto* well = w->findChild<QQuickItem*>(QStringLiteral("previewWell"));
    REQUIRE(well != nullptr);
    auto* picture = well->findChild<QQuickItem*>(QStringLiteral("liveWebPreview"));
    REQUIRE(picture != nullptr);
    CHECK(picture->isVisible());
    auto* address = well->findChild<QQuickItem*>(QStringLiteral("webAddress"));
    REQUIRE(address != nullptr);

    // An address typed there sends the cued page, and only it.
    click(w, centre_of(address));
    REQUIRE(address->hasActiveFocus());
    type_text(w, QStringLiteral("example.org"));
    QTest::keyClick(w, Qt::Key_Return);
    REQUIRE(cued_page->navigations_.size() == 1);
    CHECK(cued_page->navigations_.back() == QUrl(QStringLiteral("https://example.org")));
    CHECK(live_page->navigations_.empty());
    ui.check_no_warnings();
}

TEST_CASE("A marquee starts in the Live tab's padding, as in every library tab",
          "[ui][library-tools][live][selection]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    LiveTab live(facade, two_cameras);
    auto& [receivers, ui, panel, tab, list] = live;
    REQUIRE(wait_until([&] { return list->property("count").toInt() == 2; }, 5000));

    auto* w = ui.window();
    click(w, centre_of(row_of(list, 1)));
    REQUIRE(tab->property("selectedKeys").toList().size() == 1);
    // Below the list, in the padding round it (Style.wellPad, 6 px), up into
    // the first row: both rows.
    const QPoint padding = seventhslide::test::point_in(
        list, [](QSizeF size) { return QPointF(size.width() / 2, size.height() + 3); });
    seventhslide::test::drag(w, padding, centre_of(row_of(list, 0)));
    CHECK(tab->property("selectedKeys").toList().size() == 2);
    ui.check_no_warnings();
}

TEST_CASE("A library with no songs says so, whole and inside the list, and a search says nothing",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel->setProperty("tabIndex", 0));
    QObject* tab = need_qml_object(panel, "SongsTab");
    QQuickItem* list = list_view_of(panel, facade.library()->property("songs").value<QObject*>());
    REQUIRE(list != nullptr);
    REQUIRE(list->property("count").toInt() == 0);

    laid_out(ui.window());
    for (const auto& text : {QStringLiteral("No songs yet"), QStringLiteral("Use + to write or import one.")}) {
        INFO(text.toStdString());
        QQuickItem* line = visible_text_under(list, text);
        REQUIRE(line != nullptr);
        const QRectF shown = line->mapRectToItem(list, QRectF(QPointF(0, 0), line->size()));
        CHECK(QRectF(QPointF(0, 0), list->size()).contains(shown));
    }

    REQUIRE(empty_notes(ui, list) == 1);
    REQUIRE(tab->setProperty("search", QStringLiteral("no song has these words")));
    CHECK(empty_notes(ui, list) == 0);

    // The same with songs there for the search to pass over.
    seventhslide::model::Song song{.title = "Alpha", .lyrics = "[V1]\nLine"};
    (void)facade.song_repo()->insert(song);
    facade.refresh_library();
    REQUIRE(tab->setProperty("search", QString()));
    REQUIRE(list->property("count").toInt() == 1);
    REQUIRE(tab->setProperty("search", QStringLiteral("no song has these words")));
    REQUIRE(list->property("count").toInt() == 0);
    CHECK(empty_notes(ui, list) == 0);
    ui.check_no_warnings();
}

TEST_CASE("A media tab with nothing in it says so, and a search that finds nothing does not",
          "[ui][library-tools]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    const QString mode = GENERATE(QStringLiteral("icons"), QStringLiteral("list"));
    INFO(mode.toStdString());
    facade.media()->setMediaViewMode(mode);
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    const auto shown = [&](int index, const char* kind) {
        REQUIRE(QMetaObject::invokeMethod(panel, "selectTab", Q_ARG(QVariant, index)));
        auto* browser = qobject_cast<QQuickItem*>(browser_of(panel, kind));
        REQUIRE(browser != nullptr);
        REQUIRE(active_tab(panel) == browser);
        return browser;
    };

    // The library has no audio.
    QQuickItem* audio = shown(5, "isAudio");
    CHECK(empty_notes(ui, audio) == 1);
    REQUIRE(audio->setProperty("search", QStringLiteral("no such file")));
    CHECK(empty_notes(ui, audio) == 0);

    // It has images.
    QQuickItem* images = shown(4, "isImage");
    CHECK(empty_notes(ui, images) == 0);
    REQUIRE(images->setProperty("search", QStringLiteral("no such file")));
    REQUIRE(facade.media()->browser(seventhslide::db::MediaKind::Image)->rowCount() == 0);
    CHECK(empty_notes(ui, images) == 0);

    // A folder with nothing in it but ".." says so.
    const auto folder = facade.webLibrary()->createFolder(QStringLiteral("Screens"));
    REQUIRE(folder >= 0);
    QQuickItem* web = shown(6, "isWeb");
    CHECK(empty_notes(ui, web) == 0);
    REQUIRE(QMetaObject::invokeMethod(web, "enterFolder", Q_ARG(QVariant, QVariant::fromValue(folder))));
    CHECK(empty_notes(ui, web) == 1);
    CHECK(visible_text_under(web, QStringLiteral("No web pages in this folder")) != nullptr);
    REQUIRE(web->setProperty("search", QStringLiteral("no such page")));
    CHECK(empty_notes(ui, web) == 0);
    ui.check_no_warnings();
}

TEST_CASE("Library toolbar on Live: sources found are played and put in the service",
          "[ui][library-tools][live]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    LiveTab live(facade, two_cameras);
    auto& [receivers, ui, panel, tab, list] = live;
    CHECK(tab->property("title").toString() == QStringLiteral("Live"));
    // Showing, it looks for sources.
    CHECK(facade.liveLibrary()->searching());
    REQUIRE(list->property("count").toInt() == 2);

    // The search narrows the list; one that finds nothing leaves it empty,
    // with no note.
    tab->setProperty("search", QStringLiteral("no such source"));
    REQUIRE(wait_until([&] { return list->property("count").toInt() == 0; }, 5000));
    CHECK(empty_notes(ui, list) == 0);
    tab->setProperty("search", QStringLiteral("camera 2"));
    REQUIRE(wait_until([&] { return list->property("count").toInt() == 1; }, 5000));
    tab->setProperty("search", QString());
    // The list knows its rows at once and shows them at its next layout: until
    // then the first row is still the one the search left (Camera 2).
    REQUIRE(QTest::qWaitFor([&] {
        QQuickItem* first = nullptr;
        QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, first), Q_ARG(int, 0));
        return list->property("count").toInt() == 2 && first != nullptr
               && visible_text_under(first, QStringLiteral("STAGE (Camera 1)")) != nullptr;
    }, 5000));

    // A click selects; Service adds it.
    auto* w = ui.window();
    click(w, centre_of(row_of(list, 0)));
    CHECK(tab->property("selectedName").toString() == QStringLiteral("STAGE (Camera 1)"));
    REQUIRE(panel->property("canAdd").toBool());
    const int before = facade.library_show().rundown()->items()->rowCount();
    call(panel, "toolAdd");
    REQUIRE(wait_until([&] { return rundown_titles(facade).size() == before + 1; }, 5000));
    CHECK(rundown_titles(facade).last() == QStringLiteral("STAGE (Camera 1)"));

    // Ctrl adds a row to the selection, as on every library tab; Service adds
    // them all, in the list's order.
    click(w, centre_of(row_of(list, 1)), Qt::ControlModifier);
    CHECK(tab->property("selectedKeys").toList().size() == 2);
    call(panel, "toolAdd");
    REQUIRE(wait_until([&] { return rundown_titles(facade).size() == before + 3; }, 5000));
    CHECK(rundown_titles(facade).mid(before + 1)
          == QStringList{QStringLiteral("STAGE (Camera 1)"), QStringLiteral("STAGE (Camera 2)")});

    // Dragged onto the service, it is added there too.
    auto* service = qobject_cast<QQuickItem*>(ui.find_component("ServicePanel"));
    REQUIRE(service != nullptr);
    click(w, centre_of(row_of(list, 0)));
    seventhslide::test::drag(ui.window(), centre_of(row_of(list, 1)), centre_of(service));
    REQUIRE(rundown_titles(facade).size() == before + 4);
    // The row dragged, beside the one added above.
    CHECK(rundown_titles(facade).count(QStringLiteral("STAGE (Camera 2)")) == 2);
    CHECK_FALSE(facade.library_show().program()->liveSourceMode());  // dragged, not played

    // A double-click shows it live; the Controller shows its picture. The
    // rows stay the rows they were (the list is not made again, which would
    // scroll it to its top).
    const QPointer<QQuickItem> first_row = row_of(list, 0);
    QTest::mouseDClick(w, Qt::LeftButton, {}, centre_of(row_of(list, 1)));
    REQUIRE(wait_until([&] { return facade.library_show().program()->liveSourceMode(); }, 5000));
    CHECK(facade.library_show().session().focused_stack().program.scene_extras().live.value().source == "ndi:STAGE (Camera 2)");
    // Each row shows its thumbnail.
    const auto thumb_shown = [&](int at_row) {
        QQuickItem* shown_row = nullptr;
        QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, shown_row),
                                  Q_ARG(int, at_row));
        const QQuickItem* thumb = shown_row != nullptr
                                      ? shown_row->findChild<QQuickItem*>(QStringLiteral("liveThumb"))
                                      : nullptr;
        return thumb != nullptr && thumb->isVisible();
    };
    // Each a still, its preview stream closed once it gave one.
    REQUIRE(wait_until(
        [&] {
            return thumb_shown(0) && thumb_shown(1) && facade.liveLibrary()->previews() == 0
                   && !facade.liveLibrary()->thumbnail(QStringLiteral("ndi:STAGE (Camera 1)")).isNull()
                   && !facade.liveLibrary()->thumbnail(QStringLiteral("ndi:STAGE (Camera 2)")).isNull();
        },
        5000));
    REQUIRE(first_row != nullptr);
    CHECK(row_of(list, 0) == first_row.data());

    // The live one stops sending: its old still goes, until its picture is back.
    const auto on_air = std::ranges::find_if(receivers.made, [](const auto& r) { return !r.isNull(); });
    REQUIRE(on_air != receivers.made.end());
    REQUIRE(receivers.running() == 1);
    (*on_air)->lose();
    REQUIRE(wait_until([&] { return !thumb_shown(1); }, 5000));
    CHECK(list->property("count").toInt() == 2);
    CHECK(thumb_shown(0));
    (*on_air)->draw(QColor(Qt::blue));
    REQUIRE(wait_until([&] { return thumb_shown(1); }, 5000));

    // + adds a stream by its address; it is listed, and edited and forgotten
    // from the toolbar (found sources are neither).
    CHECK_FALSE(panel->property("canDelete").toBool());
    seventhslide::test::call(tab, "createChosen", QStringLiteral("stream"));
    QObject* dialog = opened(tab, "StreamDialog");
    dialog->setProperty("url", QStringLiteral("not a stream"));
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    dialog->setProperty("url", QStringLiteral("srt://stage.local:9000"));
    dialog->setProperty("name", QStringLiteral("Stage feed"));
    REQUIRE(dialog->property("acceptEnabled").toBool());
    call(dialog, "submit");
    REQUIRE(wait_until(
        [&] {
            return list->property("count").toInt() == 3
                   && tab->property("selectedName").toString() == QStringLiteral("Stage feed");
        },
        5000));
    CHECK(tab->property("selectedUrl").toString() == QStringLiteral("srt://stage.local:9000"));
    REQUIRE(panel->property("canDelete").toBool());
    CHECK(panel->property("canEdit").toBool());
    delete_confirmed(panel);
    REQUIRE(wait_until([&] { return list->property("count").toInt() == 2; }, 5000));
    // One receiver for the outputs (the tab's thumbnails have their own).
    REQUIRE(facade.library_show().live_sources()->count() == 1);
    auto* preview = seventhslide::test::program_well(w)->findChild<QQuickItem*>(QStringLiteral("liveSourcePreview"));
    REQUIRE(preview != nullptr);
    CHECK(preview->isVisible());
    // Its picture from the start (the receiver had one when it was made).
    CHECK(facade.library_show().live_sources()->frames().size() == 1);
    CHECK(facade.library_show().program()->liveSourceProblem().isEmpty());
    ui.check_no_warnings();
}

// An NDI source can leave the network while it is selected.
TEST_CASE("Library toolbar on Live: a source that is no longer found leaves the selection",
          "[ui][library-tools][live]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    auto found = std::make_shared<std::vector<seventhslide::model::LiveSource>>(two_cameras());
    LiveTab live(facade, [found] { return *found; });
    auto& [receivers, ui, panel, tab, list] = live;
    REQUIRE(list->property("count").toInt() == 2);
    auto* w = ui.window();
    click(w, centre_of(row_of(list, 0)));
    click(w, centre_of(row_of(list, 1)), Qt::ControlModifier);
    REQUIRE(tab->property("selectedKeys").toList().size() == 2);

    // One the search hides is still found, and stays selected.
    tab->setProperty("search", QStringLiteral("camera 1"));
    QTest::qWait(10);
    CHECK(tab->property("selectedKeys").toList().size() == 2);
    tab->setProperty("search", QString());
    REQUIRE(wait_until([&] { return list->property("count").toInt() == 2; }, 5000));

    // Camera 2 goes: Service adds the one left.
    found->pop_back();
    facade.liveLibrary()->refresh();
    REQUIRE(wait_until([&] { return list->property("count").toInt() == 1; }, 5000));
    REQUIRE(wait_until(
        [&] {
            return tab->property("selectedKeys").toList()
                   == QVariantList{QStringLiteral("ndi:STAGE (Camera 1)")};
        },
        5000));
    CHECK(tab->property("selectedName").toString() == QStringLiteral("STAGE (Camera 1)"));
    REQUIRE(panel->property("canAdd").toBool());
    const int before = facade.library_show().rundown()->items()->rowCount();
    call(panel, "toolAdd");
    REQUIRE(wait_until([&] { return rundown_titles(facade).size() == before + 1; }, 5000));
    CHECK(rundown_titles(facade).last() == QStringLiteral("STAGE (Camera 1)"));

    // Camera 1 goes too: there is nothing to add.
    found->clear();
    facade.liveLibrary()->refresh();
    REQUIRE(wait_until(
        [&] {
            return tab->property("selectedKeys").toList().isEmpty()
                   && !panel->property("canAdd").toBool();
        },
        5000));
    ui.check_no_warnings();
}

TEST_CASE("Library toolbar: New folder is in the create menu, and each tab exports its own way",
          "[ui][library-tools][export]")
{
    const seventhslide::test::TempDir dir;
    BuiltFacade facade(dir.path);
    facade.media()->setMediaViewMode(QStringLiteral("list"));
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    auto* w = ui.window();

    // Songs, Freeform, Bibles, Videos, Images, Audio, then Browser and Live.
    struct Expect {
        QStringList exports;
        bool folders;
    };
    const std::vector<Expect> tabs{
        {{"xml", "images", "sheets"}, false}, {{"images", "file"}, true}, {{"images"}, false}, {{"files"}, true},
        {{"files"}, true},          {{"files"}, true},  {{}, true},          {{}, false},
    };
    for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
        INFO("tab " << i);
        REQUIRE(panel->setProperty("tabIndex", i));
        laid_out(w);
        QObject* tab = active_tab(panel);
        QStringList exports;
        for (const auto& choice : tab->property("exportChoices").toList()) {
            exports.push_back(choice.toMap().value(QStringLiteral("id")).toString());
        }
        CHECK(exports == tabs[static_cast<std::size_t>(i)].exports);
        CHECK(tab->property("offersExport").toBool() == !exports.isEmpty());
        CHECK(tab->property("offersNewFolder").toBool() == tabs[static_cast<std::size_t>(i)].folders);
    }

    // Images: + opens a menu of its one way in, and New folder.
    REQUIRE(panel->setProperty("tabIndex", 4));
    laid_out(w);
    QObject* create_menu = ui.window()->findChild<QObject*>(QStringLiteral("createMenu"));
    REQUIRE(create_menu != nullptr);
    auto* create_button = create_menu->property("anchorItem").value<QQuickItem*>();
    REQUIRE(create_button != nullptr);
    click(w, centre_of(create_button));
    CHECK(create_menu->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(create_menu, "close"));
    REQUIRE(wait_until([&] { return !create_menu->property("visible").toBool(); }, 5000));

    // Export waits for a selection; Songs' images ask which output first.
    REQUIRE(panel->setProperty("tabIndex", 0));
    laid_out(w);
    QObject* songs = active_tab(panel);
    CHECK_FALSE(songs->property("canExport").toBool());
    QQuickItem* list = list_view_of(panel, facade.library()->property("songs").value<QObject*>());
    REQUIRE(list != nullptr);
    click(w, centre_of(row_of(list, 0)));
    REQUIRE(songs->property("canExport").toBool());
    REQUIRE(QMetaObject::invokeMethod(songs, "exportChosen", Q_ARG(QVariant, QStringLiteral("images"))));
    QObject* ask = opened(songs, "ExportImagesDialog");
    CHECK(ask->property("fileTitle").toString() == QStringLiteral("Alpha"));
    CHECK(ask->property("subject").toString() == QStringLiteral("Alpha"));
    CHECK(ask->property("detail").toString() == QStringLiteral("Song"));
    CHECK(ask->property("icon").toString() == QStringLiteral("tile/song"));
    REQUIRE(QMetaObject::invokeMethod(ask, "close"));

    // Sheets to print ask whether to print chords, in which order and, for
    // several songs, into how many files.
    REQUIRE(QMetaObject::invokeMethod(songs, "exportChosen", Q_ARG(QVariant, QStringLiteral("sheets"))));
    QObject* sheets = opened(songs, "ExportSongSheetsDialog");
    CHECK(sheets->property("fileTitle").toString() == QStringLiteral("Alpha"));
    CHECK(sheets->property("songCount").toInt() == 1);
    QVariant options;
    REQUIRE(QMetaObject::invokeMethod(sheets, "options", Q_RETURN_ARG(QVariant, options)));
    const auto chosen = options.toMap();
    CHECK(chosen.value(QStringLiteral("order")).toString() == QStringLiteral("listed"));
    CHECK_FALSE(chosen.value(QStringLiteral("separate")).toBool());
    REQUIRE(QMetaObject::invokeMethod(sheets, "close"));

    // A song's arrangements: the one it plays now first, as its own play
    // order; one without a name is the default. One picked by id is not kept
    // for the next export.
    const QVariantMap arranged{
        {QStringLiteral("chords"), true},
        {QStringLiteral("arranged"), true},
        {QStringLiteral("arrangements"),
         QVariantList{
             QVariantMap{{QStringLiteral("id"), QStringLiteral("a1")}, {QStringLiteral("name"), QString()},
                         {QStringLiteral("active"), false}},
             QVariantMap{{QStringLiteral("id"), QStringLiteral("a2")}, {QStringLiteral("name"), QStringLiteral("Short")},
                         {QStringLiteral("active"), true}},
         }},
    };
    const auto open_arranged = [&] {
        REQUIRE(QMetaObject::invokeMethod(sheets, "openFor", Q_ARG(QVariant, QStringLiteral("Alpha")),
                                          Q_ARG(QVariant, QStringLiteral("Alpha")), Q_ARG(QVariant, arranged),
                                          Q_ARG(QVariant, 1)));
    };
    open_arranged();
    QStringList values;
    QStringList labels;
    for (const auto& option : sheets->property("orderOptions").toList()) {
        values << option.toMap().value(QStringLiteral("value")).toString();
        labels << option.toMap().value(QStringLiteral("label")).toString();
    }
    CHECK(values == QStringList{QStringLiteral("listed"), QStringLiteral("arranged:"), QStringLiteral("arranged:a1")});
    CHECK(labels.at(1) == QStringLiteral("Arrangement: Short"));
    CHECK(labels.at(2) == QStringLiteral("Arrangement: Default"));
    sheets->setProperty("order", QStringLiteral("arranged:a1"));
    REQUIRE(QMetaObject::invokeMethod(sheets, "close"));
    open_arranged();
    CHECK(sheets->property("order").toString() == QStringLiteral("arranged:"));
    REQUIRE(QMetaObject::invokeMethod(sheets, "close"));
    ui.check_no_warnings();
}
