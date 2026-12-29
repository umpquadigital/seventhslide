// Services, songs and Bibles through the facade (LibraryController,
// BibleLibraryController).

#include "rundown_adds.hpp"
#include "session_facade_fixture.hpp"
#include "db_test_helpers.hpp"
#include "file_test_helpers.hpp"
#include "library_models.hpp"
#include "refusals.hpp"
#include "row_signals.hpp"
#include "row_values.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/music/transpose.hpp>
#include <seventhslide/sync/changed.hpp>

#include <QAbstractItemModel>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QSqlQuery>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide::test::facade;
using namespace seventhslide::test::rundown_adds;

namespace {

using seventhslide::app::BibleLibraryController;
using seventhslide::app::LibraryController;
using seventhslide::app::SongListModel;
using seventhslide::test::cell;
using seventhslide::test::role_values;
using seventhslide::test::RowSignals;
using seventhslide::test::values_of;
using seventhslide::test::wait_for_reply;

QVariantMap import_songs(LibraryController& library, const QStringList& paths)
{
    return wait_for_reply<QVariantMap>(library, &LibraryController::songsImported, library.importSongs(paths));
}

QVariantList read_song_files(LibraryController& library, const QStringList& paths)
{
    return wait_for_reply<QVariantList>(library, &LibraryController::songFilesRead, library.readSongFiles(paths));
}

QVariantMap import_bible(BibleLibraryController& bibles, const QString& path)
{
    return wait_for_reply<QVariantMap>(bibles, &BibleLibraryController::bibleImported, bibles.importBible(path));
}

/// All the song list shows, a line a row, then all that some searches find: by
/// title, topic, key and lyrics.
QStringList song_list(const SongListModel& songs)
{
    QStringList out;
    for (int row = 0; row < songs.rowCount(); ++row) {
        QStringList shown;
        for (const auto role : songs.roleNames().keys()) {
            shown.push_back(cell(songs, row, role).toString());
        }
        out.push_back(shown.join(QLatin1Char('|')));
    }
    for (const auto* query : {"", "how sweet", "worship", "d", "morning"}) {
        for (const auto& found : songs.search(QString::fromUtf8(query))) {
            out.push_back(QStringLiteral("%1: %2|%3|%4|%5")
                              .arg(QString::fromUtf8(query), QString::number(found.id), found.title,
                                   found.authors, found.matched_line));
        }
    }
    return out;
}

/// A ProPresenter 7 file in ``dir``: a format the app knows and does not support.
std::filesystem::path unreadable_pro(const std::filesystem::path& dir)
{
    const auto file = dir / "Sunday.pro";
    seventhslide::test::write_file(file, std::string("\x0a\x05hi\0\x12", 6));
    return file;
}

/// Save a new song, as the song editor does; its id.
qint64 create_song(SessionFacade& facade, const QString& title, const QString& lyrics,
                   const QString& verse_order, const QVariantMap& meta = {})
{
    const auto created = facade.library()->createSong(title, lyrics, verse_order, meta);
    INFO(title.toStdString() << ": " << created.value(QStringLiteral("error")).toString().toStdString());
    REQUIRE_FALSE(created.contains(QStringLiteral("error")));
    const auto id = created.value(QStringLiteral("songId")).toLongLong();
    REQUIRE(id > 0);
    return id;
}

/// Open a new service with one item, the song ``song_id``; the item's id.
qint64 in_new_service(SessionFacade& facade, qint64 song_id)
{
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(add_song(*facade.library_show().rundown(), song_id));
    const auto item_id = rundown_row(facade, 0, ServiceItemModel::ItemIdRole).toLongLong();
    REQUIRE(item_id > 0);
    return item_id;
}

/// An output's entry in a theme map that picks ``theme`` and ``bg`` for songs.
QVariantMap song_picks(const QString& theme, const QString& bg)
{
    return in_category(QStringLiteral("song"),
                       {{QStringLiteral("theme"), theme}, {QStringLiteral("bg"), bg}});
}

/// What ``output`` picks for songs in ``theme_map``: its ``field``, "theme" or
/// "bg".
QString song_pick(const QVariantMap& theme_map, const char* output, const char* field)
{
    return theme_map.value(QString::fromLatin1(output))
        .toMap()
        .value(QStringLiteral("song"))
        .toMap()
        .value(QString::fromLatin1(field))
        .toString();
}

}  // namespace

using seventhslide::db::MediaKind;
using seventhslide::app::refusal;

TEST_CASE("SessionFacade service dividers add / rename", "[app][divider]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Sections")) > 0);

    const auto id_a = insert_song(facade, "Alpha", "[V1]\nOne");
    const auto id_b = insert_song(facade, "Beta", "[V1]\nTwo");
    facade.library()->refresh_songs();

    REQUIRE(add_song(*facade.library_show().rundown(), static_cast<qint64>(id_a)));
    REQUIRE(facade.library_show().rundown()->addDivider(QStringLiteral("Worship")));
    REQUIRE(add_song(*facade.library_show().rundown(), static_cast<qint64>(id_b)));
    REQUIRE(facade.library_show().rundown()->items()->rowCount() == 3);

    REQUIRE(rundown_row(facade, 1, ServiceItemModel::ItemTypeRole).toString() == QStringLiteral("divider"));
    REQUIRE(rundown_row(facade, 1, ServiceItemModel::TitleRole).toString() == QStringLiteral("Worship"));

    const auto div_id = rundown_row(facade, 1, ServiceItemModel::ItemIdRole).toLongLong();
    REQUIRE(facade.library_show().rundown()->setDivider(div_id, QStringLiteral("Message"), {}).isEmpty());
    REQUIRE(rundown_row(facade, 1, ServiceItemModel::TitleRole).toString() == QStringLiteral("Message"));

    // How its section plays: what is not sent is kept, and a time is held
    // within its limits.
    auto* rundown = facade.library_show().rundown();
    REQUIRE(rundown->setDivider(div_id, QStringLiteral("Message"),
                                {{QStringLiteral("advanceMs"), 12000},
                                 {QStringLiteral("loop"), true},
                                 {QStringLiteral("playNext"), true}})
                .isEmpty());
    REQUIRE(rundown->setDivider(div_id, QStringLiteral("Message"), {{QStringLiteral("advanceMs"), 1}}).isEmpty());
    const auto kept = rundown->divider(div_id);
    CHECK(kept.value(QStringLiteral("title")).toString() == QStringLiteral("Message"));
    CHECK(kept.value(QStringLiteral("advanceMs")).toInt() == seventhslide::model::k_section_advance_min_ms);
    CHECK(kept.value(QStringLiteral("loop")).toBool());
    CHECK(kept.value(QStringLiteral("playNext")).toBool());
    // A new divider's: the defaults.
    CHECK(rundown->divider(-1).value(QStringLiteral("advanceMs")).toInt() == seventhslide::model::k_section_advance_ms);

    // Empty title falls back to "Section".
    REQUIRE(facade.library_show().rundown()->addDivider(QString()));
    REQUIRE(rundown_row(facade, 3, ServiceItemModel::TitleRole).toString() == QStringLiteral("Section"));

    // It never goes live.
    CHECK_FALSE(facade.library_show().live()->selectServiceItem(1));
    CHECK_FALSE(rundown_row(facade, 1, ServiceItemModel::SelectedRole).toBool());
}

TEST_CASE("SessionFacade resolveBibleRef + rename/delete", "[app][bible]")
{
    MemoryFacade facade;

    using seventhslide::model::BibleVerse;
    std::vector<BibleVerse> verses{
        {.book = "John", .chapter = 3, .verse_num = 16, .text = "For God so loved"},
        {.book = "John", .chapter = 3, .verse_num = 17, .text = "For God sent not"},
        {.book = "John", .chapter = 3, .verse_num = 18, .text = "He that believeth on him"},
        {.book = "Revelation", .chapter = 1, .verse_num = 1, .text = "The Revelation of Jesus Christ"},
    };
    const auto bible_id = facade.bible_repo()->import_bible("KJV", "", verses);
    facade.refresh_library();
    REQUIRE(facade.bibles()->selectBible(static_cast<qint64>(bible_id)));

    auto hit = facade.bibles()->resolveBibleRef(QStringLiteral("John 3:16-17"));
    REQUIRE(hit.value(QStringLiteral("success")).toBool());
    REQUIRE(facade.bibles()->selectedBibleBook() == QStringLiteral("John"));
    REQUIRE(facade.bibles()->selectedBibleChapter() == 3);
    REQUIRE(hit.value(QStringLiteral("verse_start")).toInt() == 16);
    REQUIRE(hit.value(QStringLiteral("verse_end")).toInt() == 17);
    REQUIRE(facade.bibles()->bibleVerses()->rowCount() == 2);
    REQUIRE(facade.library_show().live()->playBible(16, 17));
    REQUIRE(facade.library_show().session().focused_stack().program.bible_mode_active());

    auto bad_ch = facade.bibles()->resolveBibleRef(QStringLiteral("Revelation 99"));
    REQUIRE_FALSE(bad_ch.value(QStringLiteral("success")).toBool());
    REQUIRE(facade.bibles()->bibleVerses()->rowCount() == 0);

    auto suggested = facade.bibles()->suggestBibleBooks(QStringLiteral("Reve"));
    REQUIRE(suggested.size() == 1);
    REQUIRE(suggested.front() == QStringLiteral("Revelation"));
    REQUIRE(facade.bibles()->withBibleBook(QStringLiteral("Reve 2:1"), QStringLiteral("Revelation"))
            == QStringLiteral("Revelation 2:1"));

    REQUIRE(facade.bibles()->renameBible(static_cast<qint64>(bible_id), QStringLiteral("Authorized")).isEmpty());
    REQUIRE(facade.bibles()->bibles().value(0).toMap().value(QStringLiteral("name")).toString()
            == QStringLiteral("Authorized"));
    REQUIRE(facade.bibles()->deleteBible(static_cast<qint64>(bible_id)).isEmpty());
    REQUIRE(facade.bibles()->bibles().isEmpty());
    REQUIRE(facade.bibles()->selectedBibleId() < 0);
}

