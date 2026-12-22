// The facade as a whole: libraries and their switching, settings, profiles, errors and the wiring between controllers.

#include "advance_timer.hpp"
#include "already_running.hpp"
#include "destination_rows.hpp"
#include "refusals.hpp"
#include "font_controller.hpp"
#include "rundown_adds.hpp"
#include "session_facade_fixture.hpp"
#include "show_engine.hpp"
#include "stack_controller.hpp"
#include "store_file_helpers.hpp"
#include "test_wait.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/library/audio_mix_store.hpp>
#include <seventhslide/library/console_store.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/machine_settings.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/render/mpv_media_player.hpp>
#include <seventhslide/session/auto_advance.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>
#include <seventhslide/sync/changed.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide::test::rundown_adds;

namespace MediaKindQml = seventhslide::app::MediaKindQml;

using namespace seventhslide::test::facade;
namespace refusal = seventhslide::app::refusal;

TEST_CASE("SessionFacade app settings CCLI priority remote fonts", "[app]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());

    auto cur = facade.getAppSettings();
    REQUIRE_FALSE(cur.contains(QStringLiteral("previewVideoMode")));
    REQUIRE_FALSE(cur.contains(QStringLiteral("bundleLocalFonts")));
    REQUIRE_FALSE(cur.value(QStringLiteral("remoteEnabled")).toBool());

    QVariantMap fields;
    fields.insert(QStringLiteral("organizationName"), QStringLiteral(" Grace Church "));
    fields.insert(QStringLiteral("ccliLicenceNumber"), QStringLiteral("  998877 "));
    fields.insert(QStringLiteral("themePriority"),
                  QVariantList{QStringLiteral("global"),
                               QStringLiteral("service"),
                               QStringLiteral("content")});
    fields.insert(QStringLiteral("remoteEnabled"), true);
    fields.insert(QStringLiteral("remotePin"), QStringLiteral("246810"));
    REQUIRE(facade.updateAppSettings(fields).isEmpty());

    REQUIRE(facade.remoteEnabled());
    REQUIRE(facade.library_show().session().ccli_licence_number() == "998877");
    REQUIRE(facade.library_show().session().theme_priority().front() == "global");

    cur = facade.getAppSettings();
    REQUIRE(cur.value(QStringLiteral("ccliLicenceNumber")).toString()
            == QStringLiteral("998877"));
    REQUIRE(cur.value(QStringLiteral("remotePin")).toString() == QStringLiteral("246810"));
    REQUIRE(cur.value(QStringLiteral("organizationName")).toString()
            == QStringLiteral("Grace Church"));
    REQUIRE(cur.value(QStringLiteral("themePriority")).toList().front().toString()
            == QStringLiteral("global"));
    REQUIRE_FALSE(cur.contains(QStringLiteral("previewVideoMode")));
}

TEST_CASE("A remote PIN shorter than six digits is refused, and nothing is saved", "[app]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    const auto save = [&facade](const QString& pin) {
        return facade.updateAppSettings({{QStringLiteral("remotePin"), pin},
                                         {QStringLiteral("organizationName"), pin}});
    };
    REQUIRE(save(QStringLiteral("246810")).isEmpty());

    for (const auto* refused : {"2468", "24681", "24681x", "secret pin"}) {
        CAPTURE(refused);
        CHECK_FALSE(save(QString::fromLatin1(refused)).isEmpty());
        CHECK(facade.remotePin() == QStringLiteral("246810"));
        CHECK(facade.getAppSettings().value(QStringLiteral("organizationName")).toString()
              == QStringLiteral("246810"));
    }

    // Spaces around it are not part of it, and none at all is allowed.
    CHECK(save(QStringLiteral(" 12345678 ")).isEmpty());
    CHECK(facade.remotePin() == QStringLiteral("12345678"));
    CHECK(save(QString()).isEmpty());
    CHECK(facade.remotePin().isEmpty());
}

TEST_CASE("This computer's settings outlive a damaged machine.json, and a change lasts the run", "[app]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "machine.json";
    const auto set = [](bool on) { return QVariantMap{{QStringLiteral("remoteEnabled"), on}}; };
    {
        SessionFacade facade;
        REQUIRE(facade.init_libraries(tmp.path));
        REQUIRE(facade.updateAppSettings({{QStringLiteral("remoteEnabled"), true},
                                          {QStringLiteral("remotePin"), QStringLiteral("246810")}})
                    .isEmpty());
    }
    auto doc = nlohmann::json::parse(seventhslide::test::file_bytes(file));
    doc["libraries"] = {{"not a library", "x"}};
    const bool parses = GENERATE(true, false);
    const auto bytes = parses ? doc.dump() : "{ not json";
    seventhslide::test::write_file_bytes(file, bytes);

    SessionFacade facade;
    QSignalSpy errors(&facade, &SessionFacade::errorOccurred);
    REQUIRE(facade.init_libraries(tmp.path));
    CHECK(facade.remoteEnabled() == parses);
    CHECK(facade.remotePin() == (parses ? QStringLiteral("246810") : QString()));
    // Turned off and on, for this run.
    REQUIRE(facade.updateAppSettings(set(!parses)).isEmpty());
    CHECK(facade.remoteEnabled() == !parses);
    REQUIRE(facade.updateAppSettings(set(true)).isEmpty());
    CHECK(facade.remoteEnabled());
    CHECK(facade.library_show().stacks()->setTakeFadeMs(1200).isEmpty());
    CHECK(facade.library_show().stacks()->takeFadeMs() == 1200);
    CHECK(seventhslide::test::file_bytes(file) == bytes);
    // Said once.
    REQUIRE(seventhslide::test::wait_until([&] { return !errors.isEmpty(); }));
    REQUIRE(errors.size() == 1);
    const auto said = errors.front().front().toString().toStdString();
    CHECK_THAT(said, Catch::Matchers::ContainsSubstring("machine.json, is damaged")
                         && Catch::Matchers::ContainsSubstring("last only until SeventhSlide is closed"));
}

TEST_CASE("A stack's auto-advance settings are always whole: the defaults where it has none", "[app]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::session::AutoAdvanceState defaults;
    const auto check_defaults = [&](const QVariantMap& state) {
        CHECK(state.value(QStringLiteral("enabled")) == QVariant(defaults.enabled));
        CHECK(state.value(QStringLiteral("intervalSec")) == QVariant(defaults.interval_ms / 1000));
        CHECK(state.value(QStringLiteral("loop")) == QVariant(defaults.loop));
    };
    const auto stack = facade.library_show().stacks()->focusedStackId();
    REQUIRE_FALSE(stack.isEmpty());
    check_defaults(facade.library_show().stacks()->autoAdvanceFor(stack));
    check_defaults(facade.library_show().stacks()->autoAdvanceFor(QString()));
    check_defaults(facade.library_show().stacks()->autoAdvanceFor(QStringLiteral("no-such-stack")));

    REQUIRE(facade.library_show().stacks()->setAutoAdvance(stack, true, 12, true).isEmpty());
    const auto state = facade.library_show().stacks()->autoAdvanceFor(stack);
    CHECK(state.value(QStringLiteral("intervalSec")).toInt() == 12);
    CHECK(state.value(QStringLiteral("loop")).toBool());
}

TEST_CASE("A stack's auto-advance steps on its show's clock, an interval from when it is set, and is "
          "presented once",
          "[app][auto-advance]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& show = facade.library_show();
    auto song = demo_song();
    song.lyrics = "---[Verse:1]---\nOne\n[---][---]\nTwo\n[---][---]\nThree\n";
    song.verse_order = "v1";
    show.live()->play_song(song, seventhslide::session::Land::Live);
    const auto stack = show.stacks()->focusedStackId();
    const auto line = [&] { return show.session().focused_stack().program.player().line_cursor(); };
    REQUIRE(line() == 0);
    QSignalSpy moved(show.stacks(), &seventhslide::app::StackController::liveChanged);

    // The passes the step asks for are all queued while it is heard: a call
    // queued last, as it is heard, comes after each of them.
    int presented_two = 0;
    std::optional<int> after_step;
    QObject here;
    QObject::connect(&show.engine(), &seventhslide::app::ShowEngine::composed, &here, [&] {
        const auto frames = show.session().scene_frames();
        if (!frames.empty() && frames.front().text && !frames.front().text->lines.empty()
            && seventhslide::model::plain_text(frames.front().text->lines.front().runs) == "Two") {
            ++presented_two;
        }
    });
    QObject::connect(&show.engine().advance(), &seventhslide::app::AdvanceTimer::stepped, &here, [&] {
        QMetaObject::invokeMethod(
            &here, [&] { after_step = presented_two; }, Qt::QueuedConnection);
    });

    QElapsedTimer since;
    since.start();
    REQUIRE(show.stacks()->setAutoAdvance(stack, true, 1, false).isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return line() == 1; }, 5000));
    // Both clocks count whole milliseconds, and this one started before the
    // show's clock read when auto-advance was set: the step comes more than
    // 999 ms after it.
    CHECK(since.elapsed() >= 999);
    CHECK(moved.count() == 1);
    CHECK(show.stacks()->advancingStackIds().contains(stack));
    // The line it stepped to, presented once.
    REQUIRE(seventhslide::test::wait_until([&] { return after_step.has_value(); }, 5000));
    CHECK(*after_step == 1);
}

TEST_CASE("New settings, a take, a stack removed and a stack run out each set when auto-advance "
          "next steps",
          "[app][auto-advance]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& show = facade.library_show();
    auto& advance = show.engine().advance();
    auto* stacks = show.stacks();
    const auto stack = stacks->focusedStackId();
    const auto id = stack.toStdString();
    auto song = demo_song();
    song.lyrics = "---[Verse:1]---\nOne\n[---][---]\nTwo\n[---][---]\nThree\n";
    song.verse_order = "v1";
    show.live()->play_song(song, seventhslide::session::Land::Live);
    CHECK_FALSE(advance.next_step_in());

    // Set: an interval from now.
    REQUIRE(stacks->setAutoAdvance(stack, true, 5, true).isEmpty());
    REQUIRE(advance.next_step_in());
    CHECK(*advance.next_step_in() > 4500);
    CHECK(*advance.next_step_in() <= 5000);

    // Taken: what came in has its whole interval, from the end of its
    // transition.
    REQUIRE(stacks->setStackPreview(stack, true).isEmpty());
    show.live()->play_song(song, seventhslide::session::Land::Cue);
    QTest::qWait(300);
    REQUIRE(stacks->transition(stack).isEmpty());
    const auto coming_in = show.session().transition_ms_on(id);
    REQUIRE(advance.next_step_in());
    CHECK(*advance.next_step_in() > coming_in + 4500);
    CHECK(*advance.next_step_in() <= coming_in + 5000);

    // Another stack advancing, then removed: only this one's step is left.
    REQUIRE(stacks->addStack(QStringLiteral("Ticker")).isEmpty());
    const auto ticker = QString::fromStdString(show.session().stack_defs().back().id);
    REQUIRE(ticker != stack);
    REQUIRE(stacks->setAutoAdvance(ticker, true, 1, false).isEmpty());
    CHECK(*advance.next_step_in() <= 1000);
    REQUIRE(stacks->removeStack(ticker).isEmpty());
    REQUIRE(advance.next_step_in());
    CHECK(*advance.next_step_in() > 1000);

    // Run out: nothing is due.
    show.live()->play_song(demo_song(), seventhslide::session::Land::Live);
    REQUIRE(stacks->setAutoAdvance(stack, true, 1, false).isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return stacks->advancingStackIds().isEmpty(); }, 10000));
    CHECK_FALSE(advance.next_step_in());
}

