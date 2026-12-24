// A signage program's schedule in the operator's app: entries added from
// every library tab as copies of their own, edited in the program, set to
// play on a stack for a speed and a time, and played by Run schedule as a
// signage machine would, while the library's live content plays on.

#include "fixture_files.hpp"
#include "session_facade_fixture.hpp"

#include "bible_library_controller.hpp"
#include "freeform_library_controller.hpp"
#include "media_controller.hpp"
#include "programs_controller.hpp"
#include "schedule_controller.hpp"
#include "signage_time.hpp"
#include "slide_edit_session.hpp"
#include "web_library_controller.hpp"

#include "returned_records.hpp"
#include "rundown_adds.hpp"
#include "sample_library.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/signage/schedule.hpp>
#include <seventhslide/sync/changed.hpp>
#include <seventhslide/theme/theme_picks.hpp>

#include <QCoreApplication>
#include <QDateTime>
#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

using namespace seventhslide::test::rundown_adds;

using namespace seventhslide::test::facade;
using seventhslide::app::RundownController;
using seventhslide::app::ScheduleController;
using seventhslide::db::MediaKind;
using seventhslide::db::SignageRepository;
using seventhslide::model::SignageEntry;
using seventhslide::session::Land;
using seventhslide::test::after_sync;
using seventhslide::test::bring_back;
using seventhslide::test::k_returned_by;
using seventhslide::test::take_records;

namespace {

/// A library with something of every kind (``fill_sample_library``), and a
/// program, Lobby, open and shown beside it.
struct ProgramOpen {
    struct QtApp {
        QtApp() { seventhslide::test::ensure_qt_application(); }
    } qt_app;
    seventhslide::test::TempDir dir;
    SessionFacade facade;
    seventhslide::test::SampleLibrary lib;
    qint64 program_id = -1;

    ProgramOpen()
    {
        REQUIRE(facade.open_database(dir.path / "library.db"));
        lib = seventhslide::test::fill_sample_library(facade);
        const auto made = facade.programs()->createProgram(QStringLiteral("Lobby"));
        REQUIRE(made.contains(QStringLiteral("id")));
        program_id = made.value(QStringLiteral("id")).toLongLong();
        REQUIRE(facade.openProgram(program_id).isEmpty());
        REQUIRE(schedule() != nullptr);
    }

    [[nodiscard]] ShowConsole& show() { return *facade.other_show(); }
    [[nodiscard]] RundownController& rundown() { return *show().rundown(); }
    [[nodiscard]] ScheduleController* schedule() { return show().schedule(); }
    [[nodiscard]] SignageRepository repo()
    {
        return SignageRepository(*facade.open_library().database());
    }
    [[nodiscard]] std::vector<SignageEntry> entries() { return repo().list_entries(program_id); }
    /// The program's one stack.
    [[nodiscard]] std::string main_stack() { return show().session().stack_defs().front().id; }
    /// What the schedule says of entry ``id``.
    [[nodiscard]] QVariantMap said(std::int64_t id)
    {
        return schedule()->entries().value(QString::number(id)).toMap();
    }
    /// The schedule's queued work done.
    static void settle()
    {
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
    }
};

}  // namespace

