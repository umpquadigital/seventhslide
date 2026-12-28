// Signage programs in the operator's app: made, opened beside the library show
// and closed (SessionFacade::openProgram), and set up as a show of their own.
// The library's live content plays on throughout, and nothing of the
// library's changes.

#include "row_values.hpp"
#include "session_facade_fixture.hpp"

#include "live_library_controller.hpp"
#include "mixer_controller.hpp"
#include "other_write.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/sync/changed.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

using namespace seventhslide::test::facade;
using seventhslide::db::SignageRepository;
using seventhslide::session::Land;
using seventhslide::test::map_with;
using seventhslide::test::output_names;

namespace {

SignageRepository programs_of(SessionFacade& facade)
{
    return SignageRepository(*facade.open_library().database());
}

/// A new program named ``name``; its id.
qint64 make_program(SessionFacade& facade, const QString& name)
{
    const auto made = facade.programs()->createProgram(name);
    INFO(made.value(QStringLiteral("error")).toString().toStdString());
    REQUIRE(made.contains(QStringLiteral("id")));
    return made.value(QStringLiteral("id")).toLongLong();
}

/// How many themes ``outputs`` have.
std::size_t theme_count(const std::vector<seventhslide::model::OutputConfig>& outputs)
{
    std::size_t n = 0;
    for (const auto& oc : outputs) {
        n += oc.song_themes.size() + oc.bible_themes.size() + oc.media_themes.size()
             + oc.bg_themes.size();
    }
    return n;
}

}  // namespace

TEST_CASE("A program opens beside the library show as it plays, and closing it shows the library show",
          "[app][signage]")
{
    MemoryFacade facade;
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    auto& library = facade.library_show();
    library.live()->play_song(demo_song(), Land::Live);
    QCoreApplication::processEvents();
    const auto main_id = QString::fromStdString(library.session().outputs().front().id);
    auto* presenter = host.hold_presenter(main_id);
    REQUIRE(presenter != nullptr);
    const auto shown_before = presenter->current_frame();

    const auto id = make_program(facade, QStringLiteral("Lobby"));
    CHECK(facade.programs()->programs().size() == 1);
    QSignalSpy opened(&facade, &SessionFacade::openProgramChanged);
    REQUIRE(facade.openProgram(id).isEmpty());
    CHECK(opened.count() == 1);
    CHECK(facade.openProgramId() == id);
    CHECK(facade.openProgramName() == QStringLiteral("Lobby"));
    auto* program = facade.other_show();
    REQUIRE(program != nullptr);
    CHECK(&facade.shown_show() == program);
    // Its outputs are the program's.
    REQUIRE(program->session().outputs().size() == 1);
    CHECK(seventhslide::model::is_program_output_id(program->session().outputs().front().id));

    // The library is on air as it was.
    QCoreApplication::processEvents();
    CHECK(presenter->current_frame() == shown_before);

    // The Live tab lists what a signage machine can show.
    CHECK(facade.liveLibrary()->signage());

    // Opening it again changes nothing.
    REQUIRE(facade.openProgram(id).isEmpty());
    CHECK(opened.count() == 1);

    SECTION("closed, the library show is shown, as it plays")
    {
        const auto show_id = program->id();
        facade.closeProgram();
        CHECK(facade.openProgramId() == -1);
        CHECK(facade.openProgramName().isEmpty());
        CHECK(facade.other_show() == nullptr);
        CHECK(facade.find_show(show_id) == nullptr);
        CHECK(&facade.shown_show() == &library);
        CHECK(library.session().focused_stack().program.occupied());
        CHECK(presenter->current_frame() == shown_before);
        CHECK_FALSE(facade.liveLibrary()->signage());
    }
    SECTION("deleted while open, it closes first")
    {
        REQUIRE(facade.programs()->deleteProgram(id).isEmpty());
        CHECK(facade.other_show() == nullptr);
        CHECK(facade.openProgramId() == -1);
        CHECK(facade.programs()->programs().isEmpty());
    }
    SECTION("another opened in its place")
    {
        const auto other = make_program(facade, QStringLiteral("Foyer"));
        REQUIRE(facade.openProgram(other).isEmpty());
        CHECK(facade.openProgramName() == QStringLiteral("Foyer"));
    }
}