TEST_CASE("A library's folder is deleted only for its typed name, and only when it is the library's alone",
          "[app][library]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    auto* libraries = facade.libraries();
    REQUIRE(libraries->createLibrary(QStringLiteral("Kids")).isEmpty());
    const auto kids = tmp.path / "libraries" / "kids";
    REQUIRE(std::filesystem::is_directory(kids));
    std::ofstream(kids / "media" / "song.png") << "picture";

    const auto listed = [&](const QString& id) {
        return std::ranges::any_of(libraries->libraries(), [&](const QVariant& row) {
            return row.toMap().value(QStringLiteral("id")).toString() == id;
        });
    };

    // Not the name: nothing happens.
    CHECK_FALSE(libraries->deleteLibrary(QStringLiteral("kids"), QStringLiteral("kids")).isEmpty());
    CHECK_FALSE(libraries->deleteLibrary(QStringLiteral("kids"), QString()).isEmpty());
    CHECK(std::filesystem::exists(kids / "media" / "song.png"));
    CHECK(listed(QStringLiteral("kids")));

    // Not the library in use.
    const auto active = libraries->activeLibraryId();
    const auto active_root = libraries->active_library_path().toStdString();
    CHECK_FALSE(libraries->deleteLibrary(active, libraries->activeLibraryName()).isEmpty());
    CHECK(std::filesystem::is_directory(active_root));
    CHECK(listed(active));

    // Not a folder added from elsewhere: it stays listed and on the disk.
    const auto elsewhere = tmp.path / "Downloads" / "Songs";
    std::filesystem::create_directories(elsewhere);
    std::ofstream(elsewhere / "mine.txt") << "not the app's";
    REQUIRE(libraries->attachLibrary(QString::fromStdString(elsewhere.string()), QStringLiteral("Songs")).isEmpty());
    CHECK_FALSE(libraries->deleteLibrary(QStringLiteral("songs"), QStringLiteral("Songs")).isEmpty());
    CHECK(std::filesystem::exists(elsewhere / "mine.txt"));
    CHECK(listed(QStringLiteral("songs")));

    // Its name: off the list, and gone from the disk.
    QSignalSpy changed(libraries, &seventhslide::app::LibraryRegistryController::librariesChanged);
    const QString deleted = libraries->deleteLibrary(QStringLiteral("kids"), QStringLiteral(" Kids "));
    INFO(deleted.toStdString());
    CHECK(deleted.isEmpty());
    CHECK_FALSE(std::filesystem::exists(kids));
    CHECK_FALSE(listed(QStringLiteral("kids")));
    CHECK(changed.count() == 1);
    CHECK(std::filesystem::exists(tmp.path / "libraries.json"));
}

// Only Windows refuses to delete an open file, so what is checked is that no
// video's core is left when the folder goes.
TEST_CASE("A library deleted just after a video played from it has no file of it open",
          "[app][library][mpv]")
{
    seventhslide::test::ensure_qt_application();
    using seventhslide::render::MpvMediaPlayer;
    using namespace std::chrono_literals;
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    auto* libraries = facade.libraries();
    const auto first = libraries->activeLibraryId();
    REQUIRE(libraries->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(libraries->switchLibrary(QStringLiteral("kids")).isEmpty());
    const auto videos = facade.media_root() / "videos";
    std::filesystem::create_directories(videos);
    std::filesystem::copy_file(
        std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / "video" / "solid_3366cc_64x36_20s.mp4",
        videos / "clip.mp4");
    REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
    const int before = MpvMediaPlayer::mpv_cores_for_tests();

    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("clip.mp4"), /*loop=*/true));
    REQUIRE(QTest::qWaitFor(
        [&] { return facade.library_show().program()->mediaPositionSec() > 0.0; }, 10000));
    REQUIRE(libraries->switchLibrary(first).isEmpty());
    const QString why = libraries->deleteLibrary(QStringLiteral("kids"), QStringLiteral("Kids"));
    INFO(why.toStdString());
    CHECK(why.isEmpty());
    CHECK(MpvMediaPlayer::mpv_cores_for_tests() == before);
}

TEST_CASE("A library list that cannot be read is reported at start and left on disk", "[app][library]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "libraries.json";
    const std::string bytes = "{ \"version\": 1, \"libraries\": [ {\"id\": \"kids\", ";
    std::ofstream(file, std::ios::binary) << bytes;

    SessionFacade facade;
    CHECK_FALSE(facade.init_libraries(tmp.path));
    CHECK_FALSE(facade.ready());
    CHECK(facade.databaseError().contains(QString::fromStdString(file.string())));
    CHECK(facade.libraries()->libraries().isEmpty());
    CHECK_FALSE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());

    std::ifstream in(file, std::ios::binary);
    CHECK(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()) == bytes);
    CHECK_FALSE(std::filesystem::exists(tmp.path / "libraries" / "default"));
}

TEST_CASE("A damaged file of this computer's own is told once and left as it is",
          "[app][libraries]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto mixer_file = tmp.path / "audio_mixer.json";
    const auto destinations_file = tmp.path / "destinations.json";
    const auto console_file = tmp.path / "console.json";
    const auto tokens_file = tmp.path / "api_tokens.json";
    const std::string mixer_bytes = R"({"version": 1, "libraries": {"default": )";
    const std::string destinations_bytes = "{";
    const std::string console_bytes = "[]";
    // JSON, but a newer build's: refused, as a damaged one is.
    const std::string tokens_bytes = R"({"version": 2, "tokens": []})";
    seventhslide::test::write_file_bytes(mixer_file, mixer_bytes);
    seventhslide::test::write_file_bytes(destinations_file, destinations_bytes);
    seventhslide::test::write_file_bytes(console_file, console_bytes);
    seventhslide::test::write_file_bytes(tokens_file, tokens_bytes);

    SessionFacade facade;
    QSignalSpy told(&facade, &SessionFacade::errorOccurred);
    REQUIRE(facade.init_libraries(tmp.path));
    // Once the window can hear it: after the start, in one message, as the
    // window shows one at a time.
    REQUIRE(QTest::qWaitFor([&] { return !told.isEmpty(); }, 5000));
    QCoreApplication::processEvents();
    REQUIRE(told.size() == 1);
    const auto message = told.at(0).at(0).toString();
    CHECK(message.contains(QStringLiteral("audio_mixer.json")));
    CHECK(message.contains(QStringLiteral("destinations.json")));
    CHECK(message.contains(QStringLiteral("console.json")));
    // Said to be the newer build's, which reads it, and not damaged.
    CHECK(message.contains(QStringLiteral("api_tokens.json, is version 2, which this build does not read")));
    CHECK_FALSE(message.contains(QStringLiteral("api_tokens.json, is damaged")));

    // A change is kept for this run but not written, and not told again.
    REQUIRE(facade.library_show().mixer()->setGainDb(QStringLiteral("stack"), QStringLiteral("main"), -12.0).isEmpty());
    facade.library_show().mixer()->flush();
    REQUIRE(facade.library_show().stacks()->setStackPreview(QStringLiteral("main"), true).isEmpty());
    CHECK(facade.library_show().session().preview_stack_ids().contains("main"));
    QCoreApplication::processEvents();
    CHECK(told.size() == 1);
    CHECK(seventhslide::test::file_bytes(mixer_file) == mixer_bytes);
    CHECK(seventhslide::test::file_bytes(destinations_file) == destinations_bytes);
    CHECK(seventhslide::test::file_bytes(console_file) == console_bytes);
    CHECK(seventhslide::test::file_bytes(tokens_file) == tokens_bytes);
}

TEST_CASE("A damaged tokens file is told as damaged and left as it is", "[app][libraries]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto tokens_file = tmp.path / "api_tokens.json";
    // JSON, of this build's version, but its tokens are not a list.
    const std::string tokens_bytes = R"({"version": 1, "tokens": {}})";
    seventhslide::test::write_file_bytes(tokens_file, tokens_bytes);

    SessionFacade facade;
    QSignalSpy told(&facade, &SessionFacade::errorOccurred);
    REQUIRE(facade.init_libraries(tmp.path));
    REQUIRE(QTest::qWaitFor([&] { return !told.isEmpty(); }, 5000));
    const auto message = told.at(0).at(0).toString();
    CHECK(message.contains(QStringLiteral("api_tokens.json, is damaged")));
    CHECK_FALSE(message.contains(QStringLiteral("which this build does not read")));
    CHECK(seventhslide::test::file_bytes(tokens_file) == tokens_bytes);
}

TEST_CASE("An output switched off stays off after a restart, in its library only", "[app][library][outputs]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto stage_id = [](SessionFacade& f) {
        return f.library_show().outputSettings()->getOutputSettings(QStringLiteral("Stage")).value(QStringLiteral("id")).toString().toStdString();
    };
    {
        SessionFacade facade;
        REQUIRE(facade.init_libraries(tmp.path));
        REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage")).contains(QStringLiteral("name")));
        REQUIRE(facade.library_show().outputSettings()->setOutputOn(QStringLiteral("Stage"), false).isEmpty());
        REQUIRE_FALSE(facade.library_show().session().output_is_on(stage_id(facade)));
        // Another library has its own outputs, all on.
        REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
        CHECK(facade.library_show().session().outputs_off().empty());
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
        CHECK_FALSE(facade.library_show().session().output_is_on(stage_id(facade)));
    }
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(tmp.path));
    CHECK_FALSE(restarted.library_show().session().output_is_on(stage_id(restarted)));
    CHECK(restarted.library_show().outputsOn()->rowCount() == 1);
    CHECK(restarted.library_show().outputs()->rowCount() == 2);

    REQUIRE(restarted.library_show().outputSettings()->setOutputOn(QStringLiteral("Stage"), true).isEmpty());
    SessionFacade again;
    REQUIRE(again.init_libraries(tmp.path));
    CHECK(again.library_show().session().outputs_off().empty());
}