TEST_CASE("Every kind of library item is added to a schedule as a copy of its own",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    auto& rundown = t.rundown();
    CHECK(rundown.is_open());
    CHECK(rundown.schedule());
    CHECK(rundown.serviceId() == -1);
    CHECK(rundown.name() == QStringLiteral("Lobby"));
    const auto library_rows = t.facade.library_show().session().service_items().size();

    const auto page = t.facade.webLibrary()->savePage(
        -1, {{QStringLiteral("name"), QStringLiteral("Weather")},
             {QStringLiteral("url"), QStringLiteral("https://example.org/weather")}});
    REQUIRE(page.contains(QStringLiteral("id")));

    // From each tab: Songs, Bibles, Freeform, the media tabs, Web, Live.
    REQUIRE(add_song(rundown, static_cast<qint64>(t.lib.first_song)));
    auto* bibles = t.facade.bibles();
    REQUIRE(bibles->selectBible(t.lib.bible));
    REQUIRE(bibles->resolveBibleRef(QStringLiteral("Psalms 23")).value(QStringLiteral("success")).toBool());
    REQUIRE(add_passage(rundown, 1, 2));
    REQUIRE(add_freeform(rundown, t.lib.freeform));
    REQUIRE(add_image(rundown, QStringLiteral("ocean.png")));
    REQUIRE(add_image_folder(rundown, t.lib.image_folder));
    REQUIRE(add_video(rundown, QStringLiteral("welcome loop.mp4")));
    REQUIRE(add_audio(rundown, QStringLiteral("Prelude in G.mp3")));
    REQUIRE(add_web_page(rundown, page.value(QStringLiteral("id")).toLongLong()));
    REQUIRE(add_live_source(rundown, QStringLiteral("ndi"), QStringLiteral("STUDIO (Camera 1)")));

    const auto entries = t.entries();
    std::vector<std::string> kinds;
    for (const auto& e : entries) {
        kinds.push_back(e.item_type);
        INFO(e.item_type);
        // Each plays on the program's stack for its content, from Now and
        // Forever, at its content's starting speed.
        CHECK(seventhslide::json::str_or(e.data, "stack_id") == t.main_stack());
        CHECK(e.starts_at.empty());
        CHECK(e.ends_at.empty());
        CHECK(e.speed_ms == seventhslide::signage::default_speed_ms(e.item_type));
        // Nothing of how it played in the library.
        for (const auto* gone : {"autoplay", "loop"}) {
            CHECK_FALSE(e.data.contains(gone));
        }
    }
    CHECK(kinds == std::vector<std::string>{"song", "bible", "freeform", "image", "image", "image",
                                            "video", "audio", "web", "live"});
    // The rows the session plays are the entries, as they play.
    const auto& rows = t.show().session().service_items();
    REQUIRE(rows.size() == entries.size());
    CHECK(rows[6].item_id == entries[6].id);
    CHECK(rows[6].data.value("autoplay", false));
    CHECK_FALSE(rows[6].data.value("loop", true));
    // The library's service has none of them.
    CHECK(t.facade.library_show().session().service_items().size() == library_rows);

    // A divider is no entry: refused, and said why.
    QSignalSpy refused(&rundown, &RundownController::errorOccurred);
    CHECK_FALSE(rundown.addDivider(QStringLiteral("Morning")));
    REQUIRE(refused.count() == 1);
    CHECK(t.entries().size() == entries.size());
    // Nor do entries play together.
    CHECK_FALSE(rundown.linkItems({QVariant::fromValue(entries[0].id), QVariant::fromValue(entries[1].id)})
                    .isEmpty());
}

TEST_CASE("Of several entries added together, one refused leaves the rest in their places",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    auto& rundown = t.rundown();
    REQUIRE(add_song(rundown, static_cast<qint64>(t.lib.first_song)));
    REQUIRE(add_freeform(rundown, t.lib.freeform));
    auto* media = t.facade.media_repo();
    const auto folder = media->folders(MediaKind::Video).create("Loops");
    for (const char* name : {"countdown.mp4", "welcome loop.mp4"}) {
        REQUIRE(media->add_folder_item(MediaKind::Video, folder, name));
    }
    // Main on its side: the library's Freeform item has no slides of its shape.
    const auto reshaped = t.show().outputSettings()->updateOutputSettings(
        QStringLiteral("Main"), {{QStringLiteral("canvasWidth"), 1080}, {QStringLiteral("canvasHeight"), 1920}});
    REQUIRE_FALSE(reshaped.contains(QStringLiteral("error")));
    QSignalSpy refused(&rundown, &RundownController::errorOccurred);
    QSignalSpy changed(&rundown, &RundownController::liveChanged);
    const auto of = [](const char* kind, const char* key, const QVariantList& values) {
        return QVariantMap{{QStringLiteral("kind"), QString::fromUtf8(kind)}, {QString::fromUtf8(key), values}};
    };

    CHECK(rundown.addPayload(of("batch", "items",
                                {of("image", "filenames", {QStringLiteral("ocean.png")}),
                                 QVariantMap{{QStringLiteral("kind"), QStringLiteral("freeform")},
                                             {QStringLiteral("freeformId"), t.lib.freeform}},
                                 of("video_folder", "folderIds", {qint64{folder}}),
                                 of("audio", "filenames", {QStringLiteral("Prelude in G.mp3")})}),
                             1));
    std::vector<std::string> kinds;
    for (const auto& e : t.entries()) {
        kinds.push_back(e.item_type);
    }
    CHECK(kinds == std::vector<std::string>{"song", "image", "video", "video", "audio", "freeform"});
    REQUIRE(refused.count() == 1);
    CHECK(refused.front().front().toString().contains(QStringLiteral("shape")));
    CHECK(changed.count() == 1);
}