TEST_CASE("A library closed takes the Bible selected and its verses with it", "[app][bible]")
{
    MemoryFacade facade;
    auto* library = facade.bibles();
    const auto kjv = facade.bible_repo()->import_bible(
        "KJV", "", {{.book = "John", .chapter = 3, .verse_num = 16, .text = "For God so loved"}});
    library->refresh_bibles();
    REQUIRE(library->selectedBibleId() == kjv);
    REQUIRE(library->resolveBibleRef(QStringLiteral("John 3:16")).value(QStringLiteral("success")).toBool());
    REQUIRE(library->bibleVerses()->rowCount() == 1);

    facade.close_library();
    CHECK(library->selectedBibleId() < 0);
    CHECK(library->bibleVerses()->rowCount() == 0);
}

TEST_CASE("Only Bibles switched on are offered, and the selection follows", "[app][bible]")
{
    MemoryFacade facade;
    auto* library = facade.bibles();
    const auto amp = facade.bible_repo()->import_bible("Amplified", "", {});
    const auto kjv = facade.bible_repo()->import_bible("King James", "", {});
    library->refresh_bibles();
    const auto offered = [library] {
        const auto all = library->bibles();
        return std::ranges::count_if(
            all, [](const QVariant& b) { return b.toMap().value(QStringLiteral("enabled")).toBool(); });
    };
    REQUIRE(offered() == 2);
    REQUIRE(library->selectedBibleId() == amp);

    // The list is told of when it changes, and only then.
    QSignalSpy told(library, &BibleLibraryController::biblesChanged);
    library->refresh_bibles();
    CHECK(told.isEmpty());
    REQUIRE(library->setBibleAbbreviation(amp, QStringLiteral(" AMP ")).isEmpty());
    CHECK(told.count() == 1);
    CHECK(library->selectedBibleAbbreviation() == QStringLiteral("AMP"));
    CHECK(library->bibles().value(0).toMap().value(QStringLiteral("abbreviation")).toString() == QStringLiteral("AMP"));

    // Switching off the selected one moves the selection to one still on;
    // Settings still lists both.
    REQUIRE(library->setBibleEnabled(amp, false).isEmpty());
    CHECK(offered() == 1);
    CHECK(library->bibles().size() == 2);
    CHECK(library->selectedBibleId() == kjv);
    CHECK(library->selectedBibleAbbreviation().isEmpty());

    REQUIRE(library->setBibleEnabled(kjv, false).isEmpty());
    CHECK(offered() == 0);
    CHECK(library->selectedBibleId() < 0);

    REQUIRE(library->setBibleEnabled(kjv, true).isEmpty());
    CHECK(library->selectedBibleId() == kjv);

    CHECK(library->setBibleEnabled(kjv + 100, true) == refusal::bible_gone());
    CHECK(library->setBibleAbbreviation(-1, QStringLiteral("X")) == refusal::bible_gone());
    CHECK(library->renameBible(-1, QStringLiteral(" ")) == refusal::name_required());
}

TEST_CASE("A library opens on the Bible last used in it on this computer", "[app][bible]")
{
    const seventhslide::test::TempDir dir;
    qint64 web = 0;
    {
        DiskFacade facade(dir.path);
        const auto amp = facade.bible_repo()->import_bible("Amplified", "", {});
        web = facade.bible_repo()->import_bible("World English", "", {});
        facade.bibles()->refresh_bibles();
        REQUIRE(facade.bibles()->selectedBibleId() == amp);
        REQUIRE(facade.bibles()->selectBible(web));
    }
    {
        // Another library keeps its own.
        InOwnFolder<DiskFacade> other;
        const auto kjv = other.bible_repo()->import_bible("King James", "", {});
        REQUIRE(other.bibles()->selectBible(kjv));
    }
    DiskFacade facade(dir.path);
    CHECK(facade.bibles()->selectedBibleId() == web);
}

TEST_CASE("LibraryController runs on a database", "[app][library]")
{
    seventhslide::app::LibraryController library;

    SECTION("without a database it is inert rather than crashing")
    {
        REQUIRE_FALSE(library.attached());
        REQUIRE(library.songs()->rowCount() == 0);
        REQUIRE(library.createService(QStringLiteral("Sunday")) < 0);
    }

    auto db = seventhslide::test::memory_library();
    library.attach(db);
    REQUIRE(library.attached());

    SECTION("making, editing and deleting a service says so; a date or tags change no show")
    {
        QSignalSpy created(&library, &LibraryController::serviceCreated);
        QSignalSpy changed(&library, &LibraryController::serviceChanged);
        QSignalSpy dated(&library, &LibraryController::serviceDateChanged);
        QSignalSpy deleted(&library, &LibraryController::serviceDeleted);
        const auto svc = library.createService(QStringLiteral("Easter"));
        REQUIRE(svc > 0);
        REQUIRE(created.count() == 1);
        CHECK(created.front().front().toLongLong() == svc);

        CHECK(library.updateService(svc, {{QStringLiteral("name"), QStringLiteral("Easter Day")}}).isEmpty());
        CHECK(library.updateService(svc, {{QStringLiteral("themeMap"), QVariantMap{}}}).isEmpty());
        CHECK(library.updateService(svc, {{QStringLiteral("audioFades"), QVariantMap{{QStringLiteral("fade_in_ms"), 500}}}}).isEmpty());
        CHECK(changed.count() == 3);
        CHECK(library.updateService(svc, {{QStringLiteral("tags"), QStringList{QStringLiteral("Easter")}}}).isEmpty());
        CHECK(library.updateService(svc, {{QStringLiteral("at"), QStringLiteral("2026-04-05T10:00:00")}}).isEmpty());
        CHECK(changed.count() == 3);
        CHECK(dated.count() == 1);

        CHECK(library.deleteService(svc).isEmpty());
        REQUIRE(deleted.count() == 1);
        CHECK(deleted.front().front().toLongLong() == svc);
    }

    SECTION("detached, it lets go of the database, and a refresh empties its list")
    {
        (void)library.createService(QStringLiteral("Easter"));
        library.refresh_services();
        REQUIRE(library.services()->services().size() == 1);
        library.detach();
        REQUIRE_FALSE(library.attached());
        library.refresh_services();
        CHECK(library.services()->services().empty());
    }
}

TEST_CASE("The rundown opens a service and names the one open", "[app][library][rundown]")
{
    MemoryFacade facade;
    auto& library = *facade.library();
    auto& rundown = *facade.library_show().rundown();
    QSignalSpy live(&rundown, &seventhslide::app::RundownController::liveChanged);

    SECTION("opening a service makes it the session's rundown, and says so once")
    {
        // Creating a service opens it; open it again from the list.
        const auto svc = library.createService(QStringLiteral("Easter"));
        REQUIRE(svc > 0);
        live.clear();
        REQUIRE(rundown.openService(svc));
        REQUIRE(facade.library_show().session().service_id() == svc);
        CHECK(rundown.name() == QStringLiteral("Easter"));
        CHECK(live.count() == 1);
        // The library's list of services has it as the one open.
        CHECK(library.services()->open_service_id() == svc);
    }

    SECTION("the open service's name is announced whenever it changes, and only then")
    {
        const auto svc = library.createService(QStringLiteral("Easter"));
        REQUIRE(svc > 0);
        QSignalSpy changed(&rundown, &seventhslide::app::RundownController::nameChanged);

        // A rundown edit rereads the service: a name changed underneath (by
        // another writer of the database) reaches the name's bindings.
        facade.service_repo()->rename_service(svc, "Easter Sunday");
        REQUIRE(rundown.addDivider(QStringLiteral("Welcome")));
        CHECK(rundown.name() == QStringLiteral("Easter Sunday"));
        CHECK(changed.count() >= 1);

        // Renaming to the name it already has announces nothing.
        changed.clear();
        CHECK(library.updateService(svc, {{QStringLiteral("name"), QStringLiteral(" Easter Sunday ")}}).isEmpty());
        CHECK(changed.count() == 0);
        CHECK(library.updateService(svc, {{QStringLiteral("name"), QStringLiteral("Easter Day")}}).isEmpty());
        CHECK(rundown.name() == QStringLiteral("Easter Day"));
        CHECK(changed.count() == 1);
    }
}