TEST_CASE("A program's outputs, stacks and themes are its own, and the library's stay as they were",
          "[app][signage]")
{
    MemoryFacade facade;
    const auto library_outputs = seventhslide::db::ConfigRepository(*facade.open_library().database())
                                     .load_outputs();
    const auto library_themes = theme_count(library_outputs);
    const auto library_stacks = facade.library_show().session().stack_defs();
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    REQUIRE(facade.openProgram(id).isEmpty());
    auto& program = facade.shown_show();
    REQUIRE(&program != &facade.library_show());

    // An output, a stack and a theme, made as the operator makes them.
    const auto made = program.outputSettings()->createOutput(QStringLiteral("Window"));
    INFO(made.value(QStringLiteral("error")).toString().toStdString());
    REQUIRE_FALSE(made.contains(QStringLiteral("error")));
    REQUIRE(program.stacks()->addStack(QStringLiteral("Ticker")).isEmpty());
    REQUIRE_FALSE(program.themes()
                      ->create(made.value(QStringLiteral("id")).toString(), QStringLiteral("song"),
                               QStringLiteral("Welcome"))
                      .contains(QStringLiteral("error")));

    // The program keeps them: its outputs by their ids, its new stack looping.
    auto kept = programs_of(facade).get_program(id);
    REQUIRE(kept);
    CHECK(output_names(kept->outputs) == std::vector<std::string>{"Main", "Window"});
    CHECK(std::ranges::all_of(kept->outputs, [](const auto& oc) {
        return seventhslide::model::is_program_output_id(oc.id);
    }));
    CHECK(kept->stacks.size() == 2);
    const auto ticker = kept->stacks.back().id;
    CHECK(seventhslide::model::stack_loops(*kept, ticker));
    const auto loop_row = [&](const QString& stack) {
        return map_with(program.stacks()->stacks(), "id", stack).value(QStringLiteral("loop")).toBool();
    };
    CHECK(program.stacks()->loopsKept());
    CHECK(loop_row(QString::fromStdString(ticker)));
    REQUIRE(program.stacks()->setStackLoop(QString::fromStdString(ticker), false).isEmpty());
    CHECK_FALSE(seventhslide::model::stack_loops(*programs_of(facade).get_program(id), ticker));
    CHECK_FALSE(loop_row(QString::fromStdString(ticker)));

    // The library's are as they were, and its stacks have no Loop.
    const auto library_now = seventhslide::db::ConfigRepository(*facade.open_library().database())
                                 .load_outputs();
    CHECK(output_names(library_now) == output_names(library_outputs));
    CHECK(theme_count(library_now) == library_themes);
    CHECK(output_names(facade.library_show().session().outputs()) == output_names(library_outputs));
    CHECK(theme_count(facade.library_show().session().outputs()) == library_themes);
    CHECK(facade.library_show().session().stack_defs() == library_stacks);
    CHECK_FALSE(facade.library_show().stacks()->loopsKept());
    CHECK_FALSE(facade.library_show()
                    .stacks()
                    ->setStackLoop(QString::fromStdString(library_stacks.front().id), true)
                    .isEmpty());

    // Closed and opened again, the program is as it was left.
    const auto themes = theme_count(kept->outputs);
    facade.closeProgram();
    REQUIRE(facade.openProgram(id).isEmpty());
    CHECK(output_names(facade.shown_show().session().outputs())
          == std::vector<std::string>{"Main", "Window"});
    CHECK(theme_count(facade.shown_show().session().outputs()) == themes);
    CHECK(facade.shown_show().session().stack_defs().size() == 2);
}