TEST_CASE("A song's copy keeps its play order and its theme chips, on the program's outputs and themes",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    const QString main = QStringLiteral("Main");
    // A background in ``themes``' Main, told apart by its colour.
    const auto make_bg = [&](seventhslide::app::ThemeController* themes, const char* name,
                             const char* color) {
        const auto made = themes->create(main, QStringLiteral("bg"), QString::fromUtf8(name),
                                         {{QStringLiteral("background_type"), QStringLiteral("color")},
                                          {QStringLiteral("background_color"), QString::fromUtf8(color)}});
        REQUIRE_FALSE(made.contains(QStringLiteral("error")));
        return made.value(QStringLiteral("id")).toString().toStdString();
    };
    auto* library_themes = t.facade.library_show().themes();
    const auto library_dusk = make_bg(library_themes, "Dusk", "#ff0000");
    const auto library_only = make_bg(library_themes, "Library only", "#00ff00");
    auto* program_themes = t.show().themes();
    const auto program_dusk = make_bg(program_themes, "Dusk", "#303030");
    const auto program_default = make_bg(program_themes, "Lobby", "#123456");
    REQUIRE(program_themes->setDefault(main, QStringLiteral("song"), QStringLiteral("bg"),
                                       QString::fromStdString(program_default))
                .isEmpty());

    const auto library_main = t.facade.library_show().session().outputs().front().id;
    const auto program_main = t.show().session().outputs().front().id;
    const auto bg = [](const std::string& output, const std::string& id) {
        return nlohmann::json{{output, {{"song", {{"bg", id}}}}}};
    };
    seventhslide::model::Song song;
    song.title = "Evening hymn";
    song.lyrics = "[V1]\nOne\n\n[C1]\nTwo";
    song.verse_order = "TH1 V1 TH2 C1";
    song.theme_map = {{"active", "a1"},
                      {"arrangements",
                       nlohmann::json::array({{{"id", "a1"},
                                               {"name", "Default"},
                                               {"order", "TH1 V1 TH2 C1"},
                                               {"chips",
                                                {{"TH1", bg(library_main, library_dusk)},
                                                 {"TH2", bg(library_main, library_only)}}}}})}};
    const auto song_id = t.facade.song_repo()->insert(song);
    t.facade.refresh_library();

    REQUIRE(add_song(t.rundown(), static_cast<qint64>(song_id)));
    const auto entries = t.entries();
    REQUIRE(entries.size() == 1);
    CHECK(entries.front().data.at("verse_order") == "TH1 V1 TH2 C1");
    const auto& chips = entries.front().data.at("theme_map").at("arrangements").at(0).at("chips");
    CHECK(chips.at("TH1") == bg(program_main, program_dusk));
    // The program has no theme of its name: its own default.
    CHECK(chips.at("TH2") == bg(program_main, std::string(seventhslide::theme::k_inherit_above)));

    // What the program show plays.
    auto& session = t.show().session();
    REQUIRE(session.select_service_item(0));
    const auto& built = session.focused_stack().program.last_build().outputs.front();
    REQUIRE(built.slide_count() >= 2);
    CHECK(built.theme_for_slide(0).background.color == "#303030");
    CHECK(built.theme_for_slide(built.slide_count() - 1).background.color == "#123456");
}