TEST_CASE("Only a library made here starts with an output; one opened keeps what it has",
          "[app][library][outputs]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    {
        SessionFacade facade;
        REQUIRE(facade.init_libraries(tmp.path));
        // Made at the first start: Main.
        REQUIRE(facade.library_show().outputs()->rowCount() == 1);
        CHECK(facade.library_show().session().outputs().front().name == "Main");
        // The last output goes too.
        REQUIRE(facade.library_show().outputSettings()->deleteOutput(QStringLiteral("Main")).isEmpty());
        CHECK(facade.library_show().outputs()->rowCount() == 0);
        // A library made here starts with Main as well...
        REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
        CHECK(facade.library_show().outputs()->rowCount() == 1);
        // ...and one opened has what it has, none included.
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
        CHECK(facade.library_show().outputs()->rowCount() == 0);
        CHECK(facade.library_show().outputsOn()->rowCount() == 0);
    }
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(tmp.path));
    CHECK(restarted.library_show().outputs()->rowCount() == 0);
    CHECK(restarted.library_show().session().primary_output() == nullptr);
    // Nothing was written for it.
    const auto* entry = restarted.open_library().registry()->active();
    REQUIRE(entry != nullptr);
    REQUIRE(std::filesystem::exists(entry->database_file()));
    auto db = seventhslide::db::Database::open_file(entry->database_file());
    CHECK(db.query_int("SELECT COUNT(*) FROM outputs", -1) == 0);
}

TEST_CASE("A library refuses an output past the most it may have", "[app][library][outputs]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    facade.library_show().session().outputs().resize(seventhslide::model::k_max_outputs);
    const auto created = facade.library_show().outputSettings()->createOutput(QStringLiteral("Spare"));
    CHECK(created.value(QStringLiteral("error")).toString().contains(QStringLiteral("at most 64 outputs")));
    CHECK(facade.library_show().session().outputs().size() == seventhslide::model::k_max_outputs);
}

TEST_CASE("SessionFacade switches libraries and keeps each one separate", "[app][library]")
{
    seventhslide::test::ensure_qt_application();

    namespace fs = std::filesystem;
    const seventhslide::test::TempDir tmp;
    const fs::path& data_dir = tmp.path;

    SessionFacade facade;
    REQUIRE(facade.init_libraries(data_dir));
    REQUIRE(facade.ready());
    REQUIRE(facade.libraries()->libraries().size() == 1);
    REQUIRE(facade.libraries()->activeLibraryId() == QStringLiteral("default"));
    // The default library lives in its own folder, never in the data dir itself.
    REQUIRE(fs::exists(data_dir / "libraries" / "default" / "seventhslide.db"));
    REQUIRE_FALSE(fs::exists(data_dir / "seventhslide.db"));

    Song sunday;
    sunday.title = "Sunday Only";
    sunday.lyrics = "[V1]\nline";
    REQUIRE(facade.song_repo() != nullptr);
    (void)facade.song_repo()->insert(sunday);
    facade.library()->refresh_songs();
    REQUIRE(facade.library()->songs()->rowCount() == 1);

    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(facade.libraries()->libraries().size() == 2);
    // Creating does not switch.
    REQUIRE(facade.libraries()->activeLibraryId() == QStringLiteral("default"));

    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    REQUIRE(facade.ready());
    REQUIRE(facade.libraries()->activeLibraryId() == QStringLiteral("kids"));
    // The bottom bar's names: the library's, and its seeded profile's.
    CHECK(facade.libraries()->activeLibraryName() == QStringLiteral("Kids"));
    CHECK_FALSE(facade.profiles()->activeProfileName().isEmpty());
    // A fresh library starts empty and gets its own database + media root.
    REQUIRE(facade.library()->songs()->rowCount() == 0);
    REQUIRE(fs::exists(data_dir / "libraries" / "kids" / "seventhslide.db"));
    REQUIRE(fs::is_directory(data_dir / "libraries" / "kids" / "media"));
    // Every library seeds its own default profile.
    REQUIRE(facade.profiles()->activeProfileId() >= 0);
    REQUIRE(facade.profiles()->styleProfiles().size() == 1);

    // The active library is never removable - that would strand the session.
    REQUIRE_FALSE(facade.libraries()->removeLibrary(QStringLiteral("kids")).isEmpty());

    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(facade.library()->songs()->rowCount() == 1);

    // The choice survives a restart.
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(data_dir));
    REQUIRE(restarted.libraries()->activeLibraryId() == QStringLiteral("kids"));
    REQUIRE(restarted.library()->songs()->rowCount() == 0);

    // A library whose folder went away says so.
    const auto missing = [&](const QString& id) {
        for (const auto& row : restarted.libraries()->libraries()) {
            if (row.toMap().value(QStringLiteral("id")).toString() == id)
                return row.toMap().value(QStringLiteral("missing")).toBool();
        }
        FAIL("no library " << id.toStdString());
        return false;
    };
    REQUIRE_FALSE(missing(QStringLiteral("default")));
    fs::remove_all(data_dir / "libraries" / "default");
    REQUIRE(missing(QStringLiteral("default")));
    // Its folder cannot be shown, nor one that is not a library.
    REQUIRE_FALSE(restarted.libraries()->showFolder(QStringLiteral("default")).isEmpty());
    REQUIRE_FALSE(restarted.libraries()->showFolder(QStringLiteral("nope")).isEmpty());
}

namespace {

/// The ``app_settings`` of the library at ``root``, read over a connection of
/// its own.
nlohmann::json library_settings(const std::filesystem::path& root)
{
    auto db = seventhslide::db::Database::open_file(seventhslide::library::database_file(root));
    return seventhslide::db::ConfigRepository(db).load_settings();
}

/// Whether a library's ``settings`` hold any of the web remote's.
bool holds_remote_settings(const nlohmann::json& settings)
{
    return settings.contains(seventhslide::model::k_setting_remote_enabled)
           || settings.contains(seventhslide::model::k_setting_web_remote_enabled)
           || settings.contains(seventhslide::model::k_setting_remote_pin)
           || settings.contains(seventhslide::model::k_setting_remote_port);
}

}  // namespace

TEST_CASE("SessionFacade keeps the web remote's settings on this computer", "[app][libraries]")
{
    seventhslide::test::ensure_qt_application();
    namespace fs = std::filesystem;
    const seventhslide::test::TempDir tmp;
    const fs::path data_dir = tmp.path;
    const fs::path grace = data_dir / "libraries" / "default";
    const fs::path kids = data_dir / "libraries" / "kids";

    // Saving writes the remote's to this computer and the rest to the library.
    SessionFacade facade;
    REQUIRE(facade.init_libraries(data_dir));
    REQUIRE(facade
                .updateAppSettings({{QStringLiteral("remoteEnabled"), true},
                                    {QStringLiteral("remotePin"), QStringLiteral("246810")},
                                    {QStringLiteral("remotePort"), 9000},
                                    {QStringLiteral("organizationName"), QStringLiteral("Grace Church")}})
                .isEmpty());
    CHECK(facade.remotePin() == QStringLiteral("246810"));
    CHECK_FALSE(holds_remote_settings(library_settings(grace)));
    CHECK(library_settings(grace).value("organization_name", "") == "Grace Church");

    // Another library has the same remote, and its own settings.
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    CHECK(facade.remotePin() == QStringLiteral("246810"));
    CHECK(facade.remotePort() == 9000);
    REQUIRE(facade
                .updateAppSettings({{QStringLiteral("remotePin"), QStringLiteral("333333")},
                                    {QStringLiteral("organizationName"), QStringLiteral("Kids")}})
                .isEmpty());
    CHECK(facade.remotePin() == QStringLiteral("333333"));
    CHECK_FALSE(holds_remote_settings(library_settings(kids)));
    CHECK(library_settings(kids).value("organization_name", "") == "Kids");

    // Every library, and the next run, see the same remote.
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    CHECK(facade.remotePin() == QStringLiteral("333333"));
    CHECK(facade.getAppSettings().value(QStringLiteral("organizationName")).toString()
          == QStringLiteral("Grace Church"));
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(data_dir));
    CHECK(restarted.remoteEnabled());
    CHECK(restarted.remotePin() == QStringLiteral("333333"));
    CHECK(restarted.remotePort() == 9000);
}

TEST_CASE("Where Listen plays is kept on this computer, and a save in a test opens no device",
          "[app][audio][libraries]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto listen_device = QStringLiteral("listenDevice");
    const auto listen_off = QStringLiteral("listenOff");
    {
        SessionFacade facade;
        REQUIRE(facade.init_libraries(tmp.path));
        // The system's default device until picked.
        auto cur = facade.getAppSettings();
        CHECK(cur.value(listen_device).toString().isEmpty());
        CHECK_FALSE(cur.value(listen_off).toBool());

        QSignalSpy devices(&facade, &SessionFacade::listenDevicesChanged);
        QSignalSpy settings(&facade, &SessionFacade::appSettingsChanged);
        REQUIRE(facade.updateAppSettings({{listen_device, QStringLiteral("usb-headset")},
                                          {listen_off, true}})
                    .isEmpty());
        CHECK(facade.getAppSettings().value(listen_off).toBool());
        CHECK(settings.size() == 1);
        // The device's row may change: the choices are read again.
        CHECK(devices.size() == 1);
        // Turned back on, the device is still the one picked; the device
        // Listen is on (listenDeviceKey) is told again.
        REQUIRE(facade.updateAppSettings({{listen_off, false}}).isEmpty());
        CHECK(devices.size() == 2);
        cur = facade.getAppSettings();
        CHECK_FALSE(cur.value(listen_off).toBool());
        CHECK(cur.value(listen_device).toString() == QStringLiteral("usb-headset"));

        // No test asks for a Listen device: the mixer stays on its timer.
        CHECK(facade.audio().running());
        CHECK(facade.audio().device_name().empty());
    }
    // This computer's, not the library's, and there at the next start.
    const auto library = library_settings(tmp.path / "libraries" / "default");
    CHECK_FALSE(library.contains(seventhslide::model::k_setting_listen_device));
    CHECK_FALSE(library.contains(seventhslide::model::k_setting_listen_off));
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(tmp.path));
    const auto kept = restarted.getAppSettings();
    CHECK(kept.value(listen_device).toString() == QStringLiteral("usb-headset"));
    CHECK_FALSE(kept.value(listen_off).toBool());
}