TEST_CASE("A program's levels changed while a sync holds the library are kept after it, and at a close in any case",
          "[app][signage]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path);
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    REQUIRE(facade.openProgram(id).isEmpty());
    auto& mixer = *facade.shown_show().mixer();
    const auto output = QString::fromStdString(facade.shown_show().session().outputs().front().id);
    const auto kept = [&] { return programs_of(facade).get_program(id)->mix.output(output.toStdString()).gain_db; };
    const QSignalSpy errors(&mixer, &seventhslide::app::MixerController::errorOccurred);
    seventhslide::test::OtherWrite sync(
        seventhslide::library::database_file(facade.libraries()->active_library_path().toStdString()));
    facade.set_library_held(true);
    REQUIRE(facade.libraryHeld());
    REQUIRE(mixer.setGainDb(QStringLiteral("output"), output, -6.0).isEmpty());

    SECTION("tried until the sync is done, and nothing said meanwhile")
    {
        QTest::qWait(1500);
        CHECK(kept() == 0.0);
        CHECK(errors.isEmpty());
        sync.end();
        facade.set_library_held(false);
        REQUIRE(QTest::qWaitFor([&] { return kept() == -6.0; }, 5000));
        CHECK(errors.isEmpty());
    }
    SECTION("the program closed, it waits for the sync as long as ever")
    {
        sync.end_after(std::chrono::seconds(1));
        facade.closeProgram();
        CHECK(kept() == -6.0);
        CHECK(errors.isEmpty());
        // What is written after it waits a moment only, as before.
        CHECK(facade.libraryHeld());
    }
}

TEST_CASE("While a sync holds the library a write is refused at once, and otherwise waits for one that ends in time",
          "[app][library]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path);
    const auto file = seventhslide::library::database_file(facade.libraries()->active_library_path().toStdString());
    {
        // An ordinary sync: one of its batches takes a second.
        seventhslide::test::OtherWrite sync(file);
        sync.end_after(std::chrono::seconds(1));
        CHECK_NOTHROW(insert_song(facade, "Doxology", "[V1]\nline"));
    }
    seventhslide::test::OtherWrite sync(file);
    facade.set_library_held(true);
    QElapsedTimer waited;
    waited.start();
    CHECK_THROWS_AS(insert_song(facade, "Be Thou My Vision", "[V1]\nline"), seventhslide::db::DatabaseError);
    CHECK(waited.elapsed() < seventhslide::db::k_busy_timeout_ms / 2);

    // Work already done is not lost: its rows are written once it is over.
    int done = 0;
    facade.open_library().once_free(&facade, [&] { ++done; });
    {
        QObject gone;
        facade.open_library().once_free(&gone, [&] { done += 100; });
    }
    CHECK(done == 0);
    facade.set_library_held(false);
    CHECK(done == 1);
    // And a write waits again.
    sync.end_after(std::chrono::seconds(1));
    CHECK_NOTHROW(insert_song(facade, "Be Thou My Vision", "[V1]\nline"));
}

TEST_CASE("A program opened has its theme galleries' thumbs made ahead, as the library has",
          "[app][programs][previews]")
{
    MediaFacade facade;
    facade.warm_galleries();
    REQUIRE(facade.openProgram(make_program(facade, QStringLiteral("Lobby"))).isEmpty());
    auto& themes = *facade.shown_show().themes();
    REQUIRE(&themes != facade.library_show().themes());
    const auto output = first_output_id(facade.shown_show());
    const auto song = QStringLiteral("song");
    const auto id = themes.list(output, song).front().toMap().value(QStringLiteral("id")).toString();
    CHECK(QTest::qWaitFor(
        [&] {
            return themes.galleryThumbUrl(output, song, id)
                .startsWith(QStringLiteral("image://themeready/"));
        },
        30000));
}