TEST_CASE("An entry's copy is edited, moved and removed in the program, never in the library",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    auto& rundown = t.rundown();
    REQUIRE(add_song(rundown, static_cast<qint64>(t.lib.first_song)));
    REQUIRE(add_image(rundown, QStringLiteral("ocean.png")));
    const auto song = t.entries().front();
    const auto library_song = t.facade.song_repo()->get(t.lib.first_song);
    REQUIRE(library_song);

    // The song's copy, edited with the song editor a service row uses.
    const auto item = rundown.songItem(song.id);
    CHECK(item.value(QStringLiteral("title")).toString() == QString::fromStdString(library_song->title));
    CHECK_FALSE(item.value(QStringLiteral("canReset")).toBool());
    REQUIRE(rundown.updateSongItem(song.id, QStringLiteral("Welcome song"), QStringLiteral("[V1]\nHello"),
                                   QStringLiteral("v1"))
                .isEmpty());
    CHECK(seventhslide::json::str_or(t.entries().front().data, "title") == "Welcome song");
    CHECK(t.facade.song_repo()->get(t.lib.first_song)->title == library_song->title);
    // Its timing is the entry's, untouched by an edit of its copy.
    CHECK(t.entries().front().speed_ms == song.speed_ms);

    // Moved and removed.
    REQUIRE(rundown.moveItemTo(0, 1));
    CHECK(t.entries().back().id == song.id);
    REQUIRE(rundown.removeItems({QVariant::fromValue(song.id)}).isEmpty());
    REQUIRE(t.entries().size() == 1);
    CHECK(t.entries().front().item_type == "image");
}

TEST_CASE("An entry's stack, speed and times are kept, and what cannot be is refused",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    auto& rundown = t.rundown();
    REQUIRE(add_song(rundown, static_cast<qint64>(t.lib.first_song)));
    REQUIRE(add_image(rundown, QStringLiteral("ocean.png")));
    REQUIRE(add_image(rundown, QStringLiteral("forest.png")));
    ProgramOpen::settle();
    const auto ids = [&] {
        std::vector<std::int64_t> out;
        for (const auto& e : t.entries()) {
            out.push_back(e.id);
        }
        return out;
    }();
    auto* schedule = t.schedule();
    const auto main = QString::fromStdString(t.main_stack());

    const auto picture = schedule->entry(ids[1]);
    CHECK(picture.value(QStringLiteral("pace")) == QStringLiteral("hold"));
    CHECK(picture.value(QStringLiteral("stackId")) == main);
    CHECK(t.said(ids[1]).value(QStringLiteral("speedText")) == QStringLiteral("10 s"));
    CHECK(t.said(ids[1]).value(QStringLiteral("timesText")) == QStringLiteral("Now – Forever"));
    CHECK(t.said(ids[0]).value(QStringLiteral("speedText")) == QStringLiteral("8 s a step"));

    // A step is a second or more; a time is whole seconds.
    CHECK_FALSE(schedule->setEntry(ids[0], main, 500, {}, {}).isEmpty());
    CHECK_FALSE(schedule->setEntry(ids[0], main, 0, {}, {}).isEmpty());
    // An end at or before the start, refused; nothing kept.
    CHECK_FALSE(schedule->timesRefusal(QStringLiteral("2026-12-01T09:00:00"),
                                       QStringLiteral("2026-12-01T09:00:00"))
                    .isEmpty());
    CHECK_FALSE(schedule
                    ->setEntry(ids[1], main, 10000, QStringLiteral("2026-12-01T09:00:00"),
                               QStringLiteral("2026-12-01T08:00:00"))
                    .isEmpty());
    CHECK(t.entries()[1].starts_at.empty());
    // A stack that is not the program's, refused.
    CHECK_FALSE(schedule->setEntry(ids[1], QStringLiteral("nowhere"), 10000, {}, {}).isEmpty());

    // Kept: a picture held Until it ends from nine on the first of December.
    REQUIRE(schedule
                ->setEntry(ids[1], main, 0, QStringLiteral("2026-12-01T09:00:00"), {})
                .isEmpty());
    const auto kept = t.entries()[1];
    CHECK(kept.speed_ms == 0);
    CHECK(kept.starts_at == "2026-12-01T09:00:00");
    CHECK(kept.ends_at.empty());
    ProgramOpen::settle();
    CHECK(t.said(ids[1]).value(QStringLiteral("speedText")) == QStringLiteral("Until it ends"));
    CHECK(t.said(ids[1]).value(QStringLiteral("timesText")).toString().endsWith(QStringLiteral("Forever")));
    // It holds its stack for good: the forest picture after it, due no
    // earlier, is never reached; the song before it, due from Now, plays.
    REQUIRE(schedule
                ->setEntry(ids[2], main, 10000, QStringLiteral("2026-12-02T09:00:00"), {})
                .isEmpty());
    ProgramOpen::settle();
    CHECK(t.said(ids[2]).value(QStringLiteral("neverReached")).toBool());
    CHECK_FALSE(t.said(ids[0]).value(QStringLiteral("neverReached")).toBool());

    // A stack named that has gone: marked, and it plays on its content's.
    auto data = t.entries()[0].data;
    data["stack_id"] = "gone";
    t.repo().replace_entry_data(ids[0], data);
    t.schedule()->program_changed();
    ProgramOpen::settle();
    CHECK(t.said(ids[0]).value(QStringLiteral("stackGone")).toBool());
    CHECK(schedule->entry(ids[0]).value(QStringLiteral("stackId")) == main);
}