TEST_CASE("Song credits round-trip through the song editor", "[app]")
{
    MemoryFacade facade;

    const QVariantMap meta{
        {QStringLiteral("authors"),
         QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("Ada")},
                                  {QStringLiteral("roles"),
                                   QVariantList{QVariantMap{{QStringLiteral("type"),
                                                             QStringLiteral("words")}}}}}}},
        {QStringLiteral("songbooks"),
         QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral(" SDA Hymnal ")},
                                  {QStringLiteral("entry"), QStringLiteral(" 12 ")},
                                  {QStringLiteral("tune"), QStringLiteral(" Nicaea ")}},
                      QVariantMap{{QStringLiteral("name"), QStringLiteral("  ")}}}},
        {QStringLiteral("meter"), QStringLiteral(" 11.12.12.10 ")},
        {QStringLiteral("copyright"), QStringLiteral(" Public domain ")},
        {QStringLiteral("ccliSongNumber"), QStringLiteral(" 7201044 ")},
        {QStringLiteral("key"), QStringLiteral(" G ")},
        {QStringLiteral("transpose"), 14},
        {QStringLiteral("capo"), 3},
        {QStringLiteral("playSpelling"), QStringLiteral("flats")},
        {QStringLiteral("showCopyright"), true},
    };
    const auto song_id =
        create_song(facade, QStringLiteral(" Credited "), QStringLiteral("---[Verse:1]---\nLine\n"),
                    QStringLiteral(" v1 "), meta);

    auto loaded = facade.library()->getSong(song_id);
    CHECK(loaded.value(QStringLiteral("songId")).toLongLong() == song_id);
    CHECK(loaded.value(QStringLiteral("title")).toString() == QStringLiteral("Credited"));
    CHECK(loaded.value(QStringLiteral("verseOrder")).toString() == QStringLiteral("v1"));
    // Trimmed, and a songbook with nothing in it left out.
    const QVariantList songbooks{QVariantMap{{QStringLiteral("name"), QStringLiteral("SDA Hymnal")},
                                             {QStringLiteral("entry"), QStringLiteral("12")},
                                             {QStringLiteral("tune"), QStringLiteral("Nicaea")}}};
    CHECK(loaded.value(QStringLiteral("songbooks")).toList() == songbooks);
    CHECK(loaded.value(QStringLiteral("meter")).toString() == QStringLiteral("11.12.12.10"));
    CHECK(loaded.value(QStringLiteral("copyright")).toString() == QStringLiteral("Public domain"));
    CHECK(loaded.value(QStringLiteral("ccliSongNumber")).toString() == QStringLiteral("7201044"));
    CHECK(loaded.value(QStringLiteral("key")).toString() == QStringLiteral("G"));
    // A move of 14 plays the chords a move of 2 does.
    CHECK(loaded.value(QStringLiteral("transpose")).toInt() == 2);
    CHECK(loaded.value(QStringLiteral("capo")).toInt() == 3);
    CHECK(loaded.value(QStringLiteral("playSpelling")).toString() == QStringLiteral("flats"));
    CHECK(loaded.value(QStringLiteral("showCopyright")).toBool());
    const auto authors = loaded.value(QStringLiteral("authors")).toList();
    REQUIRE(authors.size() == 1);
    CHECK(authors.front().toMap().value(QStringLiteral("name")).toString() == QStringLiteral("Ada"));

    // Meta is a patch: what the editor leaves out keeps its value.
    REQUIRE(facade.library()
                ->updateSong(song_id, QStringLiteral("Credited"),
                             QStringLiteral("---[Verse:1]---\nLine\n"), QStringLiteral("v1"),
                             {{QStringLiteral("key"), QStringLiteral("A")}})
                .isEmpty());
    loaded = facade.library()->getSong(song_id);
    CHECK(loaded.value(QStringLiteral("key")).toString() == QStringLiteral("A"));
    CHECK(loaded.value(QStringLiteral("transpose")).toInt() == 2);
    CHECK(loaded.value(QStringLiteral("capo")).toInt() == 3);
    CHECK(loaded.value(QStringLiteral("playSpelling")).toString() == QStringLiteral("flats"));
    CHECK(loaded.value(QStringLiteral("songbooks")).toList() == songbooks);
    CHECK(loaded.value(QStringLiteral("meter")).toString() == QStringLiteral("11.12.12.10"));
    CHECK(loaded.value(QStringLiteral("authors")).toList().size() == 1);
    CHECK(loaded.value(QStringLiteral("showCopyright")).toBool());
}

namespace {

std::string first_text(SessionFacade& facade, const QString& sql)
{
    QSqlQuery q(facade.open_library().database()->handle());
    REQUIRE(q.exec(sql));
    REQUIRE(q.next());
    return q.value(0).toString().toStdString();
}

std::string song_uid(SessionFacade& facade, qint64 id)
{
    return first_text(facade, QStringLiteral("SELECT uid FROM songs WHERE id = %1").arg(id));
}

}  // namespace

TEST_CASE("A song saved here, or changed by sync, is read again alone", "[app][library][sync]")
{
    MemoryFacade facade;
    auto& db = *facade.open_library().database();
    auto* library = facade.library();
    auto* songs = library->songs();
    const auto add = [&](const char* title) {
        return create_song(facade, QString::fromLatin1(title),
                           QStringLiteral("---[Verse:1]---\nA line\n"), QStringLiteral("v1"));
    };
    const auto amazing = add("Amazing Grace");
    const auto vision = add("Be Thou My Vision");
    const auto crown = add("Crown Him");
    REQUIRE(songs->rowCount() == 3);
    std::vector<std::pair<int, int>> rows;
    QObject::connect(songs, &QAbstractItemModel::dataChanged,
                     [&](const QModelIndex& from, const QModelIndex& to) {
                         rows.emplace_back(from.row(), to.row());
                     });
    RowSignals song_changes(*songs);

    // Saved here: its row alone.
    REQUIRE(library
                ->updateSong(vision, QStringLiteral("Be Thou My Vision"),
                             QStringLiteral("---[Verse:1]---\nHigh King of Heaven\n"),
                             QStringLiteral("v1"))
                .isEmpty());
    CHECK(rows == std::vector<std::pair<int, int>>{{1, 1}});
    CHECK(song_changes.total() == 1);

    // Sync wrote other computers' changes on its own connection.
    db.exec("UPDATE songs SET lyrics = '---[Verse:1]---\nThe crowns upon His head' WHERE id = "
            + std::to_string(crown));
    seventhslide::sync::Changed one_song;
    one_song.add("songs", song_uid(facade, crown));
    rows.clear();
    facade.reload_after_sync(one_song);
    CHECK(rows == std::vector<std::pair<int, int>>{{2, 2}});
    CHECK(song_changes.total() == 2);

    // A song gone and one come: read by uid, the gone one by its absence.
    const auto amazing_uid = song_uid(facade, amazing);
    db.exec("DELETE FROM songs WHERE id = " + std::to_string(amazing));
    db.exec("INSERT INTO songs (title, lyrics) VALUES ('All Creatures', '---[Verse:1]---\nOf our God')");
    seventhslide::sync::Changed two_songs;
    two_songs.add("songs", amazing_uid);
    two_songs.add("songs", first_text(facade, QStringLiteral("SELECT uid FROM songs WHERE title = 'All Creatures'")));
    facade.reload_after_sync(two_songs);
    REQUIRE(songs->rowCount() == 3);
    CHECK(cell(*songs, 0, SongListModel::TitleRole).toString() == QStringLiteral("All Creatures"));
    songs->setFilter(QStringLiteral("crowns upon"));
    CHECK(songs->rowCount() == 1);
    songs->setFilter({});
}