TEST_CASE("A program's levels and mutes are kept in it, and Listen on this computer",
          "[app][signage][audio]")
{
    MemoryFacade facade;
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    REQUIRE(facade.openProgram(id).isEmpty());
    auto* mixer = facade.shown_show().mixer();
    const auto output = QString::fromStdString(facade.shown_show().session().outputs().front().id);
    REQUIRE(mixer->setGainDb(QStringLiteral("output"), output, -6.0).isEmpty());
    REQUIRE(mixer->setListen(QStringLiteral("output"), output, true).isEmpty());
    mixer->flush();

    const auto kept = programs_of(facade).program_settings(id);
    REQUIRE(kept);
    const auto strip = kept->mix.output(output.toStdString());
    CHECK(strip.gain_db == -6.0);
    CHECK_FALSE(strip.listen);

    // Opened again, as it was left.
    facade.closeProgram();
    REQUIRE(facade.openProgram(id).isEmpty());
    const auto again = facade.shown_show().mixer()->library_mix().output(output.toStdString());
    CHECK(again.gain_db == -6.0);
}

TEST_CASE("A program's levels changed on another computer reach it, and a change here keeps "
          "them",
          "[app][signage][audio]")
{
    MemoryFacade facade;
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    REQUIRE(facade.openProgram(id).isEmpty());
    auto* mixer = facade.shown_show().mixer();
    const auto output = facade.shown_show().session().outputs().front().id;
    const auto stack = facade.shown_show().session().stack_defs().front().id;
    auto repo = programs_of(facade);
    const auto mix_there = [&](double output_db, double stack_db) {
        auto mix = repo.program_settings(id)->mix;
        mix.outputs[output].gain_db = output_db;
        mix.stacks[stack].gain_db = stack_db;
        repo.set_mix(id, mix);
    };

    // Set there, and synced: here they are.
    mix_there(-12.0, -3.0);
    after_sync(facade, {"signage_programs"});
    CHECK(mixer->library_mix().output(output).gain_db == -12.0);
    CHECK(mixer->library_mix().stack(stack).gain_db == -3.0);
    CHECK(mixer->mixer().strip(seventhslide::audio::StripKind::Output, output).gain_db == -12.0);
    // The first output is still listened to here.
    CHECK(mixer->library_mix().output(output).listen);

    // The stack set there again, not yet synced, and the output here: each
    // keeps its own change.
    mix_there(-12.0, -20.0);
    REQUIRE(mixer->setGainDb(QStringLiteral("output"), QString::fromStdString(output), -6.0).isEmpty());
    mixer->flush();
    const auto kept = repo.program_settings(id)->mix;
    CHECK(kept.output(output).gain_db == -6.0);
    CHECK(kept.stack(stack).gain_db == -20.0);

    // And the output once more, the stack still not synced.
    REQUIRE(mixer->setGainDb(QStringLiteral("output"), QString::fromStdString(output), -9.0).isEmpty());
    mixer->flush();
    CHECK(repo.program_settings(id)->mix.stack(stack).gain_db == -20.0);

    // Synced, and back at 0 dB here: it is kept so, and the stack as it was
    // set there.
    after_sync(facade, {"signage_programs"});
    REQUIRE(mixer->setGainDb(QStringLiteral("output"), QString::fromStdString(output), 0.0).isEmpty());
    mixer->flush();
    const auto after = repo.program_settings(id)->mix;
    CHECK(after.output(output).gain_db == 0.0);
    CHECK(after.stack(stack).gain_db == -20.0);
}

TEST_CASE("A program with levels opened on a computer that has never opened it listens as new",
          "[app][signage][audio]")
{
    MemoryFacade facade;
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    auto repo = programs_of(facade);
    auto outputs = repo.load_outputs(id);
    outputs.push_back(seventhslide::theme::new_output("Stage", outputs,
                                                      seventhslide::model::new_program_output_id()));
    repo.save_outputs(id, outputs);
    const auto& output = outputs.front().id;
    // Its levels as another computer set them, synced here.
    auto mix = repo.program_settings(id)->mix;
    mix.outputs[output].gain_db = -6.0;
    repo.set_mix(id, mix);

    REQUIRE(facade.openProgram(id).isEmpty());
    const auto& opened = facade.shown_show().mixer()->library_mix();
    CHECK(opened.output(output).gain_db == -6.0);
    CHECK(opened.output(output).listen);
    CHECK_FALSE(opened.output(outputs.back().id).listen);
}