TEST_CASE("The web remote's switch is kept apart from the API's, and while it is off", "[app]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    {
        SessionFacade facade;
        REQUIRE(facade.init_libraries(tmp.path));
        // On until it is turned off.
        CHECK(facade.webRemoteEnabled());
        CHECK(facade.getAppSettings().value(QStringLiteral("webRemoteEnabled")).toBool());
        // Turned off while the API is off, and the API turned on: the web
        // remote stays off.
        REQUIRE(facade.updateAppSettings({{QStringLiteral("webRemoteEnabled"), false}}).isEmpty());
        REQUIRE(facade.updateAppSettings({{QStringLiteral("remoteEnabled"), true}}).isEmpty());
        CHECK(facade.remoteEnabled());
        CHECK_FALSE(facade.webRemoteEnabled());
        CHECK_FALSE(holds_remote_settings(library_settings(tmp.path / "libraries" / "default")));
    }
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(tmp.path));
    CHECK(restarted.remoteEnabled());
    CHECK_FALSE(restarted.webRemoteEnabled());
    CHECK_FALSE(restarted.getAppSettings().value(QStringLiteral("webRemoteEnabled")).toBool());
}

// Destinations used to be one machine-wide list keyed by output name,
// and every library open deleted the entries its outputs did not name. Two
// libraries whose outputs share a name ("Main") also shared one setup.
TEST_CASE("SessionFacade keeps each library's output destinations", "[app][libraries]")
{
    seventhslide::test::ensure_qt_application();
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const std::filesystem::path data_dir = tmp.path().toStdString();

    const auto titles = [](const seventhslide::render::OutputWindowHost& host) {
        QStringList out;
        for (const auto& d : seventhslide::app::destination_rows(host)) {
            const auto m = d.toMap();
            out << m.value(QStringLiteral("output")).toString() + QLatin1Char('/')
                       + m.value(QStringLiteral("name")).toString();
        }
        return out;
    };

    seventhslide::render::OutputWindowHost host;
    SessionFacade facade;
    facade.set_output_host(&host);
    REQUIRE(facade.init_libraries(data_dir));
    const QString main = QString::fromStdString(facade.library_show().session().primary_output()->name);
    REQUIRE_FALSE(main.isEmpty());
    const QString sunday_main = QString::fromStdString(facade.library_show().session().primary_output()->id);
    const QString sunday = host.add_destination(sunday_main, QStringLiteral("display"));
    REQUIRE_FALSE(sunday.isEmpty());
    REQUIRE(host.set_destination_name(sunday, QStringLiteral("Sanctuary")));

    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    // Same output name, different library: nothing carried over.
    REQUIRE(QString::fromStdString(facade.library_show().session().primary_output()->name) == main);
    REQUIRE(seventhslide::app::destination_rows(host).isEmpty());
    const QString kids_main = QString::fromStdString(facade.library_show().session().primary_output()->id);
    REQUIRE(kids_main != sunday_main);
    const QString kids = host.add_destination(kids_main, QStringLiteral("display"));
    REQUIRE(host.set_destination_name(kids, QStringLiteral("Kids Room")));

    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(titles(host) == QStringList{sunday_main + QStringLiteral("/Sanctuary")});
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    REQUIRE(titles(host) == QStringList{kids_main + QStringLiteral("/Kids Room")});

    // Stored by output id: a rename keeps them, and they survive a restart.
    REQUIRE(facade.library_show().outputSettings()->updateOutputSettings(main, {{QStringLiteral("name"), QStringLiteral("Front")},
                                          {QStringLiteral("canvasWidth"), 1920},
                                          {QStringLiteral("canvasHeight"), 1080}})
                .value(QStringLiteral("error"))
                .toString()
                .isEmpty());
    {
        seventhslide::render::OutputWindowHost host2;
        SessionFacade restarted;
        restarted.set_output_host(&host2);
        REQUIRE(restarted.init_libraries(data_dir));
        REQUIRE(restarted.libraries()->activeLibraryId() == QStringLiteral("kids"));
        REQUIRE(titles(host2) == QStringList{kids_main + QStringLiteral("/Kids Room")});
        REQUIRE(restarted.library_show().session().primary_output()->name == "Front");
    }

    // Deleting the output forgets its destinations for good. (A library keeps
    // at least one output, hence the spare.)
    REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Spare")).value(QStringLiteral("error")).isNull());
    REQUIRE(facade.library_show().outputSettings()->deleteOutput(QStringLiteral("Front")).isEmpty());
    REQUIRE(seventhslide::app::destination_rows(host).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    REQUIRE(seventhslide::app::destination_rows(host).isEmpty());
    // The other library is untouched throughout.
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(titles(host) == QStringList{sunday_main + QStringLiteral("/Sanctuary")});
}

TEST_CASE("SessionFacade profiles switch per-song verse order", "[app][library]")
{
    seventhslide::test::ensure_qt_application();

    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    REQUIRE(facade.ready());

    Song song;
    song.title = "Amazing Grace";
    song.lyrics = "[V1]\nline\n\n[C1]\nchorus";
    song.verse_order = "V1 C1";
    const auto sid = facade.song_repo()->insert(song);
    facade.refresh_library();

    const auto sunday = facade.profiles()->activeProfileId();
    REQUIRE(sunday >= 0);
    REQUIRE(facade.profiles()->createProfile(QStringLiteral("Evening")).isEmpty());

    qint64 evening = -1;
    for (const auto& row : facade.profiles()->styleProfiles()) {
        const auto m = row.toMap();
        if (m.value(QStringLiteral("name")).toString() == QLatin1String("Evening")) {
            evening = m.value(QStringLiteral("id")).toLongLong();
        }
    }
    REQUIRE(evening >= 0);

    REQUIRE(facade.profiles()->activateProfile(evening).isEmpty());
    REQUIRE(facade.profiles()->activeProfileId() == evening);
    // The new profile has no order for the song, which keeps its own.
    REQUIRE(facade.song_repo()->get(sid)->verse_order == "V1 C1");

    facade.song_repo()->set_verse_orders({{sid, "V1 V1 C1"}});
    REQUIRE(facade.profiles()->activateProfile(sunday).isEmpty());
    REQUIRE(facade.song_repo()->get(sid)->verse_order == "V1 C1");

    REQUIRE(facade.profiles()->activateProfile(evening).isEmpty());
    REQUIRE(facade.song_repo()->get(sid)->verse_order == "V1 V1 C1");

    REQUIRE(facade.profiles()->deleteProfile(evening).isEmpty());
    REQUIRE(facade.profiles()->activeProfileId() == sunday);
    REQUIRE_FALSE(facade.profiles()->deleteProfile(sunday).isEmpty());
}

// A profile is the library's: its songs' play orders and theme chips, each
// output's default themes and the theme priority (the same in both profiles
// here). A service's items, and the service's own picks, are their own, so a
// switch leaves them as they are; what an item leaves to the output's default
// plays the default of the profile in use.
TEST_CASE("A profile switch leaves a service's items as they are, and what they leave to the default "
          "follows the profile",
          "[app][library]")
{
    seventhslide::test::ensure_qt_application();

    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto& show = facade.library_show();
    auto* themes = show.themes();
    const QString main = QStringLiteral("Main");
    const auto main_id = show.session().outputs().front().id;

    // Backgrounds told apart by their colour, song themes by their verse gap.
    // The service picks the background; the profile picks the default words.
    const auto make_bg = [&](const char* name, const char* color) {
        const auto made = themes->create(main, QStringLiteral("bg"), QString::fromUtf8(name),
                                         {{QStringLiteral("background_type"), QStringLiteral("color")},
                                          {QStringLiteral("background_color"), QString::fromUtf8(color)}});
        REQUIRE_FALSE(made.contains(QStringLiteral("error")));
        return made.value(QStringLiteral("id")).toString();
    };
    const auto make_text = [&](const char* name, int verse_gap) {
        const auto made = themes->create(main, QStringLiteral("song"), QString::fromUtf8(name),
                                         {{QStringLiteral("verse_gap"), verse_gap}});
        REQUIRE_FALSE(made.contains(QStringLiteral("error")));
        return made.value(QStringLiteral("id")).toString();
    };
    const auto set_default = [&](const QString& text) {
        REQUIRE(themes->setDefault(main, QStringLiteral("song"), QStringLiteral("theme"), text).isEmpty());
    };
    const auto own_bg = make_bg("Own", "#ff0000");
    const auto service_bg = make_bg("Service", "#ffff00");
    const auto own_text = make_text("Own words", 23);
    const auto sunday_text = make_text("Sunday words", 31);
    const auto evening_text = make_text("Evening words", 47);
    set_default(sunday_text);

    // One song's chip picks all its themes; one picks its background and
    // leaves its words to what is above it; one picks nothing.
    const auto chip_song = [&](const char* title, nlohmann::json picks) {
        Song song;
        song.title = title;
        song.lyrics = "[V1]\nOne\n\n[C1]\nTwo";
        song.verse_order = "TH1 V1 C1";
        song.theme_map = song_theme_json_with_chip({{main_id, {{"song", std::move(picks)}}}});
        return facade.song_repo()->insert(song);
    };
    const auto chosen_id = chip_song("Chosen", {{"theme", own_text.toStdString()}, {"bg", own_bg.toStdString()}});
    const auto part_id = chip_song("In part", {{"bg", own_bg.toStdString()}});
    Song plain;
    plain.title = "Plain";
    plain.lyrics = "[V1]\nThree";
    plain.verse_order = "V1";
    const auto plain_id = facade.song_repo()->insert(plain);
    facade.refresh_library();

    // The service picks a background of its own.
    const auto service = facade.library()->createService(QStringLiteral("Morning"));
    REQUIRE(service > 0);
    REQUIRE(facade.library()
                ->updateService(service, {{QStringLiteral("themeMap"),
                                           QVariantMap{{QString::fromStdString(main_id),
                                                        QVariantMap{{QStringLiteral("song"),
                                                                     QVariantMap{{QStringLiteral("bg"),
                                                                                  service_bg}}}}}}}})
                .isEmpty());
    REQUIRE(add_song(*show.rundown(), static_cast<qint64>(chosen_id)));
    REQUIRE(add_song(*show.rundown(), static_cast<qint64>(part_id)));
    REQUIRE(add_song(*show.rundown(), static_cast<qint64>(plain_id)));
    const auto stored = [&] {
        std::vector<nlohmann::json> out;
        for (const auto& item : facade.service_repo()->list_items(service)) {
            out.push_back(item.data);
        }
        out.push_back(facade.service_repo()->get_service(service)->theme_map);
        return out;
    };
    const auto added = stored();
    REQUIRE(added.size() == 4);
    CHECK(added[0].at("verse_order") == "TH1 V1 C1");

    // The background and verse gap row ``row`` of the service plays with.
    const auto plays = [&](int row) {
        REQUIRE(show.live()->selectServiceItem(row));
        const auto theme =
            show.session().focused_stack().program.last_build().outputs.front().theme_for_slide(0);
        return std::pair{theme.background.color, theme.behavior.verse_gap};
    };
    // Each row as it plays under Sunday (``sunday``) or Evening.
    const auto check_rows = [&](bool sunday) {
        const int words = sunday ? 31 : 47;
        CHECK(plays(0) == std::pair{std::string("#ff0000"), 23});
        CHECK(plays(1) == std::pair{std::string("#ff0000"), words});
        CHECK(plays(2) == std::pair{std::string("#ffff00"), words});
        CHECK(stored() == added);
    };
    check_rows(true);

    const auto sunday = facade.profiles()->activeProfileId();
    REQUIRE(sunday >= 0);
    REQUIRE(facade.profiles()->createProfile(QStringLiteral("Evening")).isEmpty());
    qint64 evening = -1;
    for (const auto& row : facade.profiles()->styleProfiles()) {
        const auto m = row.toMap();
        if (m.value(QStringLiteral("name")).toString() == QLatin1String("Evening")) {
            evening = m.value(QStringLiteral("id")).toLongLong();
        }
    }
    REQUIRE(evening >= 0);

    // Evening: a default of its own, and the library's song played its own way.
    REQUIRE(facade.profiles()->activateProfile(evening).isEmpty());
    set_default(evening_text);
    facade.song_repo()->set_verse_orders({{chosen_id, "C1"}});
    facade.song_repo()->set_theme_maps({{chosen_id, nlohmann::json::object()}});
    check_rows(false);

    REQUIRE(facade.profiles()->activateProfile(sunday).isEmpty());
    REQUIRE(facade.song_repo()->get(chosen_id)->verse_order == "TH1 V1 C1");
    check_rows(true);

    REQUIRE(facade.profiles()->activateProfile(evening).isEmpty());
    REQUIRE(facade.song_repo()->get(chosen_id)->verse_order == "C1");
    check_rows(false);
}

TEST_CASE("Closing a library writes nothing to its style profile, and the next switch saves it",
          "[app][library]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    const auto stored = [&](qint64 id) {
        return facade.open_library().profile_repository()->get(id)->data;
    };
    const auto sunday = facade.profiles()->activeProfileId();
    REQUIRE(sunday >= 0);
    const auto before = stored(sunday);
    // A song with a theme of its own, which the profile does not hold yet.
    Song song;
    song.title = "Amazing Grace";
    song.lyrics = "[V1]\nline";
    song.theme_map = {{"main", {{"song", {{"theme", "t1"}}}}}};
    const auto sid = facade.song_repo()->insert(song);

    // Closed, and opened again: the song keeps its theme, the profile what it
    // held.
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    CHECK(stored(sunday) == before);
    CHECK(facade.song_repo()->get(sid)->theme_map == song.theme_map);

    // Left for another, the profile takes the song's theme, and gives it back.
    REQUIRE(facade.profiles()->createProfile(QStringLiteral("Evening")).isEmpty());
    qint64 evening = -1;
    for (const auto& row : facade.profiles()->styleProfiles()) {
        const auto m = row.toMap();
        if (m.value(QStringLiteral("name")).toString() == QLatin1String("Evening")) {
            evening = m.value(QStringLiteral("id")).toLongLong();
        }
    }
    REQUIRE(evening >= 0);
    REQUIRE(facade.profiles()->activateProfile(evening).isEmpty());
    CHECK(stored(sunday)["songs"][std::to_string(sid)]["main"]["song"]["theme"] == "t1");
    CHECK(facade.song_repo()->get(sid)->theme_map != song.theme_map);
    REQUIRE(facade.profiles()->activateProfile(sunday).isEmpty());
    CHECK(facade.song_repo()->get(sid)->theme_map == song.theme_map);

    // Switched to while in use, it keeps what was set since.
    facade.song_repo()->set_theme_maps({{sid, nlohmann::json::object()}});
    REQUIRE(facade.open_library().profile_service()->activate(sunday));
    CHECK(facade.song_repo()->get(sid)->theme_map == nlohmann::json::object());
}