TEST_CASE("Sync reads again only the lists that show what it changed", "[app][library][sync]")
{
    MemoryFacade facade;
    auto& db = *facade.open_library().database();
    auto* media = facade.media();
    create_song(facade, QStringLiteral("Amazing Grace"), QStringLiteral("---[Verse:1]---\nA line\n"),
                QStringLiteral("v1"));
    REQUIRE(facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome")) > 0);
    // A list with nothing in it says nothing however it is read: each has a row.
    db.exec("INSERT INTO image_folders (name) VALUES ('Backgrounds')");
    db.exec("INSERT INTO audio_folders (name) VALUES ('Hymns')");
    db.exec("INSERT INTO web_folders (name) VALUES ('Sites')");
    after_sync(facade, {"image_folders", "audio_folders", "web_folders"});
    REQUIRE(media->browser(MediaKind::Image)->rowCount() == 1);
    REQUIRE(media->browser(MediaKind::Audio)->rowCount() == 1);
    REQUIRE(facade.webLibrary()->browser()->rowCount() == 1);

    RowSignals songs(*facade.library()->songs());
    RowSignals images(*media->browser(MediaKind::Image));
    RowSignals videos(*media->browser(MediaKind::Video));
    RowSignals audio(*media->browser(MediaKind::Audio));
    RowSignals freeform(*facade.freeformLibrary()->browser());
    RowSignals web(*facade.webLibrary()->browser());
    // How often each has said anything: songs, images, videos, audio, Freeform
    // items, web pages.
    const auto told = [&] {
        return std::vector<int>{songs.total(), images.total(),   videos.total(),
                                audio.total(), freeform.total(), web.total()};
    };

    // A setting: only the Freeform tiles, drawn in the outputs' themes, are
    // built again (once). The CCLI number is not in them: none is redrawn.
    seventhslide::sync::Changed setting;
    setting.add("app_settings", "ccli_licence_number");
    const auto built = facade.freeformLibrary()->browser_builds();
    facade.reload_after_sync(setting);
    CHECK(facade.freeformLibrary()->browser_builds() == built + 1);
    CHECK(told() == std::vector<int>{0, 0, 0, 0, 0, 0});

    // The theme priority, which the tiles are drawn by: the tile is redrawn,
    // in one change.
    auto* tiles = facade.freeformLibrary()->browser();
    REQUIRE(tiles->rowCount() == 1);
    const auto tile = [tiles] {
        return cell(*tiles, 0, seventhslide::app::MediaBrowserModel::ThumbUrlRole).toString();
    };
    const QString drawn = tile();
    auto priority = facade.open_library().settings().theme_priority;
    REQUIRE(priority.size() > 1);
    std::reverse(priority.begin(), priority.end());
    auto* config = facade.open_library().config();
    REQUIRE(config != nullptr);
    config->set_setting(seventhslide::model::k_setting_theme_priority, priority);
    seventhslide::sync::Changed order;
    order.add("app_settings", seventhslide::model::k_setting_theme_priority);
    facade.reload_after_sync(order);
    CHECK(tile() != drawn);
    CHECK(told() == std::vector<int>{0, 0, 0, 0, 1, 0});

    // The organization's name, which a tile may show: the same, built once.
    const QString unnamed = tile();
    config->set_setting(seventhslide::model::k_setting_organization_name, "Grace");
    seventhslide::sync::Changed name;
    name.add("app_settings", seventhslide::model::k_setting_organization_name);
    const auto before_name = facade.freeformLibrary()->browser_builds();
    facade.reload_after_sync(name);
    CHECK(facade.freeformLibrary()->browser_builds() == before_name + 1);
    CHECK(tile() != unnamed);
    CHECK(facade.library_show().session().organization_name() == "Grace");

    // A setting and a Freeform item together: the tiles are still built once.
    seventhslide::sync::Changed both;
    both.add("app_settings", "ccli_licence_number");
    both.add("freeform_items", "any");
    const auto builds = facade.freeformLibrary()->browser_builds();
    facade.reload_after_sync(both);
    CHECK(facade.freeformLibrary()->browser_builds() == builds + 1);
    const int freeform_now = freeform.total();

    // A video folder: the video list alone.
    db.exec("INSERT INTO video_folders (name) VALUES ('Clips')");
    seventhslide::sync::Changed folder;
    folder.add("video_folders", first_text(facade, QStringLiteral("SELECT uid FROM video_folders")));
    facade.reload_after_sync(folder);
    CHECK(media->browser(MediaKind::Video)->rowCount() == 1);
    CHECK(told() == std::vector<int>{0, 0, 1, 0, freeform_now, 0});
}

TEST_CASE("A list that cannot be read again after a sync is said, and the show goes on", "[app][library][sync]")
{
    MemoryFacade facade;
    const auto song = insert_song(facade, "Library Title", "[V1]\nOriginal line");
    in_new_service(facade, song);
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    seventhslide::sync::Changed changed;
    changed.add("songs", song_uid(facade, song));
    QStringList said;
    QObject::connect(&facade, &SessionFacade::errorOccurred, [&](const QString& why) { said.push_back(why); });
    facade.open_library().database()->exec("ALTER TABLE songs RENAME TO songs_gone");
    facade.reload_after_sync(changed);
    CHECK(said == QStringList{QStringLiteral("The library could not do that.")});
    CHECK(facade.library_show().live()->current_title() == QStringLiteral("Library Title"));
}

TEST_CASE("SessionFacade mid-service song edit persists snapshot only", "[app]")
{
    MemoryFacade facade;

    const auto song_id = insert_song(facade, "Library Title", "[V1]\nOriginal line\nSecond line");

    const auto item_id = in_new_service(facade, song_id);
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("Library Title"));
    const int lines_before = facade.library_show().program()->totalLines();
    REQUIRE(lines_before > 0);

    const auto loaded = facade.library_show().rundown()->songItem(item_id);
    REQUIRE(loaded.value(QStringLiteral("title")).toString() == QStringLiteral("Library Title"));

    const QString err = facade.library_show().rundown()->updateSongItem(
        item_id,
        QStringLiteral("Service Title"),
        QStringLiteral(
            "---[Verse:1]---\nChanged line\nAnother line\n\n---[Verse:2]---\nBridge line\n"),
        QStringLiteral("v1 v2"));
    REQUIRE(err.isEmpty());

    REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("Service Title"));
    REQUIRE(facade.library_show().program()->totalLines() > lines_before);

    // Library row unchanged.
    const auto still = facade.song_repo()->get(song_id);
    REQUIRE(still);
    REQUIRE(still->title == "Library Title");
    REQUIRE(still->lyrics.find("Original line") != std::string::npos);
    REQUIRE(still->lyrics.find("Changed line") == std::string::npos);

    // Snapshot in DB has the edit.
    const auto item = facade.service_repo()->get_item(static_cast<std::int64_t>(item_id));
    REQUIRE(item);
    REQUIRE(item->data.at("title") == "Service Title");
}

TEST_CASE("SessionFacade mid-service song edit plays the song in its own key", "[app]")
{
    MemoryFacade facade;

    Song lib{.title = "Moved", .lyrics = "---[Verse:1]---\n[G]One line\n", .verse_order = "v1",
             .key = "G", .transpose = 2};
    const auto song_id = facade.song_repo()->insert(lib);
    const auto item_id = in_new_service(facade, song_id);

    // The copy starts as the library plays it.
    const auto loaded = facade.library_show().rundown()->songItem(item_id);
    CHECK(loaded.value(QStringLiteral("transpose")).toInt() == 2);

    // Without ``play`` the fields stay; with it they are set, as core keeps
    // them (13 semitones is 1, a fret past the last is the last).
    REQUIRE(facade.library_show().rundown()
                ->updateSongItem(item_id, QStringLiteral("Moved"), QString::fromStdString(lib.lyrics),
                                 QStringLiteral("v1"))
                .isEmpty());
    auto item = facade.service_repo()->get_item(static_cast<std::int64_t>(item_id));
    REQUIRE(item);
    CHECK(item->song().transpose == 2);

    const QVariantMap play{{QStringLiteral("transpose"), 13},
                           {QStringLiteral("capo"), 99},
                           {QStringLiteral("playSpelling"), QStringLiteral("flats")}};
    REQUIRE(facade.library_show().rundown()
                ->updateSongItem(item_id, QStringLiteral("Moved"), QString::fromStdString(lib.lyrics),
                                 QStringLiteral("v1"), QVariant(), play)
                .isEmpty());
    item = facade.service_repo()->get_item(static_cast<std::int64_t>(item_id));
    REQUIRE(item);
    CHECK(item->song().transpose == 1);
    CHECK(item->song().capo == seventhslide::music::k_max_capo);
    CHECK(item->song().play_spelling == seventhslide::music::Spelling::Flats);
}

TEST_CASE("A song without a verse order is not saved", "[app]")
{
    MemoryFacade facade;
    auto* library = facade.library();
    const auto lyrics = QStringLiteral("---[Verse:1]---\nOne\n");
    const auto refused = QStringLiteral("Give the song a verse order.");

    for (const auto& order : {QString(), QStringLiteral("  "), QStringLiteral("TH1")}) {
        INFO(order.toStdString());
        CHECK(library->createSong(QStringLiteral("T"), lyrics, order).value(QStringLiteral("error")).toString()
              == refused);
    }
    CHECK(library->createSong(QStringLiteral("T"), QStringLiteral("---[Verse:1]---\n"), QStringLiteral("v1"))
              .value(QStringLiteral("error"))
              .toString()
          == QStringLiteral("Type the lyrics."));
    CHECK(library->songs()->rowCount() == 0);

    const auto song_id = create_song(facade, QStringLiteral("T"), lyrics, QStringLiteral("v1"));
    CHECK(library->updateSong(song_id, QStringLiteral("T"), lyrics, {}) == refused);
    CHECK(facade.song_repo()->get(song_id)->verse_order == "v1");

    // A rundown's copy of it.
    const auto item_id = in_new_service(facade, song_id);
    auto* rundown = facade.library_show().rundown();
    CHECK(rundown->updateSongItem(item_id, QStringLiteral("T"), lyrics, {}) == refused);
    CHECK(rundown->songItem(item_id).value(QStringLiteral("verseOrder")).toString() == QStringLiteral("v1"));
}

TEST_CASE("A song stored without a verse order has the one it is written in", "[app]")
{
    MemoryFacade facade;
    const auto song_id = insert_song(facade, "T", "---[Verse:1]---\nOne\n\n---[Chorus:1]---\nSing\n", "");
    CHECK(facade.song_repo()->get(song_id)->verse_order == "v1 c1");
    CHECK(facade.library()->getSong(song_id).value(QStringLiteral("verseOrder")).toString()
          == QStringLiteral("v1 c1"));

    // A service's copy of one, as an older version stored it.
    const auto item_id = in_new_service(facade, song_id);
    auto& show = facade.library_show();
    auto* rundown = show.rundown();
    facade.open_library().database()->exec("UPDATE service_items SET data = json_remove(data, '$.verse_order')");
    REQUIRE(rundown->openService(*rundown->service_id()));
    CHECK(rundown->songItem(item_id).value(QStringLiteral("verseOrder")).toString() == QStringLiteral("v1 c1"));
    REQUIRE(show.live()->selectServiceItem(0));
    CHECK(show.program()->totalLines() == 2);
}

TEST_CASE("SessionFacade library song themeMap round-trip", "[app][theme_map]")
{
    MemoryFacade facade;

    const QVariantMap theme_map{
        {QStringLiteral("Main"), song_picks(QStringLiteral("tid-1"), QStringLiteral(""))},  // bg omitted on compact
        {QStringLiteral("Lower"),
         in_category(QStringLiteral("song"), {{QStringLiteral("bg"), QStringLiteral("bid-2")}})},
        {QStringLiteral("Empty"), QVariantMap{}},  // dropped
    };
    const auto song_id = create_song(
        facade, QStringLiteral("Hope"), QStringLiteral("---[Verse:1]---\nLine one\nLine two\n"),
        QStringLiteral("v1"), {{QStringLiteral("themeMap"), song_theme_map_with_chip(theme_map)}});

    const auto loaded = facade.library()->getSong(song_id).value(QStringLiteral("themeMap")).toMap();
    REQUIRE(loaded.value(QStringLiteral("active")).toString() == QStringLiteral("a1"));
    REQUIRE(loaded.value(QStringLiteral("arrangements")).toList().size() == 1);
    const auto got = first_chip(loaded);
    REQUIRE(got.contains(QStringLiteral("Main")));
    REQUIRE(song_pick(got, "Main", "theme") == QStringLiteral("tid-1"));
    REQUIRE_FALSE(got.value(QStringLiteral("Main")).toMap().value(QStringLiteral("song")).toMap().contains(QStringLiteral("bg")));
    REQUIRE(song_pick(got, "Lower", "bg") == QStringLiteral("bid-2"));
    REQUIRE_FALSE(got.contains(QStringLiteral("Empty")));

    // Update without themeMap leaves prior overrides.
    REQUIRE(facade.library()
                ->updateSong(song_id,
                                   QStringLiteral("Hope"),
                                   QStringLiteral("---[Verse:1]---\nLine one\nLine two\n"),
                                   QStringLiteral("v1"))
                .isEmpty());
    REQUIRE(song_pick(first_chip(facade.library()->getSong(song_id).value(QStringLiteral("themeMap"))),
                      "Main", "theme")
            == QStringLiteral("tid-1"));

    // Explicit empty themeMap clears overrides.
    REQUIRE(facade.library()
                ->updateSong(song_id,
                                   QStringLiteral("Hope"),
                                   QStringLiteral("---[Verse:1]---\nLine one\nLine two\n"),
                                   QStringLiteral("v1"),
                                   {{QStringLiteral("themeMap"), QVariantMap{}}})
                .isEmpty());
    REQUIRE(facade.library()->getSong(song_id).value(QStringLiteral("themeMap")).toMap().isEmpty());
}