TEST_CASE("An output a program changes canvas on fits its Freeform entries' slides",
          "[app][signage][freeform]")
{
    MemoryFacade facade;
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    auto repo = programs_of(facade);
    const auto output = repo.load_outputs(id).front();
    const seventhslide::model::SignageEntry entry{
        .item_type = "freeform",
        .data = {{"name", "Notices"},
                 {"document", seventhslide::freeform::make_document("Notices", {output.id}).to_json()}}};
    const auto stored = repo.add_entry(id, entry);
    REQUIRE(facade.openProgram(id).isEmpty());

    const auto result = facade.shown_show().outputSettings()->updateOutputSettings(
        QString::fromStdString(output.id),
        {{QStringLiteral("canvasWidth"), 1080}, {QStringLiteral("canvasHeight"), 1920}});
    INFO(result.value(QStringLiteral("error")).toString().toStdString());
    REQUIRE_FALSE(result.contains(QStringLiteral("error")));
    const auto fitted = repo.get_entry(id, stored.id);
    REQUIRE(fitted);
    const auto doc = seventhslide::freeform::load_document(fitted->data.at("document"), "Notices");
    REQUIRE(doc);
    REQUIRE(doc->decks.size() == 1);
    CHECK(doc->decks.front().canvas == seventhslide::geom::CanvasSize{1080, 1920});
}

TEST_CASE("The theme designer edits the theme of the show it is opened in, and lets go of a "
          "program that closes",
          "[app][signage][themes]")
{
    MemoryFacade facade;
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    REQUIRE(facade.openProgram(id).isEmpty());
    auto& program = facade.shown_show();
    const auto main = first_output_id(program);
    const auto theme = make_theme(*program.themes(), QStringLiteral("song"), QStringLiteral("Welcome"));
    CHECK(facade.designedShow() == &facade.library_show());

    auto* edit = facade.slideEdit();
    REQUIRE(edit->openTheme(program.themes(), main, QStringLiteral("song"), theme));
    CHECK(facade.designedShow() == &program);
    // Not the library's: it has no such theme.
    CHECK_FALSE(edit->openTheme(nullptr, first_output_id(facade), QStringLiteral("song"), theme));
    REQUIRE(edit->openTheme(program.themes(), main, QStringLiteral("song"), theme));

    facade.closeProgram();
    CHECK_FALSE(edit->active());
    CHECK(facade.designedShow() == &facade.library_show());
    CHECK(edit->themes() == facade.library_show().themes());
}