TEST_CASE("A schedule's times are read in its program's time zone, across daylight saving",
          "[app][signage][schedule]")
{
    using seventhslide::app::instant_in;
    const QTimeZone london(QByteArrayLiteral("Europe/London"));
    REQUIRE(london.isValid());
    const auto utc = [](const char* text) {
        return QDateTime::fromString(QString::fromLatin1(text), Qt::ISODate).toMSecsSinceEpoch();
    };
    // Winter is GMT, summer BST.
    CHECK(instant_in(london, "2026-01-10T09:00:00") == utc("2026-01-10T09:00:00Z"));
    CHECK(instant_in(london, "2026-07-10T09:00:00") == utc("2026-07-10T08:00:00Z"));
    // 01:30 on 29 March 2026 never happens there: the first instant after
    // the gap, 02:00 BST.
    CHECK(instant_in(london, "2026-03-29T01:30:00") == utc("2026-03-29T01:00:00Z"));
    // 01:30 on 25 October 2026 happens twice: the first, in BST.
    CHECK(instant_in(london, "2026-10-25T01:30:00") == utc("2026-10-25T00:30:00Z"));
    // Now and Forever, and what is no time, are none.
    CHECK_FALSE(instant_in(london, ""));
    CHECK_FALSE(instant_in(london, "soon"));
}

TEST_CASE("Run schedule plays the program as a machine would, and the library plays on",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    auto& library = t.facade.library_show();
    library.live()->play_song(demo_song(), Land::Live);
    QCoreApplication::processEvents();
    const auto library_title = library.live()->current_title();
    auto& rundown = t.rundown();
    REQUIRE(add_image(rundown, QStringLiteral("ocean.png")));
    REQUIRE(add_image(rundown, QStringLiteral("forest.png")));
    REQUIRE(add_image(rundown, QStringLiteral("not here.png")));
    ProgramOpen::settle();
    const auto entries = t.entries();
    auto* schedule = t.schedule();
    const auto main = QString::fromStdString(t.main_stack());
    for (const auto& e : entries) {
        REQUIRE(schedule->setEntry(e.id, main, 1000, {}, {}).isEmpty());
    }
    ProgramOpen::settle();
    auto& session = t.show().session();
    CHECK(session.occupied_stacks().empty());

    QSignalSpy running(schedule, &ScheduleController::runningChanged);
    REQUIRE(schedule->setRunning(true).isEmpty());
    CHECK(running.count() == 1);
    CHECK(schedule->running());
    // The first entry plays at once, on the program's stack, live.
    CHECK(session.service_item_index_on(t.main_stack()) == 0);
    CHECK(session.auto_advance(t.main_stack()).enabled);
    // A picture not on this computer is passed over, and said so.
    CHECK_FALSE(t.said(entries[2].id).value(QStringLiteral("problem")).toString().isEmpty());

    // After its second, the next; the one not here is passed over, and the
    // stack, Loop on, goes round to the first.
    CHECK(QTest::qWaitFor([&] { return session.service_item_index_on(t.main_stack()) == 1; }, 5000));
    CHECK(QTest::qWaitFor([&] { return session.service_item_index_on(t.main_stack()) == 0; }, 5000));
    // The library's live song was never touched.
    CHECK(library.live()->current_title() == library_title);

    // Switched off: what it played clears.
    REQUIRE(schedule->setRunning(false).isEmpty());
    CHECK_FALSE(schedule->running());
    CHECK(session.occupied_stacks().empty());
    CHECK(t.said(entries[2].id).value(QStringLiteral("problem")).toString().isEmpty());
    CHECK(library.live()->current_title() == library_title);
}