TEST_CASE("A library this computer only views opens read-only, and nothing is put right in it",
          "[app][library]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());

    // The default library, over a connection of its own, holding what opening
    // it would put right: an output with no id and no themes, and no profile.
    const auto file = facade.open_library().registry()->find("default")->database_file();
    const auto count = [&](const char* sql) {
        auto db = seventhslide::db::Database::open_file(file);
        return db.query_int(sql, -1);
    };
    {
        auto db = seventhslide::db::Database::open_file(file);
        seventhslide::db::ConfigRepository config(db);
        auto outputs = config.load_outputs();
        REQUIRE(outputs.size() == 1);
        outputs.front().id.clear();
        outputs.front().song_themes.clear();
        config.save_outputs(outputs);
        db.exec("DELETE FROM style_profiles");
        db.exec("DELETE FROM sync_outbox");
    }

    facade.set_read_only_check([](const std::string& id) { return id == "default"; });
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    CHECK(facade.ready());
    CHECK(facade.readOnly());
    CHECK(facade.open_library().last_error().isEmpty());
    // Put right for the window, and not written.
    REQUIRE(facade.library_show().session().outputs().size() == 1);
    CHECK_FALSE(facade.library_show().session().outputs().front().id.empty());
    CHECK_FALSE(facade.library_show().session().outputs().front().song_themes.empty());
    CHECK(count("SELECT COUNT(*) FROM sync_outbox") == 0);
    CHECK(count("SELECT COUNT(*) FROM style_profiles") == 0);
    {
        auto db = seventhslide::db::Database::open_file(file);
        const auto stored = seventhslide::db::ConfigRepository(db).load_outputs();
        REQUIRE(stored.size() == 1);
        CHECK(stored.front().id.empty());
        CHECK(stored.front().song_themes.empty());
    }

    // Closing it writes nothing either, and the next library takes writes.
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    CHECK_FALSE(facade.readOnly());
    CHECK(facade.open_library().last_error().isEmpty());
    CHECK(count("SELECT COUNT(*) FROM sync_outbox") == 0);
}

namespace {

/// A facade with two libraries, Kids open, and the default library as an
/// older build left it: an output with the id of the one before it, one with
/// none, and no profile. Only the default library is one this computer views.
struct ViewedLibrary {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir tmp;
    SessionFacade facade;
    std::filesystem::path file;

    ViewedLibrary()
    {
        REQUIRE(facade.init_libraries(tmp.path));
        REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
        file = facade.open_library().registry()->find("default")->database_file();
        auto db = seventhslide::db::Database::open_file(file);
        seventhslide::db::ConfigRepository config(db);
        auto outputs = config.load_outputs();
        REQUIRE(outputs.size() == 1);
        outputs.push_back(outputs.front());
        outputs.back().name = "Stage";
        outputs.push_back(outputs.front());
        outputs.back().name = "Lobby";
        outputs.back().id.clear();
        config.save_outputs(outputs);
        db.exec("DELETE FROM style_profiles");
        db.exec("DELETE FROM sync_outbox");
        facade.set_read_only_check([](const std::string& id) { return id == "default"; });
    }

    [[nodiscard]] std::vector<std::string> ids() const
    {
        std::vector<std::string> out;
        for (const auto& oc : facade.library_show().session().outputs()) {
            out.push_back(oc.id);
        }
        return out;
    }
    [[nodiscard]] std::vector<seventhslide::model::OutputConfig> stored() const
    {
        auto db = seventhslide::db::Database::open_file(file);
        return seventhslide::db::ConfigRepository(db).load_outputs();
    }
    [[nodiscard]] int count(const char* sql) const
    {
        auto db = seventhslide::db::Database::open_file(file);
        return db.query_int(sql, -1);
    }
};

}  // namespace

