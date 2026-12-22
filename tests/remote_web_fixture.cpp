// The library a web remote browser test runs the app against
// (tests/remote_web). Not a test: each browser test runs it to get a fresh
// library of its own.
//
//     SEVENTHSLIDE_REMOTE_FIXTURE_DIR=out SEVENTHSLIDE_REMOTE_FIXTURE_PORT=18731
//     ./seventhslide_tests_remote "[.remote_web]"
//
// SEVENTHSLIDE_REMOTE_FIXTURE_SONGS=N adds N songs ("Hymn 001" ...), for a
// test of a list longer than a page.
//
// out/data is a data directory for the app (SEVENTHSLIDE_DATA_DIR): its
// default library holds the sample library (sample_library.hpp) plus what
// only the remote needs, and serves the remote on the port with PIN 246810.
// The tests' observer (remote_web/harness/observer.mjs) is a program with a
// token of its own, which may do everything.
// The app opens no service when it starts, so a test opens the one it wants.
// out/fixture.json says what the library holds, for the test to read. The
// library registry names libraries by absolute path, so out/data cannot be
// copied or moved: build another.

#include "rundown_adds.hpp"
#include "slide_edit_session.hpp"
#include "freeform_library_controller.hpp"
#include "library_controller.hpp"
#include "live_library_controller.hpp"
#include "media_controller.hpp"
#include "profile_controller.hpp"
#include "sample_library.hpp"
#include "stack_controller.hpp"
#include "facade_all.hpp"
#include "test_qt_app.hpp"
#include "wav_fixture.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/library/api_token_store.hpp>
#include <seventhslide/model/content.hpp>

#include <QDateTime>
#include <QString>
#include <QVariantMap>

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

using namespace seventhslide::test::rundown_adds;

using seventhslide::app::SessionFacade;