TEST_CASE("A song added to a service keeps the play order and theme chips it has as it is added",
          "[app][theme_map]")
{
    MemoryFacade facade;
    const auto main_id = facade.library_show().session().outputs().front().id;
    const auto chips = [&](const char* theme) {
        return chip_pack("TH1 V1", {{"TH1", {{"theme", theme}}}}, main_id);
    };

    Song lib{.title = "Kept", .lyrics = "[V1]\nOne\n\n[C1]\nTwo", .verse_order = "TH1 V1 C1",
             .theme_map = chips("morning-text")};
    const auto song_id = facade.song_repo()->insert(lib);

    // The profile in use plays the song its own way: that is what is copied.
    const auto evening = new_profile(facade, QStringLiteral("Evening"));
    REQUIRE(facade.profiles()->activateProfile(evening).isEmpty());
    facade.song_repo()->set_verse_orders({{song_id, "TH1 C1 V1 C1"}});
    facade.song_repo()->set_theme_maps({{song_id, chips("evening-text")}});
    facade.refresh_library();

    const auto item_id = in_new_service(facade, song_id);
    const auto copied = facade.service_repo()->get_item(item_id);
    REQUIRE(copied);
    CHECK(copied->data.at("verse_order") == "TH1 C1 V1 C1");
    CHECK(copied->data.at("theme_map") == chips("evening-text"));

    // What the library's song does after is not the copy's.
    REQUIRE(facade.library()
                ->updateSong(static_cast<qint64>(song_id), QStringLiteral("Kept"),
                             QStringLiteral("[V1]\nOne\n\n[C1]\nTwo"), QStringLiteral("V1"),
                             {{QStringLiteral("themeMap"), QVariantMap{}}})
                .isEmpty());
    REQUIRE(facade.song_repo()->get(song_id)->verse_order == "V1");
    const auto after = facade.service_repo()->get_item(item_id);
    REQUIRE(after);
    CHECK(after->data == copied->data);
}

TEST_CASE("SessionFacade service song themeMap round-trip", "[app][theme_map]")
{
    MemoryFacade facade;

    Song lib{.title = "Library Theme", .lyrics = "[V1]\nOne\nTwo", .verse_order = "v1",
             .theme_map = chip_pack("TH1 V1", {{"TH1", {{"theme", "lib-text"}}}}, "Main")};
    const auto song_id = facade.song_repo()->insert(lib);

    const auto item_id = in_new_service(facade, song_id);

    const auto loaded = facade.library_show().rundown()->songItem(item_id);
    REQUIRE(song_pick(first_chip(loaded.value(QStringLiteral("themeMap"))), "Main", "theme")
            == QStringLiteral("lib-text"));

    const QVariantMap theme_map{
        {QStringLiteral("Main"), song_picks(QStringLiteral("svc-text"), QStringLiteral("svc-bg"))}};
    REQUIRE(facade.library_show().rundown()
                ->updateSongItem(item_id,
                                       QStringLiteral("Library Theme"),
                                       QStringLiteral("---[Verse:1]---\nOne\nTwo\n"),
                                       QStringLiteral("v1"),
                                       song_theme_map_with_chip(theme_map))
                .isEmpty());

    const auto after = facade.library_show().rundown()->songItem(item_id);
    const auto picks = first_chip(after.value(QStringLiteral("themeMap")));
    REQUIRE(song_pick(picks, "Main", "theme") == QStringLiteral("svc-text"));
    REQUIRE(song_pick(picks, "Main", "bg") == QStringLiteral("svc-bg"));

    // Omitted themeMap preserves snapshot overrides.
    REQUIRE(facade.library_show().rundown()
                ->updateSongItem(item_id,
                                       QStringLiteral("Renamed"),
                                       QStringLiteral("---[Verse:1]---\nOne\nTwo\n"),
                                       QStringLiteral("v1"))
                .isEmpty());
    REQUIRE(song_pick(first_chip(facade.library_show().rundown()->songItem(item_id).value(QStringLiteral("themeMap"))),
                      "Main", "bg")
            == QStringLiteral("svc-bg"));

    // The library's song keeps its own.
    CHECK(facade.song_repo()->get(song_id)->theme_map == lib.theme_map);
}

TEST_CASE("SessionFacade service-level themeMap round-trip", "[app][service_settings][theme_map]")
{
    MemoryFacade facade;

    const auto service_id = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service_id > 0);
    REQUIRE(facade.library()->serviceDetails(service_id).value(QStringLiteral("themeMap")).toMap().isEmpty());

    const QVariantMap theme_map{
        {QStringLiteral("Main"), song_picks(QStringLiteral("svc-text"), QStringLiteral(""))},
        {QStringLiteral("Lower"),
         in_category(QStringLiteral("song"), {{QStringLiteral("bg"), QStringLiteral("svc-bg")}})},
    };
    REQUIRE(facade.library()->updateService(service_id, {{QStringLiteral("themeMap"), theme_map}}).isEmpty());

    const auto loaded = facade.library()->serviceDetails(service_id).value(QStringLiteral("themeMap")).toMap();
    REQUIRE(song_pick(loaded, "Main", "theme") == QStringLiteral("svc-text"));
    REQUIRE(song_pick(loaded, "Lower", "bg") == QStringLiteral("svc-bg"));

    REQUIRE(facade.library()->updateService(service_id, {{QStringLiteral("themeMap"), QVariantMap{}}}).isEmpty());
    REQUIRE(facade.library()->serviceDetails(service_id).value(QStringLiteral("themeMap")).toMap().isEmpty());

    REQUIRE(facade.library()->updateService(99999, {{QStringLiteral("themeMap"), theme_map}}) == refusal::service_gone());
}

TEST_CASE("importSongs takes every song format and says what it could not", "[app]")
{
    MemoryFacade facade;
    const seventhslide::test::TempDir tmp_dir;
    const auto unreadable = unreadable_pro(tmp_dir.path);
    const auto dir = std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / "songs" / "import";
    const auto result = import_songs(*facade.library(), {
        QString::fromStdString((dir / "environments.cho").string()),
        QString::fromStdString((dir / "songselect_2023.txt").string()),
        QString::fromStdString((dir / "holy_holy.usr").string()),
        QString::fromStdString(unreadable.string()),
    });
    CHECK(result.value(QStringLiteral("count")).toInt() == 3);
    CHECK(result.value(QStringLiteral("errors")).toStringList()
          == QStringList{QStringLiteral("Sunday.pro (ProPresenter 7): Format not supported")});
    CHECK(result.value(QStringLiteral("warnings")).toStringList()
          == QStringList{QStringLiteral("Swing Low Sweet Chariot: Dropped tabs and chord grids")});
    CHECK(facade.library()->songs()->rowCount() == 3);
}

TEST_CASE("A file too large for a song is named, and the other songs are imported", "[app]")
{
    MemoryFacade facade;
    const seventhslide::test::TempDir tmp_dir;
    std::string words;
    while (words.size() < 13'000'000) {
        words += std::string(999, 'a') + '\n';
    }
    const auto wrong = tmp_dir.path / "Minutes.txt";
    seventhslide::test::write_file(wrong, words);
    const auto song = std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / "songs" / "import" / "holy_holy.usr";
    const QStringList paths{QString::fromStdString(wrong.string()), QString::fromStdString(song.string())};
    const QString why = QStringLiteral("“Minutes” was not saved: it is too large to sync (14 MB; the most is 12 MB). "
                                       "Make it smaller or split it into several.");

    auto* library = facade.library();
    const auto result = import_songs(*library, paths);
    CHECK(result.value(QStringLiteral("count")).toInt() == 1);
    CHECK(result.value(QStringLiteral("errors")).toStringList() == QStringList{QStringLiteral("Minutes.txt: ") + why});
    CHECK(library->songs()->rowCount() == 1);

    REQUIRE(read_song_files(*library, paths).size() == 2);
    const auto chosen = library->importReadSongs({0, 1});
    CHECK(chosen.value(QStringLiteral("count")).toInt() == 1);
    CHECK(chosen.value(QStringLiteral("errors")).toStringList() == QStringList{why});
    CHECK(library->songs()->rowCount() == 2);
}