TEST_CASE("A viewed library's outputs keep the ids they are given from one open to the next",
          "[app][library]")
{
    ViewedLibrary lib;
    REQUIRE(lib.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(lib.facade.readOnly());
    const auto ids = lib.ids();
    REQUIRE(ids.size() == 3);
    CHECK(std::set<std::string>(ids.begin(), ids.end()).size() == 3);
    CHECK(lib.stored().back().id.empty());

    // Read again after a sync, and opened again.
    seventhslide::sync::Changed outputs;
    outputs.add_all("outputs");
    lib.facade.reload_after_sync(outputs);
    CHECK(lib.ids() == ids);
    REQUIRE(lib.facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    REQUIRE(lib.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    CHECK(lib.ids() == ids);
    CHECK(lib.stored().back().id.empty());
    CHECK(lib.facade.open_library().last_error().isEmpty());
}

TEST_CASE("A viewed library made writable while open takes what opening it put right",
          "[app][library]")
{
    ViewedLibrary lib;
    REQUIRE(lib.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(lib.facade.readOnly());
    const auto ids = lib.ids();
    REQUIRE(lib.count("SELECT COUNT(*) FROM style_profiles") == 0);

    // This computer is made an editor.
    lib.facade.set_read_only(false);
    CHECK_FALSE(lib.facade.readOnly());
    CHECK(lib.facade.open_library().last_error().isEmpty());
    const auto stored = lib.stored();
    REQUIRE(stored.size() == 3);
    for (std::size_t i = 0; i < stored.size(); ++i) {
        CHECK(stored[i].id == ids[i]);
        CHECK_FALSE(stored[i].song_themes.empty());
    }
    CHECK(lib.count("SELECT COUNT(*) FROM style_profiles") == 1);
    CHECK(lib.facade.profiles()->activeProfileId() >= 0);
    CHECK(lib.ids() == ids);
}

TEST_CASE("Whether a library opens read-only is asked of the library opening", "[app][library]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    std::vector<std::string> asked;
    facade.set_read_only_check([&](const std::string& id) {
        asked.push_back(id);
        return id == "kids";
    });

    // Opened while another is the active one.
    auto& switcher = static_cast<seventhslide::app::ILibrarySwitcher&>(facade);
    switcher.close_library();
    REQUIRE(facade.open_library().registry()->active_id() == "default");
    REQUIRE(switcher.open_library(*facade.open_library().registry()->find("kids")));
    CHECK(asked == std::vector<std::string>{"kids"});
    CHECK(facade.readOnly());
}

TEST_CASE("A read-only library closing is not ready before it is not read-only", "[app][library]")
{
    ViewedLibrary lib;
    REQUIRE(lib.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(lib.facade.readOnly());
    std::vector<std::pair<bool, bool>> seen;  // readOnly, ready
    QObject::connect(&lib.facade, &SessionFacade::readOnlyChanged, [&] {
        seen.emplace_back(lib.facade.readOnly(), lib.facade.ready());
    });
    static_cast<seventhslide::app::ILibrarySwitcher&>(lib.facade).close_library();
    REQUIRE(seen.size() == 1);
    CHECK_FALSE(seen.front().first);
    CHECK_FALSE(seen.front().second);
}

TEST_CASE("A library opened while another is active keeps its own outputs' settings here",
          "[app][library]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());

    auto& switcher = static_cast<seventhslide::app::ILibrarySwitcher&>(facade);
    switcher.close_library();
    REQUIRE(facade.open_library().registry()->active_id() == "default");
    REQUIRE(switcher.open_library(*facade.open_library().registry()->find("kids")));
    REQUIRE(facade.library_setup().store_key() == "kids");

    // What this computer keeps for it is kept under it, not the active one.
    const auto main = facade.library_show().stacks()->stacks().front().toMap().value(QStringLiteral("id")).toString();
    REQUIRE(facade.library_show().stacks()->setStackPreview(main, true).isEmpty());
    const auto* console = facade.open_library().console_store();
    CHECK(console->preview_stacks("kids").contains(main.toStdString()));
    CHECK_FALSE(console->preview_stacks("default").contains(main.toStdString()));

    const auto side = facade.library_show().outputSettings()->createOutput(QStringLiteral("Side"));
    REQUIRE_FALSE(side.contains(QStringLiteral("error")));
    REQUIRE(facade.library_show().outputSettings()->setOutputOn(QStringLiteral("Side"), false).isEmpty());
    const auto* side_output =
        seventhslide::model::find_output_by_name(facade.library_show().session().outputs(), "Side");
    REQUIRE(side_output != nullptr);
    const auto* destinations = facade.open_library().destination_store();
    CHECK(destinations->outputs_off("kids").contains(side_output->id));
    CHECK_FALSE(destinations->outputs_off("default").contains(side_output->id));

    REQUIRE(facade.library_show().mixer()->setGainDb(QStringLiteral("stack"), main, -12.0).isEmpty());
    CHECK(QTest::qWaitFor(
        [&] {
            const auto mix = seventhslide::library::AudioMixStore(tmp.path).load("kids");
            return mix && mix->stack(main.toStdString()).gain_db == -12.0;
        },
        3000));
}

TEST_CASE("Profile commands refuse bad input and announce what changed", "[app][library]")
{
    seventhslide::test::ensure_qt_application();

    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto* profiles = facade.profiles();
    QSignalSpy changed(profiles, &seventhslide::app::ProfileController::profilesChanged);
    QSignalSpy switched(profiles, &seventhslide::app::ProfileController::profileSwitched);

    const auto rows = [profiles]() {
        QMap<QString, QVariantMap> out;
        for (const auto& row : profiles->styleProfiles()) {
            const auto m = row.toMap();
            out.insert(m.value(QStringLiteral("name")).toString(), m);
        }
        return out;
    };
    const auto id_of = [&rows](const QString& name) {
        return rows().value(name).value(QStringLiteral("id"), -1).toLongLong();
    };

    const auto first = profiles->activeProfileId();
    REQUIRE(first >= 0);
    const auto first_name = rows().firstKey();
    REQUIRE(rows().value(first_name).value(QStringLiteral("active")).toBool());

    SECTION("activate")
    {
        CHECK(profiles->activateProfile(-1) == refusal::profile_gone());
        CHECK(profiles->activateProfile(first + 1000) == refusal::profile_gone());
        CHECK(profiles->activateProfile(first).isEmpty());
        CHECK(switched.count() == 0);
    }

    SECTION("create, rename and duplicate")
    {
        CHECK(profiles->createProfile(QStringLiteral("  ")) == refusal::name_required());
        REQUIRE(profiles->createProfile(QStringLiteral(" Evening ")).isEmpty());
        const auto evening = id_of(QStringLiteral("Evening"));
        REQUIRE(evening >= 0);
        CHECK_FALSE(rows().value(QStringLiteral("Evening")).value(QStringLiteral("active")).toBool());

        changed.clear();
        CHECK(profiles->renameProfile(evening, QStringLiteral(" ")) == refusal::name_required());
        CHECK(profiles->renameProfile(-1, QStringLiteral("Night")) == refusal::profile_gone());
        CHECK(profiles->renameProfile(evening + 1000, QStringLiteral("Night")) == refusal::profile_gone());
        CHECK(changed.count() == 0);
        REQUIRE(profiles->renameProfile(evening, QStringLiteral(" Night ")).isEmpty());
        CHECK(changed.count() == 1);
        CHECK(id_of(QStringLiteral("Night")) == evening);

        changed.clear();
        CHECK(profiles->duplicateProfile(-1, QString()) == refusal::profile_gone());
        CHECK(profiles->duplicateProfile(evening + 1000, QString()) == refusal::profile_gone());
        CHECK(changed.count() == 0);
        // A blank name copies the source's.
        REQUIRE(profiles->duplicateProfile(evening, QStringLiteral("  ")).isEmpty());
        CHECK(id_of(QStringLiteral("Night copy")) >= 0);
        REQUIRE(profiles->duplicateProfile(evening, QStringLiteral("Late")).isEmpty());
        CHECK(id_of(QStringLiteral("Late")) >= 0);
        CHECK(changed.count() == 2);
        CHECK(switched.count() == 0);
    }

    SECTION("delete")
    {
        CHECK(profiles->deleteProfile(first) == QStringLiteral("The last profile cannot be deleted."));
        CHECK(profiles->deleteProfile(-1) == refusal::profile_gone());
        REQUIRE(profiles->createProfile(QStringLiteral("Evening")).isEmpty());
        REQUIRE(profiles->createProfile(QStringLiteral("Late")).isEmpty());

        // Not the active one: the list changes, live assignments do not.
        changed.clear();
        REQUIRE(profiles->deleteProfile(id_of(QStringLiteral("Late"))).isEmpty());
        CHECK(changed.count() == 1);
        CHECK(switched.count() == 0);
        CHECK(profiles->activeProfileId() == first);

        // The active one: a survivor is activated, so that is a switch (the
        // facade re-reads the list from there).
        REQUIRE(profiles->deleteProfile(first).isEmpty());
        CHECK(switched.count() == 1);
        const auto survivor = id_of(QStringLiteral("Evening"));
        CHECK(profiles->activeProfileId() == survivor);
        CHECK(rows().value(QStringLiteral("Evening")).value(QStringLiteral("active")).toBool());
    }
}

TEST_CASE("A library that will not open rolls back to the previous one", "[app][library]")
{
    seventhslide::test::ensure_qt_application();

    namespace fs = std::filesystem;
    const seventhslide::test::TempDir tmp;
    const fs::path& data_dir = tmp.path;
    // The test takes the permissions off a library folder; they come back
    // before ``tmp`` goes, or it could not be removed.
    struct RestorePermissions {
        fs::path dir;
        ~RestorePermissions()
        {
            std::error_code ec;
            fs::permissions(dir / "libraries" / "broken",
                            fs::perms::owner_all,
                            fs::perm_options::add,
                            ec);
        }
    } restore{data_dir};

    SessionFacade facade;
    REQUIRE(facade.init_libraries(data_dir));

    Song keeper;
    keeper.title = "Still Here";
    keeper.lyrics = "[V1]\nline";
    (void)facade.song_repo()->insert(keeper);
    facade.library()->refresh_songs();

    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Broken")).isEmpty());
    // A directory where the database file cannot be created.
    const auto broken_root = data_dir / "libraries" / "broken";
    std::error_code ec;
    fs::permissions(broken_root, fs::perms::owner_read | fs::perms::owner_exec,
                    fs::perm_options::replace, ec);
    if (ec || fs::status(broken_root).permissions() != (fs::perms::owner_read | fs::perms::owner_exec)) {
        SKIP("cannot make a read-only directory here (running as root?)");
    }

    REQUIRE_FALSE(facade.libraries()->switchLibrary(QStringLiteral("broken")).isEmpty());
    // Still usable, still on the library that worked.
    REQUIRE(facade.libraries()->activeLibraryId() == QStringLiteral("default"));
    REQUIRE(facade.ready());
    REQUIRE(facade.library()->songs()->rowCount() == 1);

    // And the registry on disk agrees, so the next launch is fine too.
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(data_dir));
    REQUIRE(restarted.libraries()->activeLibraryId() == QStringLiteral("default"));
}

TEST_CASE("SessionFacade reports a database failure instead of throwing", "[app]")
{
    seventhslide::test::ensure_qt_application();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = std::filesystem::path(dir.filePath(QStringLiteral("broken.db")).toStdString());

    SessionFacade facade;
    REQUIRE(facade.open_database(path));
    const auto service_id = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service_id >= 0);

    // Break the schema behind the facade's back, as a failing disk or a
    // foreign tool would, so every service query now errors.
    {
        auto breaker = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                 QStringLiteral("facade-breaker"));
        breaker.setDatabaseName(QString::fromStdString(path.string()));
        REQUIRE(breaker.open());
        QSqlQuery drop(breaker);
        REQUIRE(drop.exec(QStringLiteral("DROP TABLE service_items")));
        REQUIRE(drop.exec(QStringLiteral("DROP TABLE services")));
        breaker.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("facade-breaker"));

    REQUIRE(facade.library()->createService(QStringLiteral("Evening")) == -1);
    REQUIRE_FALSE(facade.library_show().rundown()->openService(service_id));
    REQUIRE_FALSE(facade.library()->updateService(service_id, {{QStringLiteral("name"), QStringLiteral("Renamed")}}).isEmpty());
}

TEST_CASE("A library that fails to open leaves nothing of itself attached", "[app][library]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto path = dir.path / "library.db";
    {
        SessionFacade maker;
        REQUIRE(maker.open_database(path));
    }
    const auto unattached = [](SessionFacade& facade) {
        CHECK_FALSE(facade.ready());
        CHECK_FALSE(facade.databaseError().isEmpty());
        CHECK_FALSE(facade.open_library().is_open());
        CHECK_FALSE(facade.library()->attached());
        CHECK_FALSE(facade.media()->attached());
        CHECK_FALSE(facade.freeformLibrary()->attached());
        CHECK(facade.media_root().empty());
    };

    SECTION("refused by the schema check")
    {
        {
            auto foreign = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                     QStringLiteral("facade-foreign"));
            foreign.setDatabaseName(QString::fromStdString((dir.path / "foreign.db").string()));
            REQUIRE(foreign.open());
            QSqlQuery create(foreign);
            REQUIRE(create.exec(QStringLiteral("CREATE TABLE notes(text TEXT)")));
            foreign.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("facade-foreign"));
        SessionFacade facade;
        REQUIRE_FALSE(facade.open_database(dir.path / "foreign.db"));
        unattached(facade);
    }

    SECTION("failing after the schema check")
    {
        // The schema's version is right but a table is gone, so reading the
        // outputs, after the repositories are attached, fails.
        {
            auto breaker = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                     QStringLiteral("facade-outputs"));
            breaker.setDatabaseName(QString::fromStdString(path.string()));
            REQUIRE(breaker.open());
            QSqlQuery drop(breaker);
            REQUIRE(drop.exec(QStringLiteral("DROP TABLE outputs")));
            breaker.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("facade-outputs"));
        SessionFacade facade;
        REQUIRE_FALSE(facade.open_database(path));
        unattached(facade);
    }

    SECTION("failing after the lists are filled")
    {
        // The songs are listed before the Bibles are read, and that fails.
        {
            SessionFacade maker;
            REQUIRE(maker.open_database(path));
            REQUIRE(maker.library()->createSong(QStringLiteral("Amazing Grace"),
                                                QStringLiteral("[V1]\nline"), QStringLiteral("v1"))
                        .contains(QStringLiteral("songId")));
            REQUIRE(maker.library()->createService(QStringLiteral("Easter")) > 0);
        }
        {
            auto breaker = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                     QStringLiteral("facade-bibles"));
            breaker.setDatabaseName(QString::fromStdString(path.string()));
            REQUIRE(breaker.open());
            QSqlQuery drop(breaker);
            REQUIRE(drop.exec(QStringLiteral("DROP TABLE verses")));
            REQUIRE(drop.exec(QStringLiteral("DROP TABLE bibles")));
            breaker.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("facade-bibles"));
        SessionFacade facade;
        REQUIRE_FALSE(facade.open_database(path));
        unattached(facade);
        // Nothing of it is still listed.
        CHECK(facade.library()->songs()->rowCount() == 0);
        CHECK(facade.library()->services()->rowCount() == 0);
    }
}