namespace {

namespace fs = std::filesystem;

constexpr const char* k_pin = "246810";
constexpr const char* k_second_stack = "Lower thirds";
constexpr const char* k_preview_stack = "Stage";

/// Build the library in ``data_dir`` and answer what the tests need to know
/// of it.
nlohmann::json build(const fs::path& data_dir, int port, int extra_songs)
{
    SessionFacade facade;
    REQUIRE(facade.init_libraries(data_dir));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    // The app the tests run is the program, which copies its shipped Bibles
    // into a library the first time it opens one: noted as done, the library
    // keeps its one Bible, and the app is not busy writing three others while
    // the tests run.
    seventhslide::db::BibleRepository(*facade.open_library().database()).note_bundled_taken();

    for (int i = 1; i <= extra_songs; ++i) {
        seventhslide::model::Song song;
        char title[16];
        std::snprintf(title, sizeof title, "Hymn %03d", i);
        song.title = title;
        song.lyrics = "[V1]\nOne line";
        song.verse_order = "v1";
        REQUIRE(facade.song_repo()->insert(song) > 0);
    }

    // Media the app can actually play: the sample's videos and audio are
    // empty files.
    const fs::path root = facade.media_root();
    fs::copy_file(fs::path(SEVENTHSLIDE_FIXTURES_DIR) / "video" / "solid_3366cc_64x36_20s.mp4",
                  root / "videos" / "clip.mp4");
    seventhslide::test::write_tone_wav(root / "audio" / "Tone.wav", 4.0);
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Video, "clip.mp4", "clip.mp4");
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Audio, "Tone.wav", "Tone.wav");

    // A Freeform deck with more than one slide, to move through.
    const auto deck = facade.freeformLibrary()->createFreeform(QStringLiteral("Three slides"));
    auto* editor = facade.slideEdit();
    REQUIRE(editor->openFreeform(deck));
    for (const char* text : {"One", "Two", "Three"}) {
        if (std::string_view(text) != "One") {
            REQUIRE(editor->slides()->insert().isEmpty());
        }
        auto* objects = editor->objects();
        REQUIRE(objects->insert(QStringLiteral("text")).isEmpty());
        REQUIRE(objects->setText(objects->selection().value(QStringLiteral("id")).toString(),
                                 QString::fromUtf8(text), false, false, false)
                    .isEmpty());
    }
    REQUIRE(editor->save().isEmpty());
    editor->cancel();

    // A second stack, so two things can be live at once and the tabs show.
    REQUIRE(facade.library_show().stacks()->addStack(QString::fromUtf8(k_second_stack)).isEmpty());
    std::string second_stack;
    for (const auto& def : facade.open_library().settings().stacks) {
        if (def.name == k_second_stack) {
            second_stack = def.id;
        }
    }
    REQUIRE_FALSE(second_stack.empty());

    // A third with a Preview (this computer's setting): what is sent to it
    // is cued, for Transition to take. Nothing is sent to it unless a test
    // names it, or plays the one row of "Stage cues" (below).
    REQUIRE(facade.library_show().stacks()->addStack(QString::fromUtf8(k_preview_stack)).isEmpty());
    std::string preview_stack;
    for (const auto& def : facade.open_library().settings().stacks) {
        if (def.name == k_preview_stack) {
            preview_stack = def.id;
        }
    }
    REQUIRE_FALSE(preview_stack.empty());
    REQUIRE(facade.library_show().stacks()->setStackPreview(QString::fromStdString(preview_stack), true).isEmpty());

    // Scripture on the second stack, as a lower third: playing the song and
    // then the reading puts something on both.
    auto* rundown = facade.library_show().rundown();
    qint64 reading = -1;
    for (const auto& item : facade.service_repo()->list_items(lib.service)) {
        if (item.item_type == seventhslide::model::k_item_type_bible) {
            reading = *item.item_id;
        }
    }
    REQUIRE(reading > 0);
    REQUIRE(rundown->setItemsStack({reading}, QString::fromStdString(second_stack)).isEmpty());

    // Audio and video in a service of their own, so the sample's rundown stays
    // as it is.
    const auto media_service = facade.library()->createService(QStringLiteral("Media"));
    REQUIRE(media_service > 0);
    REQUIRE(add_audio(*rundown, QStringLiteral("Tone.wav")));
    REQUIRE(add_video(*rundown, QStringLiteral("clip.mp4")));

    // A service whose one row, the sample's first song, plays on the stack
    // with a Preview.
    const auto stage_service = facade.library()->createService(QStringLiteral("Stage cues"));
    REQUIRE(stage_service > 0);
    REQUIRE(add_song(*rundown, lib.first_song));
    const auto stage_rows = facade.service_repo()->list_items(stage_service);
    REQUIRE(stage_rows.size() == 1);
    REQUIRE(rundown->setItemsStack({static_cast<qint64>(*stage_rows.front().item_id)},
                                   QString::fromStdString(preview_stack))
                .isEmpty());

    // A stream on the Live tab: kept by the library, so it is listed with no
    // network to look on. (The sample library has the Browser tab's pages.)
    const QVariantMap stream = facade.liveLibrary()->saveStream(
        {}, QStringLiteral("Overflow room"), QStringLiteral("srt://127.0.0.1:9"));
    REQUIRE(stream.contains(QStringLiteral("key")));

    QVariantMap remote;
    remote.insert(QStringLiteral("remoteEnabled"), true);
    remote.insert(QStringLiteral("remotePin"), QString::fromUtf8(k_pin));
    remote.insert(QStringLiteral("remotePort"), port);
    REQUIRE(facade.updateAppSettings(remote).isEmpty());

    // The observer's token, as Settings makes one.
    seventhslide::library::ApiTokenStore tokens(data_dir);
    const auto observer = tokens.make(
        "Observer", {"control", "rundown"},
        QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
    REQUIRE(observer);

    const auto& outputs = facade.library_show().session().outputs();
    REQUIRE_FALSE(outputs.empty());
    // Records are named by uid on the wire.
    using seventhslide::test::record_uid;
    return {
        {"pin", k_pin},
        {"observerToken", observer->secret},
        {"secondStack", {{"id", second_stack}, {"name", k_second_stack}}},
        {"previewStack", {{"id", preview_stack}, {"name", k_preview_stack}}},
        {"primaryOutputId", outputs.front().id},
        {"firstSongId", record_uid(facade, "songs", lib.first_song)},
        {"serviceId", record_uid(facade, "services", lib.service)},
        {"mediaServiceId", record_uid(facade, "services", media_service)},
        {"stageServiceId", record_uid(facade, "services", stage_service)},
        {"readingItemId", record_uid(facade, "service_items", reading)},
        {"otherServiceId", record_uid(facade, "services", lib.other_service)},
        {"bibleId", record_uid(facade, "bibles", lib.bible)},
        {"freeformId", record_uid(facade, "freeform_items", lib.freeform)},
        {"threeSlidesId", record_uid(facade, "freeform_items", deck)},
        {"freeformFolderId", record_uid(facade, "freeform_folders", lib.freeform_folder)},
        {"imageFolderId", record_uid(facade, "image_folders", lib.image_folder)},
    };
}

}  // namespace

TEST_CASE("Web remote fixture library", "[.remote_web]")
{
    const char* out = std::getenv("SEVENTHSLIDE_REMOTE_FIXTURE_DIR");
    const char* port = std::getenv("SEVENTHSLIDE_REMOTE_FIXTURE_PORT");
    REQUIRE(out != nullptr);
    REQUIRE(port != nullptr);
    seventhslide::test::ensure_qt_application();

    const fs::path dir(out);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const char* songs = std::getenv("SEVENTHSLIDE_REMOTE_FIXTURE_SONGS");
    const auto about = build(dir / "data", std::stoi(port), songs ? std::stoi(songs) : 0);
    std::ofstream(dir / "fixture.json") << about.dump(2) << '\n';
}