TEST_CASE("Programs are made, copied, renamed and deleted; on a viewer's library none changes",
          "[app][signage]")
{
    MemoryFacade facade;
    auto* programs = facade.programs();
    CHECK(programs->editable());
    const auto id = make_program(facade, QStringLiteral("  Lobby "));
    CHECK(programs->program(id).value(QStringLiteral("name")) == QStringLiteral("Lobby"));
    CHECK_FALSE(programs->program(id).value(QStringLiteral("timeZone")).toString().isEmpty());

    REQUIRE(programs->updateProgram(id, {{QStringLiteral("name"), QStringLiteral("Front lobby")},
                                         {QStringLiteral("timeZone"), QStringLiteral("Europe/London")}})
                .isEmpty());
    CHECK_FALSE(programs->updateProgram(id, {{QStringLiteral("name"), QStringLiteral("Hall")},
                                             {QStringLiteral("timeZone"), QStringLiteral("Middle/Earth")}})
                    .isEmpty());
    CHECK(programs_of(facade).get_program(id)->name == "Front lobby");
    CHECK(programs->program(id).value(QStringLiteral("timeZone")) == QStringLiteral("Europe/London"));
    CHECK(programs->timeZones().contains(QStringLiteral("Europe/London")));

    // Off until switched on; kept in the library.
    CHECK_FALSE(programs->program(id).value(QStringLiteral("autoSend")).toBool());
    REQUIRE(programs->updateProgram(id, {{QStringLiteral("autoSend"), true}}).isEmpty());
    CHECK(programs->program(id).value(QStringLiteral("autoSend")).toBool());
    CHECK(programs_of(facade).get_program(id)->auto_send);

    // All of a change is kept, or none of it.
    auto& db = *facade.open_library().database();
    db.exec("CREATE TEMP TRIGGER refused BEFORE UPDATE OF auto_send ON signage_programs "
            "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    CHECK_FALSE(programs->updateProgram(id, {{QStringLiteral("name"), QStringLiteral("Hall")},
                                             {QStringLiteral("autoSend"), false}})
                    .isEmpty());
    CHECK(programs_of(facade).get_program(id)->name == "Front lobby");
    db.exec("DROP TRIGGER refused");

    // A copy is a program of its own.
    const auto copy = programs->duplicateProgram(id);
    REQUIRE(copy.contains(QStringLiteral("id")));
    const auto copy_id = copy.value(QStringLiteral("id")).toLongLong();
    CHECK(programs->program(copy_id).value(QStringLiteral("name")) == QStringLiteral("Front lobby copy"));
    const auto duplicate = programs_of(facade).get_program(copy_id);
    REQUIRE(duplicate);
    CHECK(duplicate->time_zone == "Europe/London");
    CHECK(programs->programs().size() == 2);

    // The open program follows its name.
    REQUIRE(facade.openProgram(id).isEmpty());
    QSignalSpy renamed(&facade, &SessionFacade::openProgramChanged);
    REQUIRE(programs->updateProgram(id, {{QStringLiteral("name"), QStringLiteral("Lobby")}}).isEmpty());
    CHECK(renamed.count() >= 1);
    CHECK(facade.openProgramName() == QStringLiteral("Lobby"));

    REQUIRE(programs->deleteProgram(copy_id).isEmpty());
    CHECK(programs->programs().size() == 1);
    CHECK_FALSE(programs->deleteProgram(copy_id).isEmpty());

    // A viewer's: listed and opened, and nothing made or changed.
    facade.set_read_only(true);
    CHECK_FALSE(programs->editable());
    CHECK(programs->createProgram(QStringLiteral("Other")).contains(QStringLiteral("error")));
    CHECK_FALSE(programs->updateProgram(id, {{QStringLiteral("name"), QStringLiteral("Other")}}).isEmpty());
    CHECK_FALSE(programs->updateProgram(id, {{QStringLiteral("autoSend"), false}}).isEmpty());
    CHECK_FALSE(programs->deleteProgram(id).isEmpty());
    CHECK(programs->programs().size() == 1);
    CHECK(facade.openProgram(id).isEmpty());
}

TEST_CASE("A program changed or deleted on another computer is shown as it is now", "[app][signage]")
{
    MemoryFacade facade;
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    REQUIRE(facade.openProgram(id).isEmpty());
    auto repo = programs_of(facade);

    // An output added there, as sync writes it.
    auto outputs = repo.load_outputs(id);
    auto window = seventhslide::theme::new_output("Window", outputs,
                                                  seventhslide::model::new_program_output_id());
    outputs.push_back(window);
    repo.save_outputs(id, outputs);
    repo.rename_program(id, "Front lobby");
    after_sync(facade, {"signage_outputs", "signage_programs"});
    REQUIRE(facade.other_show() != nullptr);
    CHECK(output_names(facade.shown_show().session().outputs())
          == std::vector<std::string>{"Main", "Window"});
    CHECK(facade.openProgramName() == QStringLiteral("Front lobby"));

    // The library's organization name, which the program's slides and the
    // pictures of its themes show.
    REQUIRE(facade.open_library().config() != nullptr);
    facade.open_library().config()->set_setting(seventhslide::model::k_setting_organization_name, "Grace");
    QSignalSpy redrawn(facade.shown_show().themes(), &seventhslide::app::ThemeController::libraryChanged);
    seventhslide::sync::Changed name;
    name.add("app_settings", seventhslide::model::k_setting_organization_name);
    facade.reload_after_sync(name);
    CHECK(facade.shown_show().session().organization_name() == "Grace");
    CHECK(redrawn.count() == 1);

    // Deleted there, with the library's settings changed in the same sync:
    // it closes here, before anything reads it.
    REQUIRE(repo.delete_program(id));
    after_sync(facade, {"signage_outputs", "signage_programs", "app_settings", "outputs", "font_files",
                        "media_files"});
    CHECK(facade.other_show() == nullptr);
    CHECK(facade.openProgramId() == -1);
    CHECK(facade.programs()->programs().isEmpty());
}