TEST_CASE("A failure with no return value reaches the operator", "[app][errors]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    std::vector<QString> errors;
    QObject::connect(&facade, &SessionFacade::errorOccurred,
                     [&errors](const QString& message) { errors.push_back(message); });

    // Break the library underneath the entry points.
    facade.open_library().database()->exec("DROP TABLE image_folder_items");
    facade.open_library().database()->exec("DROP TABLE image_folders");
    facade.open_library().database()->exec("DROP TABLE service_items");
    facade.open_library().database()->exec("DROP TABLE songs");

    SECTION("a controller's entry point")
    {
        REQUIRE_FALSE(facade.library_show().live()->playImageFolder(1, 0));
        REQUIRE(errors.size() == 1);
        // In words for the operator: SQLite's own ("no such table:
        // image_folders") stay in the log.
        CHECK(errors.front() == QStringLiteral("The library could not do that."));
        for (const auto* word : {"image_folders", "table", "SQL", "Unable to"}) {
            CHECK_FALSE(errors.front().contains(QLatin1String(word), Qt::CaseInsensitive));
        }
    }
    SECTION("a dialog's entry point")
    {
        // One that hands its error back for the dialog to show.
        facade.open_library().database()->exec("DROP TABLE services");
        const auto error = facade.library()->updateService(1, {{QStringLiteral("name"), QStringLiteral("Renamed")}});
        CHECK(error == QStringLiteral("The library could not do that."));
        CHECK(errors.empty());
    }
    SECTION("the facade's own entry point")
    {
        REQUIRE_FALSE(facade.library_show().live()->playSong(1));
        REQUIRE(errors.size() == 1);
        REQUIRE_FALSE(errors.front().isEmpty());
    }
    // Each of these answers what a view shows ("nothing uses it", no fades
    // of its own, books to choose from): without errorOccurred the view would
    // say something untrue.
    SECTION("what uses a font")
    {
        // The songs are among what is read.
        CHECK(facade.fonts()->uses(QStringLiteral("Inter")).isEmpty());
        REQUIRE(errors.size() == 1);
        CHECK(errors.front() == QStringLiteral("The library could not do that."));
    }
    SECTION("an audio file's own fades")
    {
        facade.open_library().database()->exec("DROP TABLE audio_files");
        CHECK(facade.media()->audioFileFades(QStringLiteral("hymn.mp3")).isEmpty());
        REQUIRE(errors.size() == 1);
        CHECK(errors.front() == QStringLiteral("The library could not do that."));
    }
    SECTION("a Bible reference")
    {
        const auto bible_id = facade.bible_repo()->import_bible(
            "KJV", "", {{.book = "John", .chapter = 3, .verse_num = 16, .text = "For God so loved"}});
        REQUIRE(facade.bibles()->selectBible(static_cast<qint64>(bible_id)));
        facade.open_library().database()->exec("DROP TABLE verses");
        const auto found = facade.bibles()->resolveBibleRef(QStringLiteral("John 3:16"));
        // Said once, by the shell, and not again in place.
        CHECK(found == QVariantMap{{QStringLiteral("success"), false}});
        REQUIRE(errors.size() == 1);
        CHECK(errors.front() == QStringLiteral("The library could not do that."));
    }
}

// The controllers only announce what changed; SessionFacade::wire_controllers
// decides what follows. A connection that went missing would fail silently,
// so each one is fired here and its effect checked.
TEST_CASE("The facade follows what every controller announces", "[app][wiring]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    QSignalSpy session_changed(&facade.library_show(), &ShowConsole::sessionChanged);
    QSignalSpy frames(&facade.library_show(), &ShowConsole::framesChanged);

    SECTION("live content changed: the models follow")
    {
        emit facade.library_show().rundown()->liveChanged(true);
        emit facade.library_show().live()->liveChanged(true);
        emit facade.library_show().stacks()->liveChanged(true);
        emit facade.library_show().program()->liveChanged(false);
        CHECK(session_changed.count() == 4);
    }
    SECTION("a service made, changed or deleted in the library: the rundown follows")
    {
        const auto svc = facade.library()->createService(QStringLiteral("Easter"));
        REQUIRE(svc > 0);
        CHECK(facade.library_show().rundown()->serviceId() == svc);
        facade.service_repo()->rename_service(svc, "Easter Day");
        emit facade.library()->serviceChanged(svc);
        CHECK(facade.library_show().rundown()->name() == QStringLiteral("Easter Day"));
        emit facade.library()->serviceDeleted(svc);
        CHECK(facade.library_show().rundown()->serviceId() == -1);
        CHECK(facade.library_show().rundown()->name().isEmpty());
    }
    SECTION("the title is read from what is live, with no signal to follow")
    {
        const auto output = facade.library_show().session().outputs().front().id;
        facade.library_show().session().play_freeform(seventhslide::app::FreeformLibraryController::live_content(
            -1, seventhslide::freeform::make_document("Promo", {output})));
        CHECK(facade.library_show().live()->current_title() == QStringLiteral("Promo"));
    }
    SECTION("outputs edited in place are saved")
    {
        auto* config = facade.open_library().config();
        const auto name = QString::fromStdString(facade.library_show().session().outputs().front().name);
        const auto renamed = facade.library_show().outputSettings()->updateOutputSettings(
            name, {{QStringLiteral("name"), QStringLiteral("Renamed")}});
        REQUIRE_FALSE(renamed.contains(QStringLiteral("error")));
        CHECK(config->load_outputs().front().name == "Renamed");
        const auto theme = facade.library_show().themes()->create(QStringLiteral("Renamed"), QStringLiteral("song"),
                                                   QStringLiteral("Kept"));
        REQUIRE_FALSE(theme.contains(QStringLiteral("error")));
        const auto stored = config->load_outputs().front().song_themes;
        CHECK(std::ranges::any_of(stored, [&](const auto& t) {
            return t.id == theme.value(QStringLiteral("id")).toString().toStdString();
        }));
    }
    SECTION("repaints and previews")
    {
        emit facade.library_show().playback()->repaintRequested();
        emit facade.library_show().destinations()->repaintRequested();
        CHECK(frames.count() == 2);
        QSignalSpy preview(&facade.library_show(), &ShowConsole::previewRevisionChanged);
        emit facade.library_show().playback()->previewChanged();
        CHECK(preview.count() == 1);
        emit facade.library_show().destinations()->liveStateChanged();
        CHECK(session_changed.count() == 1);
    }
    SECTION("a profile switch re-reads the profiles")
    {
        QSignalSpy profiles(facade.profiles(), &seventhslide::app::ProfileController::profilesChanged);
        emit facade.profiles()->profileSwitched();
        CHECK(profiles.count() >= 1);
        CHECK(session_changed.count() >= 1);
    }
    SECTION("a library switch drops the media caches")
    {
        const auto images = facade.media_root() / "images";
        std::filesystem::create_directories(images);
        QImage pixel(1, 1, QImage::Format_RGB32);
        pixel.fill(Qt::red);
        REQUIRE(pixel.save(QString::fromStdString((images / "a.png").string())));
        const auto before = facade.media()->mediaThumbUrl(MediaKindQml::Image,
                                                          QStringLiteral("a.png"));
        REQUIRE_FALSE(before.isEmpty());
        emit facade.libraries()->librarySwitching();
        CHECK(facade.media()->mediaThumbUrl(MediaKindQml::Image, QStringLiteral("a.png"))
              != before);
    }
}

TEST_CASE("Stack commands pass the model's refusal through and save only what it accepts",
          "[app][stacks]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    auto* stacks = facade.library_show().stacks();
    const auto names = [stacks]() {
        QStringList out;
        for (const auto& row : stacks->stacks()) {
            out << row.toMap().value(QStringLiteral("name")).toString();
        }
        return out;
    };
    const auto id_of = [stacks](const QString& name) {
        for (const auto& row : stacks->stacks()) {
            const auto m = row.toMap();
            if (m.value(QStringLiteral("name")).toString() == name) {
                return m.value(QStringLiteral("id")).toString();
            }
        }
        return QString();
    };
    const QStringList start = names();
    REQUIRE(start.size() == 1);
    const QString main = id_of(start.front());

    CHECK(stacks->removeStack(main) == QStringLiteral("Cannot delete the last stack"));
    // A stack that is not there is refused in one sentence, whichever command.
    const auto nope = QStringLiteral("nope");
    CHECK(stacks->removeStack(nope) == refusal::stack_gone());
    CHECK(stacks->renameStack(nope, QStringLiteral("X")) == refusal::stack_gone());
    CHECK(stacks->setStackIcon(nope, QStringLiteral("layers")) == refusal::stack_gone());
    CHECK(stacks->reorderStacks({nope}) == refusal::stack_gone());
    CHECK(stacks->clearStack(nope) == refusal::stack_gone());
    CHECK(stacks->setStackTypeDefault(QStringLiteral("song"), nope) == refusal::stack_gone());
    CHECK(stacks->setStackPreview(nope, true) == refusal::stack_gone());
    CHECK(stacks->transition(nope) == refusal::stack_gone());
    CHECK(stacks->setAutoAdvance(nope, true, 5, false) == refusal::stack_gone());
    CHECK(stacks->reorderStacks({}) == QStringLiteral("Id list must include every stack"));
    CHECK(names() == start);

    // An empty name is the default one.
    REQUIRE(stacks->addStack(QString(), QStringLiteral("layers")).isEmpty());
    const QString added = id_of(QStringLiteral("Stack"));
    REQUIRE_FALSE(added.isEmpty());
    REQUIRE(stacks->renameStack(added, QStringLiteral("Lower Third")).isEmpty());
    REQUIRE(stacks->reorderStacks({added, main}).isEmpty());
    CHECK(names() == QStringList{QStringLiteral("Lower Third"), start.front()});

    // Saved: a second session on the same library reads the same stacks.
    SessionFacade again;
    REQUIRE(again.open_database(dir.path / "library.db"));
    QStringList reread;
    for (const auto& row : again.library_show().stacks()->stacks()) {
        reread << row.toMap().value(QStringLiteral("name")).toString();
    }
    CHECK(reread == names());
}