TEST_CASE("readSongFiles holds songs until importReadSongs saves those asked for", "[app]")
{
    MemoryFacade facade;
    const seventhslide::test::TempDir tmp_dir;
    const auto unreadable = unreadable_pro(tmp_dir.path);
    const auto dir = std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / "songs" / "import";
    const QStringList paths{
        QString::fromStdString((dir / "environments.cho").string()),
        QString::fromStdString((dir / "songselect_2023.txt").string()),
        QString::fromStdString(unreadable.string()),
        QString::fromStdString((dir / "holy_holy.usr").string()),
    };
    auto* library = facade.library();
    const auto rows = read_song_files(*library, paths);
    REQUIRE(rows.size() == 4);
    // Nothing is saved yet.
    CHECK(library->songs()->rowCount() == 0);

    // The file that gave no song first, then the songs by title.
    const auto bad = rows[0].toMap();
    CHECK(bad.value(QStringLiteral("title")).toString() == QStringLiteral("Sunday.pro"));
    CHECK(bad.value(QStringLiteral("format")).toString() == QStringLiteral("ProPresenter 7"));
    CHECK(bad.value(QStringLiteral("note")).toString() == QStringLiteral("Format not supported"));
    CHECK_FALSE(bad.value(QStringLiteral("importable")).toBool());
    const auto holy = rows[1].toMap();
    CHECK(holy.value(QStringLiteral("title")).toString() == QStringLiteral("Holy, Holy, Holy"));
    CHECK(holy.value(QStringLiteral("format")).toString() == QStringLiteral("SongSelect file"));
    const auto well = rows[2].toMap();
    CHECK(well.value(QStringLiteral("title")).toString() == QStringLiteral("It Is Well With My Soul"));
    const auto swing = rows[3].toMap();
    CHECK(swing.value(QStringLiteral("title")).toString() == QStringLiteral("Swing Low Sweet Chariot"));
    CHECK(swing.value(QStringLiteral("format")).toString() == QStringLiteral("ChordPro"));
    CHECK(swing.value(QStringLiteral("note")).toString()
          == QStringLiteral("Dropped tabs and chord grids"));

    // Only the rows asked for are saved, once.
    const QVariantList chosen{holy.value(QStringLiteral("row")), swing.value(QStringLiteral("row"))};
    const auto result = library->importReadSongs(chosen);
    CHECK(result.value(QStringLiteral("count")).toInt() == 2);
    CHECK(result.value(QStringLiteral("errors")).toStringList().isEmpty());
    CHECK(library->songs()->rowCount() == 2);
    CHECK(library->importReadSongs(chosen).value(QStringLiteral("count")).toInt() == 0);
    CHECK(library->songs()->rowCount() == 2);

    // Let go without saving.
    (void)read_song_files(*library, paths);
    library->discardReadSongs();
    CHECK(library->importReadSongs({QVariant(0)}).value(QStringLiteral("count")).toInt() == 0);
    CHECK(library->songs()->rowCount() == 2);
}

TEST_CASE("Only the latest read of song files is told and held, and none once let go", "[app]")
{
    MemoryFacade facade;
    const auto dir = std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / "songs" / "import";
    const QStringList passed{QString::fromStdString((dir / "environments.cho").string())};
    const QStringList wanted{QString::fromStdString((dir / "holy_holy.usr").string())};
    auto* library = facade.library();
    QSignalSpy told(library, &LibraryController::songFilesRead);

    // Song files are read one job at a time, so an import of nothing is told
    // after the reads before it.
    (void)library->readSongFiles(passed);
    const auto latest = library->readSongFiles(wanted);
    (void)import_songs(*library, {});
    REQUIRE(told.count() == 1);
    CHECK(told.front().front().toLongLong() == latest);
    CHECK(library->importReadSongs({0, 1}).value(QStringLiteral("count")).toInt() == 1);
    CHECK(cell(*library->songs(), 0, SongListModel::TitleRole).toString()
          == QStringLiteral("Holy, Holy, Holy"));

    (void)library->readSongFiles(wanted);
    library->discardReadSongs();
    (void)import_songs(*library, {});
    CHECK(told.count() == 1);
    CHECK(library->importReadSongs({0}).value(QStringLiteral("count")).toInt() == 0);
}

TEST_CASE("Imported songs are listed as a full refresh lists them", "[app][songs]")
{
    const auto dir = std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / "songs" / "import";
    const auto path = [&](const char* name) { return QString::fromStdString((dir / name).string()); };
    MemoryFacade facade;
    insert_song(facade, "Amazing Grace", "[V1]\nHow sweet the sound");
    insert_song(facade, "How Sweet", "[V1]\nHoly is the morning");
    insert_song(facade, "Morning", "[V1]\nHoly and praise");
    auto* library = facade.library();
    library->refresh_songs();
    auto* songs = library->songs();
    songs->setFilter(QStringLiteral("holy"));
    REQUIRE(songs->rowCount() == 2);
    const QPersistentModelIndex chosen(songs->index(0));
    const auto chosen_id = chosen.data(SongListModel::SongIdRole);
    RowSignals told(*songs);

    (void)import_songs(*library, {path("environments.cho"), path("songselect_2023.txt")});
    (void)read_song_files(*library, {path("holy_holy.usr")});
    (void)library->importReadSongs({0});

    CHECK(songs->search({}).size() == 6);
    // The songs held are not read again, and their rows stay.
    CHECK(told.inserts > 0);
    CHECK(told.total() == told.inserts);
    CHECK(chosen.data(SongListModel::SongIdRole) == chosen_id);
    const auto listed = song_list(*songs);
    library->refresh_songs();
    CHECK(listed == song_list(*songs));
}

TEST_CASE("A Bible is imported off the window's thread, and shows once it is in", "[app]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    auto* library = facade.bibles();
    REQUIRE(library->bibles().isEmpty());

    const auto file = dir.path / "one.xml";
    seventhslide::test::write_file(
        file, R"(<XMLBIBLE biblename="One Verse"><BIBLEBOOK bnumber="43"><CHAPTER cnumber="3">)"
              R"(<VERS vnumber="16">For God so loved</VERS></CHAPTER></BIBLEBOOK></XMLBIBLE>)");
    QSignalSpy told(library, &BibleLibraryController::bibleImported);
    const auto id = library->importBible(QString::fromStdString(file.string()));
    // Asked: nothing in yet, and the answer comes later.
    CHECK(told.isEmpty());
    CHECK(library->bibles().isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return !told.isEmpty(); }, 60000));
    CHECK(told.front().at(0).toLongLong() == id);
    const auto result = told.front().at(1).toMap();
    CHECK(result.value(QStringLiteral("id")).toLongLong() > 0);
    CHECK_FALSE(result.contains(QStringLiteral("error")));
    const auto bible_id = result.value(QStringLiteral("id")).toLongLong();
    const auto bible = facade.bible_repo()->get(bible_id);
    REQUIRE(bible);
    CHECK(bible->name == "One Verse");
    CHECK(facade.open_library().database()->query_int("SELECT COUNT(*) FROM verses") == 1);
    CHECK(library->bibles().size() == 1);

    // A file with no verse says so, and adds nothing.
    const auto empty = dir.path / "empty.xml";
    seventhslide::test::write_file(empty, "<XMLBIBLE biblename=\"Empty\"></XMLBIBLE>");
    const auto none = import_bible(*library, QString::fromStdString(empty.string()));
    CHECK(none.contains(QStringLiteral("error")));
    CHECK(library->bibles().size() == 1);
}

TEST_CASE("SessionFacade titles media by the library's titles, not the file names",
          "[app][services][media]")
{
    // Files are stored under opaque names; what the operator reads, in the
    // rundown and on the live controls, is the title the library gives them.
    MediaFacade facade;
    auto* repo = facade.media_repo();
    repo->upsert_file(MediaKind::Image, "3f2a.png", "Sunrise.png");
    seventhslide::test::add_file(facade, MediaKind::Video, "77c1.mp4", "Countdown.mp4", "v");
    repo->upsert_file(MediaKind::Audio, "9b0e.mp3", "Prelude.mp3");

    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(add_image(*facade.library_show().rundown(), QStringLiteral("3f2a.png")));
    REQUIRE(add_video(*facade.library_show().rundown(), QStringLiteral("77c1.mp4")));
    REQUIRE(add_audio(*facade.library_show().rundown(), QStringLiteral("9b0e.mp3")));
    const auto& items = facade.library_show().session().service_items();
    REQUIRE(items.size() == 3);
    CHECK(items[0].title() == "Sunrise.png");
    CHECK(items[1].title() == "Countdown.mp4");
    CHECK(items[2].title() == "Prelude.mp3");

    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("77c1.mp4")));
    CHECK(facade.library_show().session().focused_stack().program.playback().title == "Countdown.mp4");
    CHECK(facade.library_show().session().focused_stack().program.playback().filename == "77c1.mp4");
}