TEST_CASE("A program's background file stays while a copy of the program still shows it", "[app][signage][themes]")
{
    namespace theme = seventhslide::theme;
    MediaFacade facade;
    const auto id = make_program(facade, QStringLiteral("Lobby"));
    auto repo = programs_of(facade);
    auto outputs = repo.load_outputs(id);
    auto& background = outputs.front().bg_themes.front();
    const auto name = theme::new_owned_asset_name(background.id, "bg", ".png");
    REQUIRE(theme::set_owned_theme_asset(background, "bg", name).ok);
    repo.save_outputs(id, outputs);
    // Its file not there as it is duplicated, the copy gets none of its own.
    REQUIRE(facade.programs()->duplicateProgram(id).contains(QStringLiteral("id")));
    const auto file = theme::theme_assets_dir(facade.media_root()) / name;
    seventhslide::test::write_file(file, "picture");
    const auto unnamed = file.parent_path() / theme::new_owned_asset_name(background.id, "bg", ".png");
    seventhslide::test::write_file(unnamed, "picture");

    const auto output = QString::fromStdString(outputs.front().id);
    const auto theme_id = QString::fromStdString(background.id);
    const auto bg = QStringLiteral("bg");

    SECTION("the program deleted")
    {
        REQUIRE(facade.programs()->deleteProgram(id).isEmpty());
    }
    SECTION("its output deleted")
    {
        REQUIRE(facade.openProgram(id).isEmpty());
        REQUIRE(facade.shown_show().outputSettings()->deleteOutput(output).isEmpty());
    }
    SECTION("the theme deleted")
    {
        REQUIRE(facade.openProgram(id).isEmpty());
        auto& themes = *facade.shown_show().themes();
        REQUIRE(themes.create(output, bg, QStringLiteral("Other")).contains(QStringLiteral("id")));
        REQUIRE(themes.remove(output, bg, theme_id).isEmpty());
    }
    SECTION("the theme's background taken off")
    {
        REQUIRE(facade.openProgram(id).isEmpty());
        auto& themes = *facade.shown_show().themes();
        REQUIRE(themes.update_theme(output, bg, theme_id, QStringLiteral("Base"), {}, {}).isEmpty());
        CHECK(std::filesystem::exists(file));
        // As the editor closes.
        themes.prune_assets(output, theme_id);
    }
    SECTION("the theme given another picture")
    {
        REQUIRE(facade.openProgram(id).isEmpty());
        auto& themes = *facade.shown_show().themes();
        const auto picture = file.parent_path() / "picked.png";
        seventhslide::test::write_file(picture, "another");
        const auto upload = themes.upload_asset(output, theme_id, bg, seventhslide::test::url_of(picture));
        REQUIRE(seventhslide::test::wait_for_reply<QString>(
                    themes, &seventhslide::app::ThemeController::assetUploadFinished, upload)
                    .isEmpty());
    }
    CHECK(std::filesystem::exists(file));
    CHECK_FALSE(std::filesystem::exists(unnamed));
}