TEST_CASE("A schedule's videos start though the library's wait for Play", "[app][signage][schedule][mpv]")
{
    ProgramOpen t;
    seventhslide::test::copy_video("solid_3366cc_64x36_20s.mp4", t.facade.media_root() / "videos" / "lobby.mp4");
    REQUIRE(t.facade.updateAppSettings({{QStringLiteral("autoplayVideos"), false}}).isEmpty());
    REQUIRE(add_video(t.rundown(), QStringLiteral("lobby.mp4")));
    ProgramOpen::settle();

    REQUIRE(t.schedule()->setRunning(true).isEmpty());
    const auto& program = t.show().session().find_stack(t.main_stack())->program;
    REQUIRE(program.video_mode_active());
    CHECK(QTest::qWaitFor([&] { return program.media_position_sec() > 0.1; }, 10000));
}

TEST_CASE("A schedule's entries follow the files they name as they go and come back", "[app][signage][schedule]")
{
    ProgramOpen t;
    REQUIRE(add_image(t.rundown(), QStringLiteral("ocean.png")));
    REQUIRE(add_image(t.rundown(), QStringLiteral("forest.png")));
    ProgramOpen::settle();
    const auto entries = t.entries();
    auto* schedule = t.schedule();
    REQUIRE(schedule->setRunning(true).isEmpty());
    const auto problem = [&] { return t.said(entries[1].id).value(QStringLiteral("problem")).toString(); };
    CHECK(problem().isEmpty());

    const auto file = t.facade.media()->resolve_media_path(QStringLiteral("images"), QStringLiteral("forest.png"));
    std::filesystem::rename(file, t.dir.path / "away.png");
    t.facade.files_changed();
    ProgramOpen::settle();
    CHECK_FALSE(problem().isEmpty());
    std::filesystem::rename(t.dir.path / "away.png", file);
    t.facade.files_changed();
    ProgramOpen::settle();
    CHECK(problem().isEmpty());
}

TEST_CASE("A program's stacks go by its schedule: auto-advance is refused", "[app][signage][schedule]")
{
    ProgramOpen t;
    auto* stacks = t.show().stacks();
    const auto stack = QString::fromStdString(t.main_stack());
    CHECK_FALSE(stacks->setAutoAdvance(stack, true, 1, false).isEmpty());
    CHECK_FALSE(t.show().session().auto_advance(t.main_stack()).enabled);
    auto* library = t.facade.library_show().stacks();
    CHECK(library->setAutoAdvance(library->focusedStackId(), true, 1, false).isEmpty());
}