TEST_CASE("A row's actions are listed with what they can name, set and kept", "[app][services][actions]")
{
    MemoryFacade facade;
    auto& show = facade.library_show();
    auto& rundown = *show.rundown();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    const auto main = QStringLiteral("main");
    const auto lobby = new_stack(facade, "Lobby", "info");
    REQUIRE(rundown.addDivider(QStringLiteral("Walk in")));
    const auto add = [&](const char* title) {
        return add_song(rundown, static_cast<qint64>(insert_song(facade, title, "v1\nLine", "")));
    };
    REQUIRE(add("First"));
    REQUIRE(add("Second"));
    REQUIRE(rundown.addDivider(QStringLiteral("Foyer")));
    REQUIRE(add("Notice"));
    std::vector<qint64> ids;
    for (const auto& item : show.session().service_items()) {
        ids.push_back(*item.item_id);
    }
    REQUIRE(rundown.setItemsStack({ids[1], ids[2]}, main).isEmpty());
    REQUIRE(rundown.setItemsStack({ids[4]}, lobby).isEmpty());

    const auto column = [](const QVariantMap& found, const char* list, const char* key) {
        return values_of(found.value(QString::fromLatin1(list)).toList(), key);
    };
    const auto action = [](const char* type, const char* kind, const QString& target) {
        return QVariantMap{{QStringLiteral("type"), QString::fromLatin1(type)},
                           {QStringLiteral("kind"), QString::fromLatin1(kind)},
                           {QStringLiteral("target"), target},
                           {QStringLiteral("headerOnly"), false}};
    };

    const auto at = [](QVariantMap one, int seconds) {
        one[QStringLiteral("seconds")] = seconds;
        return one;
    };
    const auto of = [](QVariantMap one, const QString& shown) {
        one[QStringLiteral("shown")] = shown;
        return one;
    };

    const auto level = [&action](const QString& strip, const QVariant& gain) {
        auto one = action("mixer", "level", strip);
        one[QStringLiteral("gainDb")] = gain;
        return one;
    };

    // A song's: neither itself nor an item or section on its stack, by the
    // numbers the rundown shows.
    const auto offered = rundown.itemActions(ids[1]);
    CHECK(column(offered, "rows", "title") == QStringList{QStringLiteral("Foyer"), QStringLiteral("Notice")});
    CHECK(column(offered, "rows", "number") == QStringList{QStringLiteral("0"), QStringLiteral("3")});
    CHECK(column(offered, "stacks", "id") == QStringList{main, lobby});
    CHECK(column(offered, "stacks", "own") == QStringList{QStringLiteral("true"), QStringLiteral("false")});
    CHECK(column(offered, "outputs", "name").size() == static_cast<qsizetype>(show.session().outputs().size()));
    CHECK(offered.value(QStringLiteral("actions")).toList().isEmpty());
    // A divider's: anything else.
    CHECK(column(rundown.itemActions(ids[0]), "rows", "title").size() == 4);
    CHECK(column(rundown.itemActions(ids[0]), "stacks", "own")
          == QStringList{QStringLiteral("false"), QStringLiteral("false")});
    CHECK(rundown.itemActions(-1).isEmpty());

    const auto output = QString::fromStdString(show.session().outputs().front().id);
    const auto stack_strip = [](const QString& id) { return QStringLiteral("stack:") + id; };
    const auto output_strip = QStringLiteral("output:") + output;
    // Its own stack's strip too.
    CHECK(column(offered, "strips", "id") == QStringList{stack_strip(main), stack_strip(lobby), output_strip});
    CHECK(column(offered, "strips", "ofOutput")
          == QStringList{QStringLiteral("false"), QStringLiteral("false"), QStringLiteral("true")});
    const QVariantList actions{action("stack", "clear", lobby), action("item", "play", QString::number(ids[4])),
                               action("stack", "blank", main), action("stack", "freeze", lobby),
                               action("output", "unfreeze", output), action("all", "unblank", {}),
                               action("message", "send", QStringLiteral("Please stand")),
                               action("message", "clear", {}), action("media", "pause_media", lobby),
                               at(action("media", "seek_media", lobby), 0),
                               at(action("media", "skip_forward", lobby), 90),
                               at(action("media", "skip_back", lobby), 10),
                               level(stack_strip(main), -12.5), action("mixer", "mute", output_strip),
                               action("mixer", "unmute", stack_strip(lobby)),
                               of(action("output", "hide_stack", output), main),
                               of(action("output", "show_content", output), QStringLiteral("video"))};
    REQUIRE(rundown.setItemActions(ids[1], actions).isEmpty());
    CHECK(rundown.itemActions(ids[1]).value(QStringLiteral("actions")).toList() == actions);
    CHECK(seventhslide::model::actions_of(*facade.service_repo()->get_item(ids[1])).size() == 17);

    // One that cannot be had is refused, and the rest with it.
    CHECK_FALSE(rundown.setItemActions(ids[1], {actions[0], action("item", "play", QString::number(ids[2]))}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("", "", {})}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("message", "", {})}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("output", "clear", lobby)}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("stack", "freeze", main)}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("output", "blank", {})}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("message", "send", QStringLiteral(" "))}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("media", "play_media", main)}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("media", "play_media", {})}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("media", "start_media", lobby)}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("stack", "pause_media", lobby)}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {at(action("media", "seek_media", lobby), -1)}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {at(action("media", "skip_back", lobby), 0)}).isEmpty());
    // A level left out or not a number is never read as 0 dB, the loudest.
    const auto no_level = rundown.setItemActions(ids[1], {action("mixer", "level", stack_strip(main))});
    CHECK(no_level.contains(QStringLiteral("0 dB or lower")));
    for (const QVariant& gain : {QVariant(0.1), QVariant(-96.1), QVariant(std::nan("")), QVariant(QStringLiteral("-6")),
                                 QVariant(QStringLiteral("loud"))}) {
        CHECK(rundown.setItemActions(ids[1], {level(stack_strip(main), gain)}) == no_level);
    }
    CHECK(rundown.setItemActions(ids[1], {level(QStringLiteral("stack:gone"), -6)}).contains(QStringLiteral("stack")));
    CHECK(rundown.setItemActions(ids[1], {level(QStringLiteral("output:") + main, -6)})
              .contains(QStringLiteral("output")));
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("mixer", "mute", {})}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {action("mixer", "louder", stack_strip(main))}).isEmpty());
    const auto hide = action("output", "hide_stack", output);
    CHECK(rundown.setItemActions(ids[1], {hide}) == refusal::stack_gone());
    CHECK(rundown.setItemActions(ids[1], {of(hide, QStringLiteral("gone"))}) == refusal::stack_gone());
    CHECK(rundown.setItemActions(ids[1], {of(action("output", "hide_stack", QStringLiteral("gone")), main)})
          == refusal::output_gone());
    CHECK_FALSE(rundown.setItemActions(ids[1], {of(action("output", "hide_content", output), main)}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], {of(action("stack", "hide_stack", output), main)}).isEmpty());
    CHECK_FALSE(rundown.setItemActions(ids[1], QVariantList(101, action("stack", "clear", lobby))).isEmpty());
    CHECK(rundown.itemActions(ids[1]).value(QStringLiteral("actions")).toList() == actions);

    // A section's can be for its header alone.
    CHECK_FALSE(rundown.itemActions(ids[1]).value(QStringLiteral("section")).toBool());
    CHECK(rundown.itemActions(ids[0]).value(QStringLiteral("section")).toBool());
    auto header = actions;
    for (auto& one : header) {
        auto changed = one.toMap();
        changed[QStringLiteral("headerOnly")] = true;
        one = changed;
    }
    CHECK_FALSE(rundown.setItemActions(ids[1], header).isEmpty());
    REQUIRE(rundown.setItemActions(ids[0], header).isEmpty());
    CHECK(rundown.itemActions(ids[0]).value(QStringLiteral("actions")).toList() == header);

    // Used, the header does those and leaves what is live.
    REQUIRE(show.live()->selectServiceItem(1));
    show.session().set_message({});
    CHECK(show.live()->selectServiceItem(0));
    CHECK(show.session().service_item_index() == 1);
    CHECK(show.session().message().empty());
    REQUIRE(rundown.setItemActions(ids[0], {header[6]}).isEmpty());
    CHECK(show.live()->selectServiceItem(0));
    CHECK(show.session().message() == "Please stand");

    CHECK(rundown.parseMediaTime(QStringLiteral(" 90 ")) == 90);
    CHECK(rundown.parseMediaTime(QStringLiteral("1:30")) == 90);
    CHECK(rundown.parseMediaTime(QStringLiteral("1:15:00")) == 4500);
    for (const char* text : {"", "-5", "1:", "1:75", "soon", "360000"}) {
        CHECK(rundown.parseMediaTime(QString::fromLatin1(text)) == -1);
    }
    CHECK(rundown.mediaTimeText(4500) == QStringLiteral("1:15:00"));

    // Moved to the Lobby, the song can no longer clear it, freeze it, work its media or play what is on it.
    REQUIRE(rundown.setItemsStack({ids[1]}, lobby).isEmpty());
    CHECK(rundown.itemActions(ids[1]).value(QStringLiteral("actions")).toList()
          == QVariantList{actions[2], actions[4], actions[5], actions[6], actions[7], actions[12], actions[13],
                          actions[14], actions[15], actions[16]});
}

TEST_CASE("SessionFacade services: rename, tags, date and delete", "[app][services]")
{
    MemoryFacade facade;
    auto* library = facade.library();
    auto* list = library->services();
    // What the list holds of the one service there is.
    const auto listed = [list] {
        REQUIRE(list->services().size() == 1);
        return list->services().front();
    };

    const auto sid = library->createService(QStringLiteral("Worship"));
    REQUIRE(sid > 0);
    REQUIRE(facade.library_show().rundown()->serviceId() == sid);
    CHECK(listed().id == sid);
    CHECK(listed().service_at == listed().created_at);

    REQUIRE(library->updateService(sid, {{QStringLiteral("name"), QStringLiteral("Worship AM")}}).isEmpty());
    CHECK(listed().name == "Worship AM");

    REQUIRE(library
                ->updateService(sid, {{QStringLiteral("tags"),
                                       QStringList{QStringLiteral("Communion"),
                                                   QStringLiteral(" communion "),
                                                   QStringLiteral("Youth")}}})
                .isEmpty());
    CHECK(listed().tags == std::vector<std::string>{"Communion", "Youth"});

    REQUIRE(library->updateService(sid, {{QStringLiteral("at"), QStringLiteral("2026-08-17T09:30:00")}}).isEmpty());
    CHECK(listed().service_at == "2026-08-17T09:30:00");
    REQUIRE_FALSE(library->updateService(sid, {{QStringLiteral("at"), QStringLiteral("nope")}}).isEmpty());
    REQUIRE(library->updateService(sid, {{QStringLiteral("at"), QString()}}).isEmpty());
    CHECK(listed().service_at.empty());

    REQUIRE(library->deleteService(sid).isEmpty());
    CHECK(facade.library_show().rundown()->serviceId() < 0);
    CHECK(list->services().empty());
    CHECK(library->deleteService(sid) == refusal::service_gone());
}