TEST_CASE("SRT codecs are found off the window's thread, and said when they are", "[app][srt]")
{
    // Opening a hardware encoder can take a second: the editor is answered
    // at once, empty while they are tried, and told when they are known.
    // (Known already when an earlier test in this run asked.)
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    auto* destinations = facade.library_show().destinations();
    bool ready = false;
    QObject::connect(destinations, &seventhslide::app::DestinationsController::streamCodecsReady,
                     [&] { ready = true; });
    auto rows = destinations->streamCodecs();
    if (rows.isEmpty()) {
        REQUIRE(QTest::qWaitFor([&] { return ready; }, 60000));
        rows = destinations->streamCodecs();
    }
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].toMap().value(QStringLiteral("key")) == QStringLiteral("h265"));
    CHECK(rows[1].toMap().value(QStringLiteral("key")) == QStringLiteral("h264"));
}

TEST_CASE("A trial of the SRT encoders that throws is tried again when next asked for", "[app][srt]")
{
    using seventhslide::stream::set_encoder_trial_for_tests;
    seventhslide::test::ensure_qt_application();
    struct PutBack {
        ~PutBack() { set_encoder_trial_for_tests({}); }
    } const put_back;
    std::atomic<int> trials{0};
    set_encoder_trial_for_tests([&](const std::string&) {
        if (++trials == 1) {
            throw std::runtime_error("no driver");
        }
        return true;
    });
    SessionFacade facade;
    auto* destinations = facade.library_show().destinations();
    int trials_when_ready = 0;  // trials made by the first streamCodecsReady
    QObject::connect(destinations, &seventhslide::app::DestinationsController::streamCodecsReady, [&] {
        if (trials_when_ready == 0) {
            trials_when_ready = trials;
        }
    });
    CHECK(destinations->streamCodecs().isEmpty());
    REQUIRE(seventhslide::test::wait_until(
        [&] { return !destinations->streamCodecs().isEmpty() && trials_when_ready > 0; }, 10000));
    // Not said to be ready by the trial that threw.
    CHECK(trials_when_ready > 1);
}

TEST_CASE("A stack's Preview is this computer's, kept per library and over a restart",
          "[app][stacks][preview]")
{
    using seventhslide::session::StackSide;
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto row_of = [](SessionFacade& f, const QString& id) {
        for (const auto& row : f.library_show().stacks()->stacks()) {
            if (row.toMap().value(QStringLiteral("id")).toString() == id) {
                return row.toMap();
            }
        }
        return QVariantMap{};
    };
    const auto previews = [](SessionFacade& f) { return f.library_show().session().preview_stack_ids(); };
    using Ids = std::set<std::string, std::less<>>;
    QString main;
    QString lower;
    {
        SessionFacade facade;
        REQUIRE(facade.init_libraries(tmp.path));
        auto* stacks = facade.library_show().stacks();
        main = stacks->stacks().front().toMap().value(QStringLiteral("id")).toString();
        REQUIRE(stacks->addStack(QStringLiteral("Lower thirds"), QStringLiteral("layers")).isEmpty());
        lower = stacks->stacks().back().toMap().value(QStringLiteral("id")).toString();
        REQUIRE(lower != main);
        CHECK_FALSE(row_of(facade, main).value(QStringLiteral("preview")).toBool());

        QSignalSpy live(stacks, &seventhslide::app::StackController::liveChanged);
        REQUIRE(stacks->setStackPreview(main, true).isEmpty());
        CHECK(live.count() == 1);
        CHECK(previews(facade) == Ids{main.toStdString()});
        CHECK(row_of(facade, main).value(QStringLiteral("preview")).toBool());
        CHECK_FALSE(stacks->previewCued(main));
        // Asked again, nothing moves.
        REQUIRE(stacks->setStackPreview(main, true).isEmpty());
        CHECK(live.count() == 1);
        CHECK_FALSE(stacks->setStackPreview(QStringLiteral("nope"), true).isEmpty());

        // Kept on this computer, not in the library.
        const seventhslide::library::ConsoleStore store(tmp.path);
        CHECK(store.preview_stacks("default") == Ids{main.toStdString()});
        const auto saved = facade.open_library().config()->get_setting(
            seventhslide::model::k_setting_stacks);
        REQUIRE(saved);
        CHECK(saved->dump().find("preview") == std::string::npos);

        // A stack deleted is forgotten there.
        REQUIRE(stacks->setStackPreview(lower, true).isEmpty());
        REQUIRE(stacks->removeStack(lower).isEmpty());
        CHECK(store.preview_stacks("default") == Ids{main.toStdString()});
        CHECK(previews(facade) == Ids{main.toStdString()});

        // Another library has its own: none.
        REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
        CHECK(previews(facade).empty());
        const auto kids_main =
            facade.library_show().stacks()->stacks().front().toMap().value(QStringLiteral("id")).toString();
        REQUIRE(facade.library_show().stacks()->setStackPreview(kids_main, true).isEmpty());
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
        CHECK(previews(facade) == Ids{main.toStdString()});
        // A library removed takes its own with it.
        REQUIRE(facade.libraries()->removeLibrary(QStringLiteral("kids")).isEmpty());
        CHECK(store.preview_stacks("kids").empty());
        CHECK(store.preview_stacks("default") == Ids{main.toStdString()});
    }
    SessionFacade restarted;
    REQUIRE(restarted.init_libraries(tmp.path));
    CHECK(restarted.library_show().session().preview_stack_ids() == Ids{main.toStdString()});

    // Something cued is what taking the Preview away drops; what is live
    // stays.
    auto* stack = restarted.library_show().session().find_stack(main.toStdString());
    REQUIRE(stack != nullptr);
    REQUIRE(stack->preview);
    seventhslide::model::Song song;
    song.title = "Be Thou My Vision";
    song.lyrics = "---[Verse:1]---\nBe thou my vision\n";
    song.verse_order = "v1";
    restarted.library_show().session().play_song(song, main.toStdString(), seventhslide::session::Land::Live);
    restarted.library_show().session().play_song(song, main.toStdString());
    CHECK(restarted.library_show().stacks()->previewCued(main));
    REQUIRE(restarted.library_show().stacks()->setStackPreview(main, false).isEmpty());
    CHECK(restarted.library_show().session().runtime({main.toStdString(), StackSide::Preview}) == nullptr);
    CHECK(restarted.library_show().session().find_stack(main.toStdString())->program.occupied());
    CHECK_FALSE(restarted.library_show().stacks()->previewCued(main));

    SessionFacade again;
    REQUIRE(again.init_libraries(tmp.path));
    CHECK(again.library_show().session().preview_stack_ids().empty());
}

TEST_CASE("A stack's Preview lasts the run without a console store", "[app][stacks][preview]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto* stacks = facade.library_show().stacks();
    const auto main = stacks->stacks().front().toMap().value(QStringLiteral("id")).toString();
    REQUIRE(stacks->setStackPreview(main, true).isEmpty());
    // Stack edits apply the settings again, and keep it.
    REQUIRE(stacks->addStack(QStringLiteral("Lower thirds"), QStringLiteral("layers")).isEmpty());
    CHECK(facade.library_show().session().preview_stack_ids()
          == std::set<std::string, std::less<>>{main.toStdString()});
    REQUIRE(stacks->setStackPreview(main, false).isEmpty());
    CHECK(facade.library_show().session().preview_stack_ids().empty());
}

TEST_CASE("A copy opened beside another leaves alone what may be the other's", "[app]")
{
    seventhslide::test::ensure_qt_application();
    namespace fs = std::filesystem;
    const seventhslide::test::TempDir tmp;
    const auto& data = tmp.path;
    {
        SessionFacade first;
        REQUIRE(first.init_libraries(data));
        REQUIRE(first.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    }
    const auto library = data / "libraries" / "default";
    // An import under way, a thumbnail being written, and a picture brought
    // into a Freeform item being edited, its item not saved with it yet.
    const std::vector<fs::path> others{
        library / "media" / "images" / ".import-0123abcd.part",
        library / "media" / "thumbs" / "160" / "a.jpg.1-2.tmp",
        library / "media" / "freeform_media" / std::string(32, 'a') / "Sunrise_0123abcd.png",
    };
    for (const auto& file : others) {
        fs::create_directories(file.parent_path());
        seventhslide::test::write_file_bytes(file, "x");
    }
    const auto list = seventhslide::test::file_bytes(data / "libraries.json");
    const auto machine = seventhslide::test::file_bytes(data / "machine.json");
    const auto why = seventhslide::app::opened_beside_another();
    {
        SessionFacade beside;
        beside.load_libraries(data, why);
        REQUIRE(beside.open_active_library());
        for (const auto& file : others) {
            CAPTURE(file);
            CHECK(fs::exists(file));
        }
        CHECK(beside.libraries()->createLibrary(QStringLiteral("Youth")) == why);
        CHECK(beside.libraries()->renameLibrary(QStringLiteral("kids"), QStringLiteral("Children")) == why);
        CHECK(beside.libraries()->deleteLibrary(QStringLiteral("kids"), QStringLiteral("Kids")) == why);
        CHECK(fs::is_directory(data / "libraries" / "kids"));
        // Settings last the run.
        CHECK(beside.updateAppSettings({{QStringLiteral("remotePin"), QStringLiteral("864209")}}).isEmpty());
        CHECK(beside.remotePin() == QStringLiteral("864209"));
        // Another library opens, this run.
        CHECK(beside.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
        CHECK(beside.libraries()->activeLibraryId() == QStringLiteral("kids"));
        CHECK(beside.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
        CHECK(beside.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    }
    CHECK(seventhslide::test::file_bytes(data / "libraries.json") == list);
    CHECK(seventhslide::test::file_bytes(data / "machine.json") == machine);

    SessionFacade again;
    REQUIRE(again.init_libraries(data));
    CHECK(again.libraries()->activeLibraryId() == QStringLiteral("default"));
    for (const auto& file : others) {
        CAPTURE(file);
        CHECK_FALSE(fs::exists(file));
    }
}