TEST_CASE("An edit to a playing entry's copy shows at once, where it stands",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    auto& rundown = t.rundown();
    REQUIRE(add_song(rundown, static_cast<qint64>(t.lib.first_song)));
    ProgramOpen::settle();
    const auto song = t.entries().front();
    auto* schedule = t.schedule();
    REQUIRE(schedule->setEntry(song.id, QString::fromStdString(t.main_stack()), 60000, {}, {})
                .isEmpty());
    REQUIRE(schedule->setRunning(true).isEmpty());
    ProgramOpen::settle();
    auto& session = t.show().session();
    REQUIRE(session.service_item_index_on(t.main_stack()) == 0);
    const auto& program = session.focused_stack().program;
    // A step on, by hand.
    REQUIRE(session.next_slide_on({t.main_stack()}));
    const auto at = program.player().line_cursor();
    REQUIRE(at > 0);

    // Retitled, its words as they were.
    const auto copy = rundown.songItem(song.id);
    REQUIRE(rundown.updateSongItem(song.id, QStringLiteral("Welcome song"),
                                   copy.value(QStringLiteral("lyrics")).toString(),
                                   copy.value(QStringLiteral("verseOrder")).toString())
                .isEmpty());
    ProgramOpen::settle();
    // Shown in place: the same turn, where it stood, with the new words.
    CHECK(program.song().title == "Welcome song");
    CHECK(program.player().line_cursor() == at);
    CHECK(session.service_item_index_on(t.main_stack()) == 0);
    CHECK(schedule->running());
    REQUIRE(schedule->setRunning(false).isEmpty());
}

TEST_CASE("A time zone this computer does not know refuses Run schedule, and a time in the hour "
          "the clocks skip is read there",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    REQUIRE(add_image(t.rundown(), QStringLiteral("ocean.png")));
    auto* schedule = t.schedule();

    // The clocks skip 01:00 to 02:00 on 29 March 2026 in London: an entry
    // from 01:10 to 01:40 would end as it starts.
    t.repo().set_time_zone(t.program_id, "Europe/London");
    schedule->program_changed();
    ProgramOpen::settle();
    CHECK(schedule->timeZone() == QStringLiteral("Europe/London"));
    CHECK_FALSE(schedule
                    ->timesRefusal(QStringLiteral("2026-03-29T01:10:00"),
                                   QStringLiteral("2026-03-29T01:40:00"))
                    .isEmpty());
    CHECK(schedule
              ->timesRefusal(QStringLiteral("2026-03-29T01:10:00"),
                             QStringLiteral("2026-03-29T02:10:00"))
              .isEmpty());

    // A zone from a newer time zone list than this computer's: said as it
    // is, and Run schedule refused, as is one already running.
    REQUIRE(schedule->setRunning(true).isEmpty());
    QSignalSpy errors(schedule, &ScheduleController::errorOccurred);
    t.repo().set_time_zone(t.program_id, "Mars/Olympus_Mons");
    schedule->program_changed();
    ProgramOpen::settle();
    CHECK(schedule->timeZone() == QStringLiteral("Mars/Olympus_Mons"));
    CHECK_FALSE(schedule->running());
    CHECK(errors.count() == 1);
    CHECK(t.show().session().occupied_stacks().empty());
    CHECK_FALSE(schedule->setRunning(true).isEmpty());
    CHECK_FALSE(schedule->running());
}

TEST_CASE("A program deleted while its schedule runs closes, and the library plays on",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    auto& library = t.facade.library_show();
    library.live()->play_song(demo_song(), Land::Live);
    QCoreApplication::processEvents();
    const auto library_title = library.live()->current_title();
    REQUIRE(add_image(t.rundown(), QStringLiteral("ocean.png")));
    REQUIRE(t.schedule()->setRunning(true).isEmpty());
    ProgramOpen::settle();
    REQUIRE_FALSE(t.show().session().occupied_stacks().empty());

    SECTION("here")
    {
        REQUIRE(t.facade.programs()->deleteProgram(t.program_id).isEmpty());
    }
    SECTION("on another computer")
    {
        REQUIRE(t.repo().delete_program(t.program_id));
        seventhslide::sync::Changed changed;
        changed.add_all("signage_programs");
        changed.add_all("signage_entries");
        t.facade.reload_after_sync(changed);
    }
    ProgramOpen::settle();
    CHECK(t.facade.other_show() == nullptr);
    CHECK(&t.facade.shown_show() == &library);
    CHECK(library.live()->current_title() == library_title);
}