TEST_CASE("A change to a service is kept whole or not at all", "[app][services]")
{
    MemoryFacade facade;
    auto* library = facade.library();
    const auto sid = library->createService(QStringLiteral("Sunday"));
    REQUIRE(sid > 0);
    const auto stored = [&] { return *facade.service_repo()->get_service(sid); };
    const QVariantMap theme_map{{QStringLiteral("out-main"), QVariantMap{}}};

    // A field refused: nothing is kept, the fields before it included.
    CHECK_FALSE(library
                    ->updateService(sid, {{QStringLiteral("tags"), QStringList{QStringLiteral("Spring")}},
                                          {QStringLiteral("name"), QStringLiteral("  ")}})
                    .isEmpty());
    CHECK_FALSE(library
                    ->updateService(sid, {{QStringLiteral("name"), QStringLiteral("Easter")},
                                          {QStringLiteral("at"), QStringLiteral("soon")}})
                    .isEmpty());
    CHECK(stored().name == "Sunday");
    CHECK(stored().tags.empty());

    // A write that fails part-way (the disk full as the themes are written).
    facade.open_library().database()->exec(
        "CREATE TEMP TRIGGER refuse BEFORE UPDATE OF theme_map ON services "
        "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    CHECK_FALSE(library
                    ->updateService(sid, {{QStringLiteral("name"), QStringLiteral("Easter")},
                                          {QStringLiteral("tags"), QStringList{QStringLiteral("Spring")}},
                                          {QStringLiteral("themeMap"), theme_map}})
                    .isEmpty());
    CHECK(stored().name == "Sunday");
    CHECK(stored().tags.empty());
    CHECK(facade.library_show().rundown()->name() == QStringLiteral("Sunday"));

    // Without the themes, the rest is kept, in one step.
    CHECK(library
              ->updateService(sid, {{QStringLiteral("name"), QStringLiteral("Easter")},
                                    {QStringLiteral("tags"), QStringList{QStringLiteral("Spring")}}})
              .isEmpty());
    CHECK(stored().name == "Easter");
    CHECK(stored().tags == std::vector<std::string>{"Spring"});
    CHECK(facade.library_show().rundown()->name() == QStringLiteral("Easter"));
}

// Stored data is read tolerantly, and the entry point is guarded besides.
TEST_CASE("SessionFacade survives service items with malformed stored data", "[app][bug11]")
{
    MemoryFacade facade;
    const auto sid = facade.service_repo()->create_service("Sunday");
    using namespace seventhslide::model;
    const std::vector<std::pair<std::string_view, nlohmann::json>> items{
        {k_item_type_video, {{"filename", nullptr}, {"loop", "yes"}, {"autoplay", 3.5}}},
        {k_item_type_image, {{"filename", 42}}},
        {k_item_type_image, {{"images", 5}, {"folder_name", 7}}},
        {"bible", {{"chapter", "three"}, {"ref", 16}, {"verses", {{{"verse_num", "1"}, {"text", 2}}}}}},
    };
    for (const auto& [type, data] : items) {
        (void)facade.service_repo()->add_item(sid, type, data);
    }
    REQUIRE(facade.library_show().rundown()->openService(static_cast<qint64>(sid)));
    REQUIRE(facade.library_show().rundown()->items()->rowCount() == static_cast<int>(items.size()));
    QStringList errors;
    QObject::connect(&facade, &SessionFacade::errorOccurred,
                     [&errors](const QString& message) { errors << message; });
    for (int row = 0; row < facade.library_show().rundown()->items()->rowCount(); ++row) {
        INFO("row " << row);
        REQUIRE_NOTHROW((void)facade.library_show().live()->selectServiceItem(row));
        REQUIRE_NOTHROW((void)facade.library_show().program()->nextSlide());
    }
    // Not even a caught failure: the bad fields simply read as absent.
    INFO(errors.join(QStringLiteral(" | ")).toStdString());
    REQUIRE(errors.isEmpty());
}

TEST_CASE("An entry point says what is missing, not that the database is", "[app][errors]")
{
    SessionFacade closed;
    CHECK(closed.library()->deleteSongs({1}) == refusal::no_library());

    MemoryFacade facade;
    auto* library = facade.library();
    CHECK(library->deleteSongs({-1}) == refusal::song_gone());
    CHECK(facade.bibles()->renameBible(-1, QStringLiteral("KJV")) == refusal::bible_gone());
    CHECK(library->updateService(-1, {{QStringLiteral("name"), QStringLiteral("Easter")}}) == refusal::service_gone());
    CHECK(facade.library_show().rundown()->updateSongItem(-1, {}, {}, {}, {}) == refusal::service_item_gone());
}

namespace {

QStringList song_titles(SessionFacade& facade)
{
    return role_values(*facade.library()->songs(), SongListModel::TitleRole);
}

}  // namespace

TEST_CASE("Saving a song updates its row, not the whole library", "[app][songs]")
{
    MemoryFacade facade;
    auto* library = facade.library();
    const auto lyrics = QStringLiteral("[V1]\nOne");
    const auto order = QStringLiteral("v1");
    create_song(facade, QStringLiteral("Amazing Grace"), lyrics, order);
    const auto well = create_song(facade, QStringLiteral("it is well"), lyrics, order);
    // Written behind the window's back, as a sync does: no save shows it.
    facade.open_library().database()->exec(
        "INSERT INTO songs (title, lyrics) VALUES ('Behind', '[V1]\nOne')");

    // Each where the list's title order puts it.
    create_song(facade, QStringLiteral("Be Thou My Vision"), lyrics, order);
    CHECK(song_titles(facade) == QStringList{"Amazing Grace", "Be Thou My Vision", "it is well"});
    REQUIRE(library->updateSong(well, QStringLiteral("Abide With Me"), lyrics, order, {}).isEmpty());
    CHECK(song_titles(facade) == QStringList{"Abide With Me", "Amazing Grace", "Be Thou My Vision"});
    REQUIRE(library->deleteSongs({well}).isEmpty());
    CHECK(song_titles(facade) == QStringList{"Amazing Grace", "Be Thou My Vision"});
    CHECK(library->getSong(well).isEmpty());
    // A search finds a song saved since.
    library->songs()->setFilter(QStringLiteral("vision"));
    CHECK(song_titles(facade) == QStringList{"Be Thou My Vision"});
}

TEST_CASE("Several songs are deleted in one step, one already gone passed over", "[app][songs]")
{
    MemoryFacade facade;
    std::vector<qint64> ids;
    for (const char* title : {"Alpha", "Bravo", "Charlie", "Delta"}) {
        ids.push_back(insert_song(facade, title, "[V1]\nLine"));
    }
    facade.library()->refresh_songs();
    auto* songs = facade.library()->songs();
    REQUIRE(songs->rowCount() == 4);
    auto* library = facade.library();
    REQUIRE(library->deleteSongs({ids[1]}).isEmpty());
    REQUIRE(songs->rowCount() == 3);

    // Alpha and Charlie, the first two rows left, go as one run of rows.
    RowSignals seen(*songs);
    CHECK(library->deleteSongs({ids[0], ids[1], ids[2]}).isEmpty());
    CHECK(songs->rowCount() == 1);
    CHECK(seen.resets == 0);
    CHECK(seen.removes == 1);
    CHECK_FALSE(facade.song_repo()->get(ids[0]).has_value());
    CHECK_FALSE(facade.song_repo()->get(ids[2]).has_value());
    // With none left to delete, they are gone.
    CHECK(library->deleteSongs({ids[0]}) == refusal::song_gone());
}

TEST_CASE("Freeform items and web pages are deleted with folders in one step",
          "[app][freeform][web]")
{
    MemoryFacade facade;
    auto* freeform = facade.freeformLibrary();
    const auto a = freeform->createFreeform(QStringLiteral("A"));
    const auto b = freeform->createFreeform(QStringLiteral("B"));
    const auto folder = freeform->createFolder(QStringLiteral("Folder"));
    REQUIRE(folder >= 0);
    freeform->setFolder(folder);
    const auto c = freeform->createFreeform(QStringLiteral("C"));
    REQUIRE(freeform->deleteItems({b}, {}).isEmpty());
    CHECK(freeform->deleteItems({a, b}, {folder}).isEmpty());
    CHECK_FALSE(facade.freeform_repo()->get_item(a).has_value());
    CHECK_FALSE(facade.freeform_repo()->get_item(c).has_value());
    CHECK(facade.freeform_repo()->folders().children(std::nullopt).empty());
    CHECK(freeform->deleteItems({a}, {}) == refusal::freeform_gone());
    CHECK(freeform->deleteItems({-1}, {}) == refusal::freeform_gone());

    auto* web = facade.webLibrary();
    const auto page = [&](const char* name) {
        return seventhslide::test::save_page(facade, QStringLiteral("https://example.com/"),
                                             {{QStringLiteral("name"), QString::fromUtf8(name)}});
    };
    const auto one = page("One");
    const auto two = page("Two");
    const auto three = page("Three");
    const auto pages = web->createFolder(QStringLiteral("Pages"));
    REQUIRE(pages >= 0);
    REQUIRE(web->moveItems({three}, pages).isEmpty());
    CHECK(web->deleteItems({one, two}, {pages}).isEmpty());
    CHECK(web->page(one).isEmpty());
    CHECK(web->page(two).isEmpty());
    CHECK(web->page(three).isEmpty());
    CHECK(web->browser()->entryIds(QStringLiteral("folder")).isEmpty());
    CHECK(web->deleteItems({one}, {}) == refusal::web_page_gone());
}

TEST_CASE("A service tag added is tidied", "[app][services]")
{
    CHECK(LibraryController::withServiceTag({QStringLiteral("Sunday")}, QStringLiteral("  Easter   Vigil "))
          == QStringList{QStringLiteral("Sunday"), QStringLiteral("Easter Vigil")});
}