TEST_CASE("The Freeform editor edits an entry's copy on the program's outputs, and saves it there",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    REQUIRE(add_freeform(t.rundown(), t.lib.freeform));
    const auto entry = t.entries().front();
    auto* edit = t.facade.slideEdit();
    REQUIRE(edit->openEntry(t.schedule(), entry.id));
    // Designed in the program's show: its outputs, its themes.
    CHECK(edit->themes() == t.show().themes());
    CHECK(t.facade.designedShow() == &t.show());
    REQUIRE(edit->setName(QStringLiteral("Lobby welcome")).isEmpty());
    REQUIRE(edit->save().isEmpty());
    CHECK(seventhslide::json::str_or(t.entries().front().data, "name") == "Lobby welcome");
    // The library's item is as it was.
    CHECK(t.facade.freeform_repo()->get_item(t.lib.freeform)->name == "Welcome");
    // The editor is the library's again for its next item.
    CHECK(edit->openFreeform(t.lib.freeform));
    CHECK(edit->themes() == t.facade.library_show().themes());
    edit->cancel();
}

TEST_CASE("The program open, and an entry open in the Freeform editor, are found again when they come back",
          "[app][signage][schedule][sync]")
{
    ProgramOpen t;
    auto& db = *t.facade.open_library().database();
    const auto& show = t.show();
    REQUIRE(add_freeform(t.rundown(), t.lib.freeform));
    auto* edit = t.facade.slideEdit();
    const auto entry = t.entries().front().id;
    REQUIRE(edit->openEntry(t.schedule(), entry));
    REQUIRE(edit->setName(QStringLiteral("Lobby welcome")).isEmpty());
    SECTION("the entry")
    {
        bring_back(db, take_records(db, {{"signage_entries", entry}}));
        after_sync(t.facade, {"signage_entries"});
    }
    SECTION("the program, and all it has")
    {
        const auto output = db.query_int("SELECT id FROM signage_outputs", -1);
        bring_back(db, take_records(db, {{"signage_programs", t.program_id},
                                         {"signage_outputs", output},
                                         {"signage_entries", entry}}));
        after_sync(t.facade, {"signage_programs", "signage_outputs", "signage_entries"});
        t.program_id += k_returned_by;
    }
    // The same show, with the editor's work in it.
    REQUIRE(t.facade.other_show() == &show);
    CHECK(t.facade.openProgramName() == QStringLiteral("Lobby"));
    REQUIRE(edit->save().isEmpty());
    REQUIRE(t.entries().size() == 1);
    CHECK(t.entries().front().id == entry + k_returned_by);
    CHECK(seventhslide::json::str_or(t.entries().front().data, "name") == "Lobby welcome");
    // What is added and set goes to the program.
    REQUIRE(add_image(t.rundown(), QStringLiteral("ocean.png")));
    CHECK(t.entries().size() == 2);
    REQUIRE_FALSE(t.show()
                      .outputSettings()
                      ->updateOutputSettings(QStringLiteral("Main"), {{QStringLiteral("canvasWidth"), 1280},
                                                                      {QStringLiteral("canvasHeight"), 720}})
                      .contains(QStringLiteral("error")));
    CHECK(t.repo().load_outputs(t.program_id).front().canvas_width == 1280);
}

TEST_CASE("Entries changed on another computer reach the open program's schedule",
          "[app][signage][schedule]")
{
    ProgramOpen t;
    REQUIRE(add_image(t.rundown(), QStringLiteral("ocean.png")));
    // An entry added there, as sync writes it.
    SignageEntry arrived;
    arrived.item_type = "image";
    arrived.data = {{"filename", "forest.png"}, {"title", "forest.png"}, {"stack_id", t.main_stack()}};
    arrived.speed_ms = 5000;
    (void)t.repo().add_entry(t.program_id, arrived);
    seventhslide::sync::Changed changed;
    changed.add_all("signage_entries");
    t.facade.reload_after_sync(changed);
    ProgramOpen::settle();
    REQUIRE(t.show().session().service_items().size() == 2);
    CHECK(t.said(t.entries().back().id).value(QStringLiteral("speedText")) == QStringLiteral("5 s"));
}
