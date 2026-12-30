// Playing, outputs, destinations and stacks through the facade (playback, output and stack controllers).

#include "fixture_files.hpp"
#include "refusals.hpp"
#include "row_signals.hpp"
#include "rundown_adds.hpp"
#include "scene_object_helpers.hpp"
#include "session_facade_fixture.hpp"
#include "memory_rundown_rows.hpp"
#include "output_host_test_helpers.hpp"
#include "output_preview_controller.hpp"
#include "freeform_picture_item.hpp"
#include "output_preview_item.hpp"
#include "overlay_text_item.hpp"
#include "pixel_compare.hpp"
#include "preview_job.hpp"
#include "session_remote_bridge.hpp"
#include "show_engine.hpp"
#include "show_events.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "wav_fixture.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/render/frame_rate.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/presenter_view.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/theme/theme_elements.hpp>

#include <nlohmann/json.hpp>

#include <QElapsedTimer>
#include <QPainter>
#include <QQuickWindow>
#include <QTest>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <set>
#include <thread>
#include <vector>

using namespace seventhslide::test::rundown_adds;

namespace MediaKindQml = seventhslide::app::MediaKindQml;
using seventhslide::app::refusal;

using namespace seventhslide::test::facade;
using seventhslide::app::LineMapModel;
using seventhslide::app::OutputListModel;
using seventhslide::audio::StripKind;
using seventhslide::model::AudioFades;
using seventhslide::session::StackSide;
using seventhslide::test::cell;
using seventhslide::test::centre;
using seventhslide::test::copy_video;
using seventhslide::test::output_id;
using seventhslide::test::save_picture;

namespace {

/// The source of the background video ``file`` of a theme.
[[nodiscard]] std::string background_key(const std::string& file)
{
    return seventhslide::scene::background_video_key("/static/theme_backgrounds/" + file);
}

/// Its latest picture; null while it has none.
[[nodiscard]] QImage background_picture(const seventhslide::app::PlaybackController& playback,
                                        const std::string& file)
{
    const auto* picture =
        seventhslide::render::source_image(&playback.background_frames(), background_key(file));
    return picture != nullptr ? *picture : QImage();
}

}  // namespace

TEST_CASE("A song whose verse order names nothing plays no slides, and the next one plays on", "[app]")
{
    MainFacade facade;
    auto& show = facade.library_show();
    for (const char* order : {"", "TH1", "v9"}) {
        INFO("order \"" << order << "\"");
        auto song = demo_song();
        song.lyrics = "---[Verse:1]---\nOne\nTwo\n";
        song.verse_order = order;
        show.live()->play_song(std::move(song));
        CHECK(show.program()->totalLines() == 0);
        CHECK_FALSE(show.program()->nextSlide());
        CHECK_FALSE(show.program()->prevSlide());
        CHECK_FALSE(show.program()->jumpToLine(0));
        const auto frames = show.session().scene_frames();
        REQUIRE(frames.size() == 1);
        CHECK((!frames[0].text || frames[0].text->lines.empty()));
        CHECK(frames[0].overlay.boxes.empty());

        show.live()->play_song(demo_song());
        CHECK(show.program()->totalLines() > 0);
    }
}

TEST_CASE("SessionFacade service select updates selected role", "[app]")
{
    MainFacade facade;

    facade.library_show().rundown()->open_rundown(
        1, seventhslide::test::memory_rows({seventhslide::test::song_item_on_stack(1, "First", "main"),
                                            seventhslide::test::song_item_on_stack(2, "Second", "main")}));
    REQUIRE(facade.library_show().rundown()->items()->rowCount() == 2);
    REQUIRE(facade.library_show().live()->service_item_index() == -1);

    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(facade.library_show().live()->service_item_index() == 0);
    REQUIRE(rundown_row(facade, 0, ServiceItemModel::SelectedRole).toBool());
    REQUIRE_FALSE(rundown_row(facade, 1, ServiceItemModel::SelectedRole).toBool());
    REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("First"));

    REQUIRE(facade.library_show().live()->selectServiceItem(1));
    REQUIRE(facade.library_show().live()->service_item_index() == 1);
    REQUIRE(rundown_row(facade, 1, ServiceItemModel::SelectedRole).toBool());
    REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("Second"));
}

TEST_CASE("SessionFacade live row follows the focused stack", "[app][stacks][actions]")
{
    MemoryFacade facade;
    const auto main = QStringLiteral("main");
    const auto lobby = new_stack(facade, "Lobby", "info");

    auto song = seventhslide::test::song_item_on_stack(1, "Hymn", main.toStdString());
    seventhslide::model::set_actions(song, {seventhslide::model::PlayAction{2}});
    facade.library_show().rundown()->open_rundown(
        1, seventhslide::test::memory_rows(
               {song, seventhslide::test::song_item_on_stack(2, "Notice", lobby.toStdString())}));
    const auto selected = [&](int row) { return rundown_row(facade, row, ServiceItemModel::SelectedRole).toBool(); };

    // The song's action plays the notice, but only the row on the focused
    // stack shows as live.
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(facade.library_show().stacks()->focusedStackId() == main);
    CHECK(selected(0));
    CHECK_FALSE(selected(1));

    facade.library_show().stacks()->setFocusedStackId(lobby);
    CHECK(selected(1));
    CHECK_FALSE(selected(0));
}

// The output cards and the remote's Blank and Freeze show the outputs' state,
// not a copy held by whichever stack tab has focus.
TEST_CASE("SessionFacade shows output blank and freeze whichever stack has focus", "[app][outputs][stacks]")
{
    MemoryFacade facade;
    const auto lobby = new_stack(facade, "Lobby", "info");
    facade.library_show().live()->play_song(demo_song());

    auto* outputs = facade.library_show().outputsOn();
    REQUIRE_FALSE(cell(*outputs, 0, OutputListModel::IsBlankRole).toBool());
    REQUIRE_FALSE(cell(*outputs, 0, OutputListModel::IsFrozenRole).toBool());
    QSignalSpy told(outputs, &QAbstractItemModel::dataChanged);
    facade.library_show().live()->toggleGlobalBlank();
    facade.library_show().live()->toggleGlobalFreeze();
    CHECK(told.count() == 2);
    facade.library_show().stacks()->setFocusedStackId(lobby);
    REQUIRE(facade.library_show().stacks()->focusedStackId() == lobby);

    CHECK(cell(*outputs, 0, OutputListModel::IsBlankRole).toBool());
    CHECK(cell(*outputs, 0, OutputListModel::IsFrozenRole).toBool());
    CHECK(facade.library_show().live()->global_blank());
    CHECK(facade.library_show().live()->global_freeze());
}

// Each control has one target, however many stacks are live: global blank
// and freeze are the outputs', a stack's are that stack's, and one never
// hides the other's state.
TEST_CASE("SessionFacade Blank and Freeze keep their target as stacks go live",
          "[app][stacks]")
{
    MemoryFacade facade;
    const auto main = QStringLiteral("main");
    const auto lobby = new_stack(facade, "Lobby", "info");

    facade.library_show().rundown()->open_rundown(
        1, seventhslide::test::memory_rows(
               {seventhslide::test::song_item_on_stack(1, "Hymn", main.toStdString()),
                seventhslide::test::song_item_on_stack(2, "Notice", lobby.toStdString())}));
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    const auto out = first_output_id(facade).toStdString();

    // Global on with one stack live stays on, and comes off, once a second
    // stack is live.
    facade.library_show().live()->toggleGlobalBlank();
    facade.library_show().live()->toggleGlobalFreeze();
    REQUIRE(facade.library_show().live()->selectServiceItem(1));
    REQUIRE(facade.library_show().stacks()->occupiedStacks().size() > 1);
    CHECK(facade.library_show().session().output_is_blank(out));
    CHECK(facade.library_show().session().output_is_frozen(out));
    facade.library_show().live()->toggleGlobalBlank();
    facade.library_show().live()->toggleGlobalFreeze();
    CHECK_FALSE(facade.library_show().session().output_is_blank(out));
    CHECK_FALSE(facade.library_show().session().output_is_frozen(out));

    // A stack's toggles touch that stack alone, and are seen in the stacks
    // list the tabs and the transport read.
    QSignalSpy notified(facade.library_show().stacks(),
                        &seventhslide::app::StackController::occupiedStacksChanged);
    REQUIRE(facade.library_show().stacks()->toggleStackBlank(lobby));
    REQUIRE(facade.library_show().stacks()->toggleStackFreeze(lobby));
    CHECK(notified.count() > 0);
    CHECK(facade.library_show().session().stack_is_blank(lobby.toStdString()));
    CHECK(facade.library_show().session().stack_is_frozen(lobby.toStdString()));
    CHECK_FALSE(facade.library_show().session().stack_is_blank(main.toStdString()));
    CHECK_FALSE(facade.library_show().session().output_is_blank(out));
    CHECK(entry_of(facade, lobby).value(QStringLiteral("blank")).toBool());
    CHECK(entry_of(facade, lobby).value(QStringLiteral("frozen")).toBool());
    CHECK_FALSE(entry_of(facade, main).value(QStringLiteral("blank")).toBool());

    // Shift+Esc's command lifts both kinds.
    facade.library_show().live()->toggleGlobalBlank();
    facade.library_show().live()->clearBlankFreeze();
    CHECK_FALSE(facade.library_show().session().output_is_blank(out));
    CHECK_FALSE(facade.library_show().session().stack_is_blank(lobby.toStdString()));
    CHECK_FALSE(facade.library_show().session().stack_is_frozen(lobby.toStdString()));
}

// Blank hides the picture: a video under it plays on, whichever kind of
// blank it is, so lifting it shows the video where it has got to.
TEST_CASE("SessionFacade Blank never pauses media", "[app][stacks]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Vid svc")) > 0);
    REQUIRE(add_video(*facade.library_show().rundown(), QStringLiteral("clip.mp4")));
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(facade.library_show().program()->mediaPlay());
    REQUIRE(facade.library_show().program()->mediaPlaying());

    facade.library_show().live()->toggleGlobalBlank();
    CHECK(facade.library_show().live()->global_blank());
    CHECK(facade.library_show().program()->mediaPlaying());
    facade.library_show().live()->toggleGlobalBlank();

    REQUIRE(facade.library_show().live()->toggleOutputBlank(first_output_id(facade)));
    CHECK(facade.library_show().program()->mediaPlaying());
    REQUIRE(facade.library_show().live()->toggleOutputBlank(first_output_id(facade)));

    REQUIRE(facade.library_show().stacks()->toggleStackBlank(facade.library_show().stacks()->focusedStackId()));
    CHECK(facade.library_show().program()->mediaPlaying());
}

TEST_CASE("A video whose file is missing plays, pauses and seeks", "[app]")
{
    MemoryFacade facade;

    REQUIRE(facade.library()->createService(QStringLiteral("Vid svc")) > 0);
    REQUIRE(add_video(*facade.library_show().rundown(), QStringLiteral("clip.mp4")));
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(facade.library_show().program()->videoMode());
    // Missing on-disk file: play updates session flags without libmpv init.
    REQUIRE(facade.library_show().program()->mediaPositionSec() == Catch::Approx(0.0));
    REQUIRE(facade.library_show().program()->mediaDurationSec() == Catch::Approx(0.0));
    REQUIRE(facade.library_show().program()->mediaPlay());
    REQUIRE(facade.library_show().program()->mediaPlaying());
    REQUIRE(facade.library_show().program()->mediaPause());
    REQUIRE_FALSE(facade.library_show().program()->mediaPlaying());
    // Seek is accepted; with no file loaded, the side reads where it was
    // told it stands, as it reads whether it plays.
    REQUIRE(facade.library_show().program()->mediaSeek(12.5));
    REQUIRE(facade.library_show().program()->mediaPositionSec() == Catch::Approx(12.5));
    REQUIRE(facade.library_show().program()->mediaDurationSec() == Catch::Approx(0.0));
    REQUIRE(facade.library_show().program()->mediaRestart());
    REQUIRE(facade.library_show().program()->mediaPlaying());

    const auto frames = facade.library_show().session().scene_frames();
    REQUIRE_FALSE(frames.empty());
    REQUIRE(frames[0].video.has_value());
    REQUIRE(frames[0].video->url == "/static/videos/clip.mp4");
}

TEST_CASE("SessionFacade playBible standalone", "[app]")
{
    MemoryFacade facade;
    choose_john_3(facade);
    REQUIRE(facade.library_show().live()->playBible(16, 17));
    REQUIRE(facade.library_show().session().focused_stack().program.bible_mode_active());
    REQUIRE(facade.library_show().live()->current_title().contains(QStringLiteral("John")));

    // Line controller: verse ref lives in the label, not duplicated in text.
    auto* map = facade.library_show().program()->lines();
    const auto label0 = cell(*map, 0, LineMapModel::LabelRole).toString();
    const auto text0 = cell(*map, 0, LineMapModel::TextRole).toString();
    REQUIRE(label0 == QStringLiteral("3:16"));
    REQUIRE_FALSE(text0.startsWith(QStringLiteral("3:16")));
    REQUIRE(text0.contains(QStringLiteral("For God so loved")));

    const auto frames = facade.library_show().session().scene_frames();
    REQUIRE_FALSE(frames.empty());
    REQUIRE(element_text(frames[0], "te_bible_ref").find("John") != std::string::npos);
    REQUIRE(element_text(frames[0], "te_bible_ref").find("KJV") != std::string::npos);
    REQUIRE(frames[0].text.has_value());
}

TEST_CASE("An output card's preview draws what the output's destinations are shown",
          "[app][present][preview]")
{
    SessionFacade facade;

    const OutputConfig stage{.id = "out-stage", .name = "Stage", .canvas_width = 1280,
                             .canvas_height = 720};
    facade.set_outputs({make_main(), stage});
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    REQUIRE(facade.library_show().engine().output_host() == &host);

    const QString main = QStringLiteral("out-main");
    const QString stage_id = QStringLiteral("out-stage");
    // No destination is enabled: the previews' holds are what make each
    // output present at all.
    seventhslide::render::ScenePresenter* main_presenter = host.hold_presenter(main);
    seventhslide::render::ScenePresenter* stage_presenter = host.hold_presenter(stage_id);
    // Two previews of one output share its one presentation.
    REQUIRE(host.hold_presenter(main) == main_presenter);
    REQUIRE(stage_presenter != main_presenter);

    facade.library_show().live()->play_song(demo_song());
    QCoreApplication::processEvents();  // the present pass play_song queued

    const auto expected_main = facade.library_show().session().scene_frame(main.toStdString());
    const auto expected_stage = facade.library_show().session().scene_frame(stage_id.toStdString());
    REQUIRE(expected_main.has_value());
    REQUIRE(expected_stage.has_value());
    REQUIRE(main_presenter->current_frame() != nullptr);
    REQUIRE(stage_presenter->current_frame() != nullptr);
    REQUIRE(*main_presenter->current_frame() == *expected_main);
    REQUIRE(*stage_presenter->current_frame() == *expected_stage);

    SECTION("an output card shows its output's presenter")
    {
        seventhslide::app::OutputPreviewItem card;
        card.setShow(&facade.library_show());
        card.setOutputId(main);
        const auto* view = card.findChild<seventhslide::render::PresenterView*>();
        REQUIRE(view != nullptr);
        REQUIRE(view->presenter() == main_presenter);
        // Each picture draws the operator's whole window again.
        CHECK(view->period() == seventhslide::render::frame_period(30));

        card.setOutputId(stage_id);
        REQUIRE(view->presenter() == stage_presenter);

        facade.set_output_host(nullptr);  // a test without a host shows nothing
        REQUIRE(view->presenter() == nullptr);
    }
}

TEST_CASE("A gallery's next picture is drawn from the one made ready for it", "[app][present]")
{
    MediaFacade facade;
    facade.set_outputs({make_main()});
    const auto images = facade.media_root() / "images";
    for (const auto& [name, color] : {std::pair{"a.png", Qt::red}, {"b.png", Qt::blue}}) {
        save_picture(images / name, {64, 36}, color);
    }
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    const QString main = QStringLiteral("out-main");
    auto* presenter = host.hold_presenter(main);
    auto& engine = facade.library_show().engine();
    engine.session().play_media(
        {seventhslide::model::ContentKind::Image,
         {{"folder_name", "Slides"}, {"images", nlohmann::json::array({"a.png", "b.png"})}}});
    const auto shown = [&] {
        engine.present();
        presenter->settle();
        return presenter->surface(QSize(1920, 1080), Qt::black).pixelColor(960, 540);
    };
    REQUIRE(shown() == QColor(Qt::red));

    QCoreApplication::processEvents();  // what the present put off
    QThreadPool::globalInstance()->waitForDone();
    // With its file gone, only the picture made ready can be drawn.
    REQUIRE(std::filesystem::remove(images / "b.png"));
    REQUIRE(engine.session().focused_stack().program.next_slide());
    CHECK(shown() == QColor(Qt::blue));
}

TEST_CASE("An output with every stack off is black, or see-through where it is keyed", "[app][present][preview]")
{
    MediaFacade facade;
    keep_outputs(facade, {make_main(), {.id = "out-stage", .name = "Stage"}});
    save_picture(facade.media_root() / "images" / "red.png", {64, 36}, Qt::red);
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    // The previews' and every destination's.
    auto* main = host.hold_presenter(QStringLiteral("out-main"));
    auto* stage = host.hold_presenter(QStringLiteral("out-stage"));
    facade.library_show().engine().session().play_media({seventhslide::model::ContentKind::Image,
                                                         {{"filename", "red.png"}}});
    const auto shown = [&](seventhslide::render::ScenePresenter* presenter, const QColor& behind) {
        facade.library_show().engine().present();
        presenter->settle();
        return presenter->surface(QSize(1920, 1080), behind).pixelColor(960, 540);
    };
    const auto turn_off = [&](const QStringList& stacks) {
        set_output(facade, QStringLiteral("Stage"), {{QStringLiteral("disabledStackIds"), stacks}});
    };
    REQUIRE(shown(stage, Qt::black) == QColor(Qt::red));

    turn_off({QStringLiteral("main")});
    CHECK(shown(stage, Qt::black) == QColor(Qt::black));
    CHECK(shown(stage, Qt::transparent).alpha() == 0);
    CHECK(shown(main, Qt::black) == QColor(Qt::red));

    turn_off({});
    CHECK(shown(stage, Qt::black) == QColor(Qt::red));
}

TEST_CASE("An output card's preview lets go of a host that goes first", "[app][preview]")
{
    MainFacade facade;
    seventhslide::app::OutputPreviewItem card;
    card.setShow(&facade.library_show());
    card.setOutputId(QStringLiteral("out-main"));
    const auto* view = card.findChild<seventhslide::render::PresenterView*>();
    REQUIRE(view != nullptr);
    {
        seventhslide::render::OutputWindowHost host;
        facade.set_output_host(&host);
        facade.library_show().live()->play_song(demo_song());
        QCoreApplication::processEvents();
        REQUIRE(view->presenter() != nullptr);
        REQUIRE(view->presenter()->has_content());
    }
    // The host deleted its presenters; the card no longer points at one.
    REQUIRE(view->presenter() == nullptr);
}

TEST_CASE("On a canvas past 2560 a gallery's pictures are drawn at its full size", "[app][present]")
{
    MediaFacade facade;
    auto wide = make_main();
    wide.canvas_width = 3200;
    wide.canvas_height = 400;
    facade.set_outputs({wide});
    // Columns one pixel wide, which a picture scaled down to 2560 blurs.
    QImage columns(3200, 400, QImage::Format_RGB32);
    for (int x = 0; x < columns.width(); ++x) {
        for (int y = 0; y < columns.height(); ++y) {
            columns.setPixel(x, y, x % 2 == 0 ? qRgb(255, 0, 0) : qRgb(0, 0, 255));
        }
    }
    for (const char* name : {"a.png", "b.png", "c.png"}) {
        save_picture(facade.media_root() / "images" / name, columns);
    }
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    auto* presenter = host.hold_presenter(QStringLiteral("out-main"));
    auto& engine = facade.library_show().engine();
    engine.session().play_media(
        {seventhslide::model::ContentKind::Image,
         {{"folder_name", "Slides"},
          {"images", nlohmann::json::array({"a.png", "b.png", "c.png"})}}});
    const auto drawn_whole = [&] {
        engine.present();
        presenter->settle();
        const QImage out = presenter->surface(QSize(3200, 400), Qt::black);
        return out.pixelColor(1600, 200) == QColor(Qt::red)
               && out.pixelColor(1601, 200) == QColor(Qt::blue);
    };
    CHECK(drawn_whole());
    CHECK(engine.pictures_in_use()
          == std::set<std::string>{"/static/images/a.png", "/static/images/b.png"});
    QCoreApplication::processEvents();  // what the present put off
    QThreadPool::globalInstance()->waitForDone();
    REQUIRE(engine.session().focused_stack().program.next_slide());
    CHECK(drawn_whole());

    // Blanked, it and the ones either side of it stay ready.
    engine.session().set_global_blank(true);
    engine.present();
    CHECK(engine.pictures_in_use()
          == std::set<std::string>{"/static/images/a.png", "/static/images/b.png",
                                   "/static/images/c.png"});
}

TEST_CASE("An item drawn from a show takes only a show, and follows only the one it holds",
          "[app][preview][shows]")
{
    MainFacade first_facade;
    MainFacade second_facade;
    auto& first = first_facade.library_show();
    auto& second = second_facade.library_show();
    seventhslide::render::OutputWindowHost first_host;
    seventhslide::render::OutputWindowHost second_host;
    seventhslide::app::OutputPreviewItem card;
    card.setOutputId(QStringLiteral("out-main"));
    const auto* view = card.findChild<seventhslide::render::PresenterView*>();
    REQUIRE(view != nullptr);
    QSignalSpy changed(&card, &seventhslide::app::ShowBoundItem::showChanged);

    // The property is the show's own type: any other object is refused, not
    // taken as no show, and a session is not a show.
    QObject other;
    CHECK_FALSE(card.setProperty("show", QVariant::fromValue(&other)));
    CHECK_FALSE(card.setProperty("show", QVariant::fromValue<SessionFacade*>(&first_facade)));
    CHECK(card.show() == nullptr);
    CHECK(changed.isEmpty());
    // A painted item draws with the session's fonts, and takes only a session.
    seventhslide::app::OverlayTextItem text;
    QSignalSpy text_changed(&text, &seventhslide::app::SessionBoundPaintedItem::sessionChanged);
    CHECK_FALSE(text.setProperty("session", QVariant::fromValue(&other)));
    CHECK(text.setProperty("session", QVariant::fromValue<SessionFacade*>(&first_facade)));
    CHECK(text.session() == &first_facade);
    CHECK(text_changed.size() == 1);

    REQUIRE(card.setProperty("show", QVariant::fromValue(&first)));
    CHECK(card.show() == &first);
    card.setShow(&first);
    CHECK(changed.size() == 1);
    // What it follows of the show it holds: a host arriving.
    first_facade.set_output_host(&first_host);
    CHECK(view->presenter() != nullptr);

    // Another show: the first's host is let go, and its changes no longer reach the card.
    card.setShow(&second);
    CHECK(changed.size() == 2);
    CHECK(view->presenter() == nullptr);
    first_facade.set_output_host(nullptr);
    first_facade.set_output_host(&first_host);
    CHECK(view->presenter() == nullptr);
    second_facade.set_output_host(&second_host);
    CHECK(view->presenter() != nullptr);

    // None: nothing is drawn, and nothing of the show is followed.
    card.setShow(nullptr);
    CHECK(changed.size() == 3);
    CHECK(view->presenter() == nullptr);
    second_facade.set_output_host(nullptr);
    second_facade.set_output_host(&second_host);
    CHECK(view->presenter() == nullptr);
}

namespace {

/// The stage's picture item, counting the times it is painted.
class CountedPicture : public seventhslide::app::FreeformPictureItem {
public:
    using FreeformPictureItem::FreeformPictureItem;

    void paint(QPainter* painter) override
    {
        ++paints_;
        FreeformPictureItem::paint(painter);
    }
    [[nodiscard]] int paints() const noexcept { return paints_; }

private:
    int paints_ = 0;
};

}  // namespace

TEST_CASE("A painted item paints again as a file arrives in the session it holds, and in no other",
          "[app][preview]")
{
    auto first = std::make_unique<InOwnFolder<DiskFacade>>();
    InOwnFolder<DiskFacade> second;

    QQuickWindow window;
    window.resize(64, 36);
    window.setColor(Qt::black);
    auto* picture = new CountedPicture(window.contentItem());
    picture->setSize(QSizeF(64, 36));
    REQUIRE(picture->setProperty("fit", QStringLiteral("fill")));
    REQUIRE(picture->setProperty("filename", QStringLiteral("late.png")));
    window.show();
    const auto shown = [&] { return centre(window.grabWindow()); };

    // The picture is not in the library yet: nothing is painted.
    picture->setSession(first.get());
    CHECK(shown() == QColor(Qt::black));
    // On the disk, but not said to have arrived: not painted again.
    save_picture(first->media_root() / "images" / "late.png", {64, 36}, Qt::red);
    int paints = picture->paints();
    CHECK(shown() == QColor(Qt::black));
    CHECK(picture->paints() == paints);
    // Arrived: painted again, from the session's image cache.
    first->media_arrived({"images/late.png"});
    CHECK(shown() == QColor(Qt::red));
    CHECK(picture->paints() > paints);

    // Another session: painted from its library.
    save_picture(second.media_root() / "images" / "late.png", {64, 36}, Qt::blue);
    picture->setSession(&second);
    CHECK(shown() == QColor(Qt::blue));
    // A file arriving in the first no longer paints it; one in the second does.
    paints = picture->paints();
    first->media_arrived({"images/late.png"});
    CHECK(shown() == QColor(Qt::blue));
    CHECK(picture->paints() == paints);
    second.media_arrived({"images/late.png"});
    CHECK(shown() == QColor(Qt::blue));
    CHECK(picture->paints() > paints);

    // The session going while the item holds it: it lets go of it as it
    // goes, as if set to none, and paints again with nothing from it.
    picture->setSession(first.get());
    CHECK(shown() == QColor(Qt::red));
    QSignalSpy let_go(picture, &seventhslide::app::SessionBoundPaintedItem::sessionChanged);
    paints = picture->paints();
    first.reset();
    CHECK(picture->session() == nullptr);
    CHECK(let_go.size() == 1);
    CHECK(shown() == QColor(Qt::black));
    CHECK(picture->paints() > paints);
    // And it takes another.
    picture->setSession(&second);
    CHECK(picture->session() == &second);
    CHECK(shown() == QColor(Qt::blue));
}

TEST_CASE("A host that goes before the session is let go everywhere", "[app][preview]")
{
    MemoryFacade facade;
    const OutputConfig stage{.id = "out-stage", .name = "Stage"};
    keep_outputs(facade, {make_main(), stage});
    QSignalSpy displays_changed(facade.library_show().destinations(),
                                &seventhslide::app::DestinationEditor::displaysChanged);
    {
        seventhslide::render::OutputWindowHost host;
        facade.set_output_host(&host);
        REQUIRE_FALSE(facade.library_show().destinations()->displays().isEmpty());
        displays_changed.clear();
    }
    CHECK(facade.library_show().destinations()->displays().isEmpty());
    CHECK_FALSE(displays_changed.isEmpty());

    // Each controller that painted to it goes on without it (under ASan, any
    // that still reached for it would fail here).
    facade.library_show().destinations()->refreshDisplays();
    CHECK(facade.library_show().destinations()->displays().isEmpty());
    facade.library_show().live()->play_song(demo_song());
    QCoreApplication::processEvents();
    CHECK(facade.library_show().session().has_build());
    REQUIRE(facade.library_show().outputSettings()->deleteOutput(output_id(facade, QStringLiteral("Stage"))).isEmpty());
}

// A clock that only a mid-song theme (a theme chip) shows still ticks.
TEST_CASE("A clock in a theme chip's theme ticks", "[app][clock]")
{
    SessionFacade facade;
    auto oc = make_main();
    seventhslide::test::use_design(oc, seventhslide::theme::default_elements());
    auto clocked = seventhslide::theme::default_elements();
    clocked.song.push_back(seventhslide::test::clock_element("te_clock"));
    oc.song_themes.push_back(
        {.id = "clocked", .name = "Clocked",
         .style = {{std::string(seventhslide::theme::k_elements_key), clocked.to_json()}}});
    facade.set_outputs({oc});
    auto song = demo_song();
    song.verse_order = "V1 TH1 V2";
    song.theme_map = chip_pack("V1 TH1 V2", {{"TH1", {{"theme", "clocked"}}}});
    facade.library_show().live()->play_song(song);
    QCoreApplication::processEvents();  // the present queued by play_song
    // The clock is in the chip's theme only: the first verse shows none.
    const auto first = facade.library_show().session().scene_frame("out-main");
    REQUIRE(first);
    REQUIRE_FALSE(seventhslide::render::scene_frame_has_clock(*first));

    // Move on to the chip's slides; from then on the clock ticks.
    const auto shows_clock = [&facade] {
        const auto f = facade.library_show().session().scene_frame("out-main");
        return f && seventhslide::render::scene_frame_has_clock(*f);
    };
    while (!shows_clock()) {
        REQUIRE(facade.library_show().program()->nextSlide());
    }
    QCoreApplication::processEvents();  // the present queued by nextSlide

    QSignalSpy frames(&facade.library_show().engine(), &ShowEngine::framesChanged);
    REQUIRE(frames.wait(2500));  // the next tick
}

TEST_CASE("A clock tick recomposes only the outputs showing a clock", "[app][clock]")
{
    SessionFacade facade;
    auto main_oc = make_main();
    auto design = seventhslide::theme::default_elements();
    design.song.push_back(seventhslide::test::clock_element("te_clock"));
    seventhslide::test::use_design(main_oc, design);
    OutputConfig stage{.id = "out-stage", .name = "Stage"};
    seventhslide::test::use_design(stage, seventhslide::theme::default_elements());
    facade.set_outputs({main_oc, stage});

    // Seen as the destinations see it: through each output's presenter.
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    seventhslide::render::ScenePresenter* main_presenter =
        host.hold_presenter(QStringLiteral("out-main"));
    seventhslide::render::ScenePresenter* stage_presenter =
        host.hold_presenter(QStringLiteral("out-stage"));
    std::vector<std::uint64_t> main_seen;
    std::vector<std::uint64_t> stage_seen;
    const auto conn = QObject::connect(
        &facade.library_show().engine(), &ShowEngine::framesChanged, &facade, [&]() {
            main_seen.push_back(main_presenter->revision());
            stage_seen.push_back(stage_presenter->revision());
        });
    facade.library_show().live()->play_song(demo_song());
    QCoreApplication::processEvents();  // the full pass play_song queued
    REQUIRE(main_seen.size() == 1);
    REQUIRE(main_presenter->has_content());
    REQUIRE(stage_presenter->has_content());

    QSignalSpy frames(&facade.library_show().engine(), &ShowEngine::framesChanged);
    QSignalSpy revisions(&facade.library_show(), &ShowConsole::previewRevisionChanged);
    REQUIRE(frames.wait(2500));  // the next tick
    CHECK(revisions.isEmpty());
    QObject::disconnect(conn);
    REQUIRE(main_seen.size() == 2);
    CHECK(main_seen[1] > main_seen[0]);  // presented again
    CHECK(stage_seen[1] == stage_seen[0]);  // left as it was
}

TEST_CASE("SessionFacade output settings create/update/delete", "[app]")
{
    MemoryFacade facade;
    auto* settings = facade.library_show().outputSettings();

    const auto created = settings->createOutput(QStringLiteral("Foldback"));
    REQUIRE_FALSE(created.contains(QStringLiteral("error")));
    REQUIRE(created.value(QStringLiteral("name")).toString() == QStringLiteral("Foldback"));
    REQUIRE(facade.library_show().outputs()->rowCount() == 2);

    auto kept = settings->getOutputSettings(output_id(facade, QStringLiteral("Foldback")));
    REQUIRE(kept.value(QStringLiteral("canvasWidth")).toInt() == 1920);

    set_output(facade, QStringLiteral("Foldback"),
               {{QStringLiteral("name"), QStringLiteral("Stage")},
                {QStringLiteral("canvasWidth"), 1280},
                {QStringLiteral("canvasHeight"), 720},
                {QStringLiteral("exemptFromGlobalBlank"), true},
                {QStringLiteral("blankBackgrounds"), true},
                {QStringLiteral("icon"), QStringLiteral("projector")}});
    kept = settings->getOutputSettings(output_id(facade, QStringLiteral("Stage")));
    REQUIRE(kept.value(QStringLiteral("name")).toString() == QStringLiteral("Stage"));
    REQUIRE(kept.value(QStringLiteral("canvasWidth")).toInt() == 1280);
    REQUIRE(kept.value(QStringLiteral("exemptFromGlobalBlank")).toBool());
    REQUIRE(kept.value(QStringLiteral("blankBackgrounds")).toBool());
    REQUIRE(kept.value(QStringLiteral("icon")).toString() == QStringLiteral("projector"));
    // The list shows it too.
    const auto* outputs = facade.library_show().outputs();
    CHECK(cell(*outputs, 1, OutputListModel::NameRole).toString() == QStringLiteral("Stage"));
    CHECK(cell(*outputs, 1, OutputListModel::IconRole).toString() == QStringLiteral("projector"));

    // The stacks it leaves out are kept as chosen, in the order given.
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby"), QStringLiteral("info")).isEmpty());
    const QVariantList all_stacks = facade.library_show().stacks()->stacks();
    REQUIRE(all_stacks.size() >= 2);
    const QVariantList chosen{all_stacks.back().toMap().value(QStringLiteral("id")),
                              all_stacks.front().toMap().value(QStringLiteral("id"))};
    set_output(facade, QStringLiteral("Stage"), {{QStringLiteral("disabledStackIds"), chosen}});
    kept = settings->getOutputSettings(output_id(facade, QStringLiteral("Stage")));
    CHECK(kept.value(QStringLiteral("disabledStackIds")).toList() == chosen);
    // So are the content types it leaves out.
    const QVariantList left_out{QStringLiteral("video"), QStringLiteral("image")};
    set_output(facade, QStringLiteral("Stage"), {{QStringLiteral("disabledContentTypes"), left_out}});
    kept = settings->getOutputSettings(output_id(facade, QStringLiteral("Stage")));
    CHECK(kept.value(QStringLiteral("disabledContentTypes")).toList() == left_out);
    // Fields left out keep their values.
    CHECK(kept.value(QStringLiteral("canvasWidth")).toInt() == 1280);

    const auto ids = outputs->ids();
    REQUIRE(settings->reorderOutputs({ids[1], ids[0]}).isEmpty());
    REQUIRE(facade.library_show().session().outputs().front().name == "Stage");

    // A stale order list is refused and loses nothing: both outputs are still
    // live, and the next edit persists both.
    REQUIRE_FALSE(settings->reorderOutputs({ids[0], QStringLiteral("gone")}).isEmpty());
    REQUIRE(facade.library_show().session().outputs().size() == 2);
    REQUIRE(facade.library_show().session().outputs().front().name == "Stage");
    REQUIRE(facade.library_show().outputs()->rowCount() == 2);

    REQUIRE(settings->deleteOutput(output_id(facade, QStringLiteral("Stage"))).isEmpty());
    REQUIRE(facade.library_show().outputs()->rowCount() == 1);
    // The last one too: a library may have none, and then nothing is shown.
    REQUIRE(settings->deleteOutput(first_output_id(facade)).isEmpty());
    CHECK(facade.library_show().outputs()->rowCount() == 0);
    CHECK(facade.library_show().session().outputs().empty());
    CHECK(facade.library_show().session().primary_output() == nullptr);
}

TEST_CASE("Of two outputs with one name, a command changes the one it is given", "[app]")
{
    MemoryFacade facade;
    auto& show = facade.library_show();
    auto* settings = show.outputSettings();
    auto* themes = show.themes();
    const auto first = first_output_id(facade);
    const auto second = settings->createOutput(QStringLiteral("Side")).value(QStringLiteral("id")).toString();
    // As when two computers each added one.
    show.session().outputs().back().name = show.session().outputs().front().name;
    facade.open_library().config()->save_outputs(show.session().outputs());
    const auto first_before = settings->getOutputSettings(first);

    const auto song = QStringLiteral("song");
    const auto theme = QStringLiteral("theme");
    const auto first_themes = themes->list(first, song);
    const auto first_defaults = themes->categoryDefaults(first);
    const auto made = themes->create(second, song, QStringLiteral("Evening")).value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(made.isEmpty());
    REQUIRE(themes->setDefault(second, song, theme, made).isEmpty());
    CHECK(themes->categoryDefaults(second).value(song).toMap().value(theme).toString() == made);
    REQUIRE(facade.slideEdit()->openTheme(nullptr, second, song, made));
    REQUIRE(facade.slideEdit()->save().isEmpty());
    CHECK(themes->list(first, song) == first_themes);
    CHECK(themes->categoryDefaults(first) == first_defaults);

    REQUIRE_FALSE(settings->updateOutputSettings(second, {{QStringLiteral("icon"), QStringLiteral("projector")}})
                      .contains(QStringLiteral("error")));
    CHECK(settings->getOutputSettings(second).value(QStringLiteral("icon")) == QStringLiteral("projector"));
    REQUIRE(settings->setOutputOn(second, false).isEmpty());
    CHECK(show.outputsOn()->ids() == QStringList{first});
    REQUIRE(settings->deleteOutput(second).isEmpty());
    CHECK(show.outputs()->ids() == QStringList{first});
    CHECK(settings->getOutputSettings(first) == first_before);
}

// Destinations follow their output by id: renaming the output retitles its
// open window and leaves it showing the live content.
TEST_CASE("Renaming an output keeps its open window on air", "[app][outputs][destinations]")
{
    MemoryFacade facade;
    keep_outputs(facade, {make_main()});
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    facade.library_show().live()->play_song(demo_song());

    const auto dest = facade.library_show().destinations()
                          ->add(QStringLiteral("out-main"), QStringLiteral("display"))
                          .value(QStringLiteral("id"))
                          .toString();
    REQUIRE(facade.library_show().destinations()->setEnabled(dest, true).isEmpty());
    QCoreApplication::processEvents();
    auto* win = host.window(QStringLiteral("out-main"));
    REQUIRE(win != nullptr);

    set_output(facade, QStringLiteral("Main"), {{QStringLiteral("name"), QStringLiteral("Stage")}});
    QCoreApplication::processEvents();
    REQUIRE(host.window(QStringLiteral("out-main")) == win);
    CHECK(win->title().contains(QStringLiteral("Stage")));
    CHECK(host.is_open(QStringLiteral("out-main")));
    CHECK(facade.library_show().destinations()->list(QStringLiteral("out-main")).size() == 1);

    REQUIRE(facade.library_show().program()->nextSlide());
    QCoreApplication::processEvents();
    const auto* shown = win->presenter()->current_frame();
    REQUIRE(shown != nullptr);
    CHECK(shown->output_name == "Stage");
    CHECK(shown->slide_index == facade.library_show().session().scene_frame("out-main")->slide_index);
}

TEST_CASE("Each change to a destination is told once", "[app][destinations]")
{
    MainFacade facade;
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    facade.enable_audience_outputs();
    auto& destinations = *facade.library_show().destinations();
    const auto open = [&host] { return host.is_open(QStringLiteral("out-main")); };
    const auto id =
        destinations.add(QStringLiteral("out-main"), QStringLiteral("display")).value(QStringLiteral("id")).toString();

    QSignalSpy changed(&destinations, &seventhslide::app::DestinationEditor::changed);
    REQUIRE(destinations.setEnabled(id, true).isEmpty());
    CHECK(changed.count() == 1);
    CHECK(open());
    // It is so already: nothing changes.
    REQUIRE(destinations.setIgnoreLive(id, false).isEmpty());
    CHECK(changed.count() == 1);

    changed.clear();
    destinations.setLiveOn(false);
    CHECK(changed.count() == 1);
    CHECK_FALSE(open());
    // Live comes on, and then what follows it opens.
    changed.clear();
    destinations.setLiveOn(true);
    CHECK(changed.count() == 2);
    CHECK(open());

    changed.clear();
    REQUIRE(destinations.remove(id).isEmpty());
    CHECK(changed.count() == 1);
    CHECK_FALSE(open());
}

TEST_CASE("An output host that was replaced tells the destinations nothing", "[app][destinations]")
{
    MainFacade facade;
    seventhslide::render::OutputWindowHost first;
    seventhslide::render::OutputWindowHost second;
    facade.set_output_host(&first);
    auto& destinations = *facade.library_show().destinations();
    QSignalSpy status(&destinations, &seventhslide::app::DestinationEditor::statusChanged);
    emit first.sinkStatusChanged();
    CHECK(status.count() == 1);

    facade.set_output_host(&second);
    status.clear();
    emit first.sinkStatusChanged();
    CHECK(status.isEmpty());
    emit second.sinkStatusChanged();
    CHECK(status.count() == 1);

    // Taken away and given back, it is heard once, not twice.
    facade.set_output_host(nullptr);
    facade.set_output_host(&second);
    status.clear();
    emit second.sinkStatusChanged();
    CHECK(status.count() == 1);
}

TEST_CASE("A destination's sound device is set as its kind has one", "[app][destinations]")
{
    MainFacade facade;
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    auto& destinations = *facade.library_show().destinations();
    const auto add = [&destinations](const char* type) {
        const auto id = destinations.add(QStringLiteral("out-main"), QString::fromLatin1(type))
                            .value(QStringLiteral("id")).toString();
        REQUIRE_FALSE(id.isEmpty());
        return id;
    };
    const auto device = QStringLiteral("hdmi-0");
    // A display's sound plays on one, or on none.
    const auto display = add("display");
    CHECK(destinations.setSoundDevice(display, device).isEmpty());
    CHECK(host.registry().find(display)->audio_device == device);
    CHECK(destinations.setSoundDevice(display, {}).isEmpty());
    CHECK(host.registry().find(display)->audio_device.isEmpty());
    // A sound device destination is one.
    const auto sound = add("audio");
    CHECK(destinations.setSoundDevice(sound, device).isEmpty());
    CHECK(host.registry().find(sound)->target_key == device);
    CHECK_FALSE(destinations.setSoundDevice(sound, {}).isEmpty());
    CHECK(host.registry().find(sound)->target_key == device);
}

TEST_CASE("An unknown kind of destination is refused; NDI takes a name and transparency, a display a screen",
          "[app][destinations]")
{
    MainFacade facade;
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    auto& destinations = *facade.library_show().destinations();
    CHECK(destinations.add(QStringLiteral("out-main"), QStringLiteral("fax")).contains(QStringLiteral("error")));

    // Changed while it is off, which needs no runtime.
    host.replace_destinations(nlohmann::json::array({seventhslide::test::destination_record("n", "ndi")}));
    const auto ndi = QStringLiteral("n");
    CHECK(destinations.setSourceName(ndi, QStringLiteral("Foyer")).isEmpty());
    CHECK(host.registry().find(ndi)->target_key == QStringLiteral("Foyer"));
    CHECK_FALSE(destinations.setSourceName(ndi, QStringLiteral("  ")).isEmpty());
    CHECK(destinations.setAlpha(ndi, true).isEmpty());
    CHECK(host.registry().find(ndi)->alpha);

    // From a screen that is not there, as a new one has the only screen already.
    host.replace_destinations(nlohmann::json::array(
        {seventhslide::test::destination_record("d", "display", {{"key", "serial:nope"}})}));
    const auto display = QStringLiteral("d");
    const auto screen = seventhslide::test::first_display_key(host);
    CHECK(destinations.setTarget(display, screen).isEmpty());
    CHECK(host.registry().find(display)->target_key == screen);
}

TEST_CASE("SessionFacade stacks persist and stay hidden until occupied", "[app][stacks]")
{
    MemoryFacade facade;

    REQUIRE(facade.library_show().stacks()->stacks().size() == 1);
    REQUIRE(facade.library_show().stacks()->stacks().front().toMap().value(QStringLiteral("id")).toString()
            == QStringLiteral("main"));
    REQUIRE(facade.library_show().stacks()->occupiedStacks().isEmpty());

    const auto lobby = new_stack(facade, "Lobby", "info");
    REQUIRE(facade.library_show().stacks()->stacks().size() == 2);
    REQUIRE(facade.library_show().stacks()->occupiedStacks().isEmpty());

    REQUIRE(facade.library_show().stacks()->stackTypeDefaults().value(QStringLiteral("song")).toString()
            == QStringLiteral("main"));

    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("bible"), lobby).isEmpty());
    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("image"), lobby).isEmpty());

    // Stacks are edited through the stack controller only: the settings map
    // neither shows them nor takes them.
    REQUIRE_FALSE(facade.getAppSettings().contains(QStringLiteral("stacks")));
    QVariantMap fields;
    fields.insert(QStringLiteral("stackTypeDefaults"),
                  QVariantMap{{QStringLiteral("image"), QStringLiteral("main")}});
    fields.insert(QStringLiteral("stacks"), QVariantList{});
    REQUIRE(facade.updateAppSettings(fields).isEmpty());
    REQUIRE(facade.library_show().stacks()->stacks().size() == 2);
    REQUIRE(facade.library_show().stacks()->stackTypeDefaults().value(QStringLiteral("image")).toString() == lobby);
    REQUIRE(facade.library_show().stacks()->stackTypeDefaults().value(QStringLiteral("bible")).toString() == lobby);
    REQUIRE(facade.library_show().stacks()->stackTypeDefaults().value(QStringLiteral("song")).toString()
            == QStringLiteral("main"));
}

TEST_CASE("SessionFacade typeDefaults notifies when a type is repointed", "[app][stacks][signals]")
{
    // The Settings dialog's checkmarks bind to typeDefaults. Repointing a type
    // leaves the stack list as it was, so stacksChanged alone cannot carry it.
    MemoryFacade facade;
    const auto lobby = new_stack(facade, "Lobby", "info");

    QSignalSpy defaults_changed(facade.library_show().stacks(),
                                &seventhslide::app::StackController::typeDefaultsChanged);
    QSignalSpy stacks_changed(facade.library_show().stacks(),
                              &seventhslide::app::StackController::stacksChanged);

    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("song"), lobby).isEmpty());
    REQUIRE(defaults_changed.count() == 1);
    REQUIRE(stacks_changed.count() == 0);
    REQUIRE(facade.library_show().stacks()->property("typeDefaults").toMap().value(QStringLiteral("song")).toString()
            == lobby);

    // Pointing a type where it already points changes nothing.
    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("song"), lobby).isEmpty());
    REQUIRE(defaults_changed.count() == 1);

    // A rename persists every stack setting but leaves the defaults alone.
    REQUIRE(facade.library_show().stacks()->renameStack(lobby, QStringLiteral("Foyer")).isEmpty());
    REQUIRE(defaults_changed.count() == 1);

    // Deleting the stack remaps its types, and that is a change too.
    REQUIRE(facade.library_show().stacks()->removeStack(lobby).isEmpty());
    REQUIRE(defaults_changed.count() == 2);
    REQUIRE(facade.library_show().stacks()->property("typeDefaults").toMap().value(QStringLiteral("song")).toString()
            == QStringLiteral("main"));
}

TEST_CASE("Deleting the live stack clears what the outputs show", "[app][stacks][present]")
{
    MemoryFacade facade;
    facade.set_outputs({make_main()});
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    seventhslide::render::ScenePresenter* presenter =
        host.hold_presenter(QStringLiteral("out-main"));

    const auto lobby = new_stack(facade, "Lobby", "info");
    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("song"), lobby).isEmpty());
    facade.library_show().live()->play_song(demo_song());
    QCoreApplication::processEvents();
    REQUIRE(presenter->current_frame() != nullptr);
    REQUIRE(presenter->current_frame()->mode == seventhslide::scene::SceneMode::Song);
    REQUIRE(facade.library_show().session().has_build());

    // The only stack with anything on it goes: the outputs show nothing, as
    // if it had been cleared, rather than keeping its last slide.
    REQUIRE(facade.library_show().stacks()->removeStack(lobby).isEmpty());
    QCoreApplication::processEvents();
    REQUIRE_FALSE(facade.library_show().session().has_build());
    REQUIRE(presenter->current_frame() != nullptr);
    CHECK(presenter->current_frame()->mode == seventhslide::scene::SceneMode::Empty);
    CHECK_FALSE(presenter->current_frame()->text.has_value());
}

TEST_CASE("SessionFacade playVideo loads mpv frames", "[app][mpv]")
{
    MediaFacade facade;
    copy_video("solid_3366cc_64x36.mp4", facade.media_root() / "videos" / "clip.mp4");
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    facade.set_outputs({make_main()});

    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("clip.mp4")));
    REQUIRE(facade.library_show().program()->videoMode());
    REQUIRE(facade.library_show().program()->mediaPlaying());

    // The centre of the contain-fitted clip turns from the black plate to the
    // clip's blue once mpv has decoded a frame.
    const auto centre_is_clip = [&] {
        const QImage preview = finish_preview(facade.library_show().outputPreviews()->prepare_output_preview(
            QStringLiteral("out-main"), QSize(160, 90)));
        if (preview.isNull()) {
            return false;
        }
        const QColor px = preview.pixelColor(80, 45);
        return px.blue() > 150 && px.red() < 100;
    };
    CHECK(QTest::qWaitFor(centre_is_clip, 2000));
}

TEST_CASE("Where videos wait for Play, one sent live shows its first picture until it is played",
          "[app][mpv]")
{
    const seventhslide::test::TempDir dir;
    {
        DiskFacade facade(dir.path);
        copy_video("solid_3366cc_64x36_20s.mp4", facade.media_root() / "videos" / "clip.mp4");
        auto& show = facade.library_show();
        REQUIRE(facade.updateAppSettings({{QStringLiteral("autoplayVideos"), false}}).isEmpty());

        REQUIRE(show.live()->playVideo(QStringLiteral("clip.mp4")));
        const auto key = seventhslide::scene::content_video_key(
            show.session().focused_stack().program.media_instance());
        REQUIRE(QTest::qWaitFor(
            [&] {
                return seventhslide::render::source_image(&show.playback()->content_frames(), key) != nullptr;
            },
            10000));
        CHECK_FALSE(show.program()->mediaPlaying());
        CHECK(show.program()->mediaPositionSec() == Catch::Approx(0.0).margin(0.05));

        REQUIRE(show.program()->mediaPlay());
        CHECK(QTest::qWaitFor([&] { return show.program()->mediaPositionSec() > 0.1; }, 10000));
    }
    // Kept with the library.
    DiskFacade again(dir.path);
    REQUIRE(again.library_show().live()->playVideo(QStringLiteral("clip.mp4")));
    CHECK_FALSE(again.library_show().program()->mediaPlaying());
}

TEST_CASE("Where videos wait for Play, one played to its end in Preview is taken back at its start",
          "[app][mpv][preview]")
{
    InOwnFolder<DiskFacade> facade;
    copy_video("solid_3366cc_64x36.mp4", facade.media_root() / "videos" / "clip.mp4");
    REQUIRE(facade.updateAppSettings({{QStringLiteral("autoplayVideos"), false}}).isEmpty());
    auto& show = facade.library_show();
    const auto main = QStringLiteral("main");
    REQUIRE(show.stacks()->setStackPreview(main, true).isEmpty());

    REQUIRE(show.live()->playVideo(QStringLiteral("clip.mp4")));
    REQUIRE(show.preview()->mediaPlay());
    const auto& cued = *show.session().runtime({"main", StackSide::Preview});
    REQUIRE(QTest::qWaitFor([&] { return cued.media_ended(); }, 10000));
    REQUIRE(show.stacks()->transition(main).isEmpty());
    CHECK_FALSE(show.program()->mediaPlaying());
    CHECK(show.program()->mediaPositionSec() == Catch::Approx(0.0).margin(0.05));

    REQUIRE(show.program()->mediaPlay());
    CHECK(QTest::qWaitFor([&] { return show.program()->mediaPositionSec() > 0.1; }, 10000));
}

TEST_CASE("The outputs are given each frame of a video as it comes, and the previews on the tick",
          "[app][mpv][present]")
{
    MediaFacade facade;
    for (const char* folder : {"videos", "theme_backgrounds"}) {
        copy_video("solid_3366cc_64x36_20s.mp4", facade.media_root() / folder / "clip.mp4");
    }
    const bool background = GENERATE(false, true);
    INFO((background ? "a theme's background video" : "a video"));
    auto main = make_main();
    if (background) {
        seventhslide::test::set_look(main,
                                     {{"background_type", "video"},
                                      {"background_video", "/static/theme_backgrounds/clip.mp4"}});
    }
    facade.set_outputs({main});
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    const QString main_id = QStringLiteral("out-main");
    auto* presenter = host.hold_presenter(main_id);
    auto* playback = facade.library_show().playback();
    if (background) {
        facade.library_show().live()->play_song(demo_song());
    } else {
        REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("clip.mp4"), /*loop=*/true));
    }
    REQUIRE(QTest::qWaitFor([&] {
        return background ? !background_picture(*playback, "clip.mp4").isNull()
                          : !playback->content_frames().empty()
                                && !playback->content_frames().begin()->second.image.isNull();
    }, 10000));

    // No tick from here on: the frames still reach the output.
    auto* tick = playback->findChild<QTimer*>(QString(), Qt::FindDirectChildrenOnly);
    REQUIRE(tick != nullptr);
    tick->setInterval(std::chrono::hours(1));
    QSignalSpy previews_told(playback, &seventhslide::app::PlaybackController::previewChanged);
    const auto revision = presenter->revision();
    CHECK(QTest::qWaitFor([&] { return presenter->revision() >= revision + 5; }, 10000));
    CHECK(previews_told.count() == 0);

    tick->setInterval(1);
    CHECK(QTest::qWaitFor([&] { return previews_told.count() > 0; }, 10000));
}

// A playing clip moves its clock every tick (about 30 a second). Only the
// position follows that; whether it plays and how long it is change rarely,
// and every binding on them (and the remote's session section) must not
// re-run 30 times a second.
TEST_CASE("Playback ticks move the position and leave the rest of the media state",
          "[app][mpv][signals]")
{
    MediaFacade facade;
    copy_video("solid_3366cc_64x36.mp4", facade.media_root() / "videos" / "clip.mp4");
    facade.set_outputs({make_main()});
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("clip.mp4"), /*loop=*/true));
    // Let it load: the length arrives once mpv has opened the file.
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().program()->mediaDurationSec() > 0.0; }, 5000));

    QSignalSpy states(facade.library_show().program(), &seventhslide::app::SideView::mediaStateChanged);
    QSignalSpy positions(facade.library_show().program(), &seventhslide::app::SideView::mediaPositionChanged);
    // Forty ticks, over a second: the state is told once or twice in them,
    // so one told every few ticks shows.
    CHECK(QTest::qWaitFor([&] { return positions.count() >= 40; }, 10000));
    INFO("states=" << states.count() << " positions=" << positions.count());
    CHECK(states.count() <= 3);
}

TEST_CASE("SessionFacade focus switch refreshes only the controller", "[app][signals][stacks]")
{
    MemoryFacade facade;
    const QString lobby = new_stack(facade, "Lobby", "info");
    const QString main_id = QStringLiteral("main");

    facade.library_show().live()->play_song(demo_song());
    facade.library_show().stacks()->armSendTo(lobby);
    // Other lines on it: the list starts over for them.
    auto other = demo_song();
    other.lyrics = "[V1]\nOther words\n";
    facade.library_show().live()->play_song(std::move(other));
    REQUIRE(facade.library_show().stacks()->occupiedStacks().size() == 2);
    REQUIRE(facade.library_show().stacks()->focusedStackId() == lobby);
    QCoreApplication::processEvents();

    QSignalSpy sessions(&facade.library_show(), &ShowConsole::sessionChanged);
    QSignalSpy focus_changes(&facade.library_show(), &ShowConsole::focusedStackChanged);
    QSignalSpy frames(&facade.library_show().engine(), &ShowEngine::framesChanged);
    QSignalSpy previews(&facade.library_show(), &ShowConsole::previewRevisionChanged);
    QSignalSpy occupied(facade.library_show().stacks(),
                        &seventhslide::app::StackController::occupiedStacksChanged);
    QSignalSpy output_resets(facade.library_show().outputs(), &QAbstractItemModel::modelReset);
    QSignalSpy line_resets(facade.library_show().program()->lines(), &QAbstractItemModel::modelReset);
    QSignalSpy service_updates(facade.library_show().rundown()->items(), &QAbstractItemModel::dataChanged);

    facade.library_show().stacks()->setFocusedStackId(main_id);
    QCoreApplication::processEvents();
    REQUIRE(facade.library_show().stacks()->focusedStackId() == main_id);
    REQUIRE(focus_changes.count() == 1);
    REQUIRE(sessions.count() == 0);
    REQUIRE(line_resets.count() == 1);
    REQUIRE(frames.count() == 0);
    REQUIRE(previews.count() == 0);
    REQUIRE(occupied.count() == 0);
    REQUIRE(output_resets.count() == 0);
    REQUIRE(service_updates.count() == 0);

    // Clicking the tab that is already focused does nothing.
    facade.library_show().stacks()->setFocusedStackId(main_id);
    facade.library_show().stacks()->setFocusedStackId(QStringLiteral("no-such-stack"));
    REQUIRE(focus_changes.count() == 1);
    REQUIRE(line_resets.count() == 1);
}

TEST_CASE("SessionFacade stack list and armed target notify only on change", "[app][signals][stacks]")
{
    MemoryFacade facade;
    const QString lobby = new_stack(facade, "Lobby", "info");

    QSignalSpy occupied(facade.library_show().stacks(),
                        &seventhslide::app::StackController::occupiedStacksChanged);
    QSignalSpy armed(facade.library_show().stacks(), &seventhslide::app::StackController::armedSendToChanged);
    QSignalSpy sessions(&facade.library_show(), &ShowConsole::sessionChanged);

    facade.library_show().live()->play_song(demo_song());
    REQUIRE(occupied.count() == 1);
    REQUIRE(facade.library_show().program()->nextSlide());
    REQUIRE(occupied.count() == 1);

    const auto sessions_before_arm = sessions.count();
    facade.library_show().stacks()->armSendTo(lobby);
    facade.library_show().stacks()->armSendTo(lobby);
    REQUIRE(armed.count() == 1);
    REQUIRE(sessions.count() == sessions_before_arm);

    REQUIRE(facade.library_show().stacks()->toggleStackBlank(QStringLiteral("main")));
    REQUIRE(occupied.count() == 2);
}

TEST_CASE("Blanking or freezing a stack keeps the line map's rows", "[app][signals][stacks]")
{
    MemoryFacade facade;
    facade.library_show().live()->play_song(demo_song());
    REQUIRE(facade.library_show().program()->lines()->rowCount() > 0);

    // A reset would scroll the controller's line list back to the top.
    QSignalSpy line_resets(facade.library_show().program()->lines(), &QAbstractItemModel::modelReset);

    REQUIRE(facade.library_show().stacks()->toggleStackBlank(QStringLiteral("main")));
    REQUIRE(facade.library_show().session().stack_is_blank("main"));
    REQUIRE(facade.library_show().stacks()->toggleStackFreeze(QStringLiteral("main")));
    REQUIRE(facade.library_show().session().stack_is_frozen("main"));
    REQUIRE(facade.library_show().stacks()->toggleStackBlank(QStringLiteral("main")));
    REQUIRE(facade.library_show().stacks()->toggleStackFreeze(QStringLiteral("main")));
    REQUIRE(line_resets.count() == 0);
}

TEST_CASE("SessionFacade resets the outputs model only when output rows change", "[app][signals]")
{
    MemoryFacade facade;

    QSignalSpy resets(facade.library_show().outputs(), &QAbstractItemModel::modelReset);
    QSignalSpy row_updates(facade.library_show().outputs(), &QAbstractItemModel::dataChanged);

    facade.library_show().live()->play_song(demo_song());
    facade.library_show().live()->play_song(demo_song());
    REQUIRE(resets.count() == 0);
    REQUIRE(row_updates.count() >= 2);

    REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Stream")).contains(QStringLiteral("name")));
    REQUIRE(resets.count() == 1);
    REQUIRE(facade.library_show().outputs()->rowCount() == 2);
}

TEST_CASE("Renaming an output keeps its Freeform slides and theme overrides", "[app][outputs][freeform]")
{
    MemoryFacade facade;
    const std::string output_id = facade.library_show().session().primary_output()->id;
    REQUIRE_FALSE(output_id.empty());

    // A per-song text theme for this output, stored before the rename.
    const auto theme_id = make_theme(*facade.library_show().themes(), QStringLiteral("song"),
                                     QStringLiteral("Wide gaps"), {{QStringLiteral("verse_gap"), 37}})
                              .toStdString();
    seventhslide::model::Song song{
        .title = "Hymn", .lyrics = "---[Verse:1]---\nPraise\n",
        .verse_order = "TH1 V1",
        .theme_map = chip_pack("TH1 V1", {{"TH1", {{"theme", theme_id}}}}, output_id)};
    const auto song_id = facade.song_repo()->insert(song);

    const auto freeform_id = add_library_freeform(facade, "Promo", 1);

    set_output(facade, QStringLiteral("Main"), {{QStringLiteral("name"), QStringLiteral("Stage")}});
    REQUIRE(facade.library_show().session().primary_output()->id == output_id);

    SECTION("the Freeform still paints on the renamed output")
    {
        REQUIRE(facade.library_show().live()->playFreeform(freeform_id));
        const auto frame = facade.library_show().session().scene_frame(output_id);
        REQUIRE(frame.has_value());
        REQUIRE(frame->output_name == "Stage");
        REQUIRE_FALSE(frame->objects.empty());
    }
    SECTION("the song's theme override still applies")
    {
        REQUIRE(facade.library_show().live()->playSong(static_cast<qint64>(song_id)));
        REQUIRE(facade.library_show().session().focused_stack().program.last_build().outputs.front().theme_for_slide(0).behavior.verse_gap
                == 37);
    }
}

TEST_CASE("Playing a library song keeps the open service's name", "[app][service]")
{
    MemoryFacade facade;

    const auto service_id = facade.service_repo()->create_service("Sunday AM");
    REQUIRE(facade.library_show().rundown()->openService(static_cast<qint64>(service_id)));
    REQUIRE(facade.library_show().rundown()->name() == QStringLiteral("Sunday AM"));

    const auto song_id = insert_song(facade, "Hymn", "---[Verse:1]---\nPraise\n");
    REQUIRE(facade.library_show().live()->playSong(static_cast<qint64>(song_id)));

    REQUIRE(facade.library_show().rundown()->serviceId() == static_cast<qint64>(service_id));
    REQUIRE(facade.library_show().rundown()->name() == QStringLiteral("Sunday AM"));
}

namespace {

/// A facade on a fresh library whose media folder holds real audio files,
/// with a second stack, "Audio", that audio plays on by default.
struct AudioFacade {
    seventhslide::test::TempDir dir;
    DiskFacade facade{dir.path};
    QString audio_stack;

    AudioFacade()
    {
        for (const char* name : {"bed.wav", "lobby.wav", "prelude.wav"}) {
            add_tone(name, 1.0);
        }
        audio_stack = new_stack(facade, "Audio", "layers");
        REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("audio"), audio_stack).isEmpty());
    }

    /// Add an audio file of ``seconds`` to the library, titled with its name.
    void add_tone(const char* name, double seconds)
    {
        seventhslide::test::write_tone_wav(facade.media_root() / "audio" / name, seconds);
        facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Audio, name, name);
        facade.refresh_library();
    }

    /// Add 8 s videos with a sound track to the library, titled with their names.
    void add_videos(std::initializer_list<const char*> names)
    {
        for (const char* name : names) {
            copy_video("tone_3366cc_64x36_8s.mp4", facade.media_root() / "videos" / name);
            facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Video, name, name);
        }
        facade.refresh_library();
    }

    [[nodiscard]] const seventhslide::session::StackRuntime& stack(const QString& id,
                                                                   StackSide side = StackSide::Program)
    {
        const auto* st = facade.library_show().session().runtime({id.toStdString(), side});
        REQUIRE(st != nullptr);
        return *st;
    }

    /// How loud the mixer's strip ``id`` is, in dB: a stack's or a cue's, or an
    /// output's when ``kind`` says so. One the mixer does not have is silent.
    [[nodiscard]] float level(const std::string& id, StripKind kind = StripKind::Stack)
    {
        return facade.library_show().mixer()->mixer().meter(kind, id).level_db[0];
    }

    /// The outputs' picture of the video on stack ``id``; null until there is one.
    [[nodiscard]] const QImage* picture_of(const QString& id)
    {
        const auto key = seventhslide::scene::content_video_key(stack(id).media_instance());
        return seventhslide::render::source_image(&facade.library_show().playback()->content_frames(), key);
    }
};

/// Give each of ``output``'s themes of ``kind`` one transition, ``change``, on
/// ``context``.
void set_theme_transition(SessionFacade& facade,
                          const QString& output,
                          const QString& kind,
                          const QString& context,
                          const QVariantMap& change)
{
    for (const auto& entry : facade.library_show().themes()->list(output_id(facade, output), kind)) {
        change_style(facade, output, kind, entry.toMap().value(QStringLiteral("id")).toString(),
                     {{QStringLiteral("transitions"), QVariantMap{{context, change}}}});
    }
}

/// Output ``output``'s own audio fades (its General page's).
void set_output_fades(SessionFacade& facade,
                      const QString& output,
                      int in_ms,
                      int out_ms,
                      int overlap_ms = 0,
                      bool on_play_pause = false)
{
    const QVariantMap fades{{QStringLiteral("fade_in_ms"), in_ms},
                            {QStringLiteral("fade_out_ms"), out_ms},
                            {QStringLiteral("overlap_ms"), overlap_ms},
                            {QStringLiteral("on_play_pause"), on_play_pause}};
    set_output(facade, output, {{QStringLiteral("audioFades"), fades}});
}

/// A second output, named ``name``, showing every stack.
QString add_output(SessionFacade& facade, const QString& name)
{
    const auto made = facade.library_show().outputSettings()->createOutput(name);
    REQUIRE(made.value(QStringLiteral("error")).toString().isEmpty());
    return made.value(QStringLiteral("name")).toString();
}

/// Whether output ``output_id`` has had any sound since ``reset``, for as long
/// as this lives.
class OutputListener : public seventhslide::audio::OutputAudioSink {
public:
    OutputListener(seventhslide::audio::Mixer& mixer, const std::string& output_id)
        : mixer_(mixer)
    {
        mixer_.add_sink(output_id, this);
    }
    ~OutputListener() override { mixer_.remove_sink(this); }

    // On the mixer's thread.
    void push(const float* frames, std::size_t count) override
    {
        if (std::any_of(frames, frames + count * seventhslide::audio::k_channels,
                        [](float v) { return v != 0.0f; })) {
            heard_ = true;
        }
        ++blocks_;
    }
    [[nodiscard]] bool heard() const { return heard_; }
    void reset() { heard_ = false; }
    /// Wait until the output has been mixed ``blocks`` (10 ms) more times.
    /// On a busy computer that can take longer than their own time, and
    /// blocks that were late come all at once: 5 s is for one that is stuck.
    [[nodiscard]] bool wait_for_blocks(std::uint64_t blocks) const
    {
        const auto until = blocks_.load() + blocks;
        return QTest::qWaitFor([&] { return blocks_.load() >= until; }, 5000);
    }

private:
    seventhslide::audio::Mixer& mixer_;
    std::atomic<bool> heard_{false};
    std::atomic<std::uint64_t> blocks_{0};
};

}  // namespace

TEST_CASE("An output leaving audio or video out hears neither from that source",
          "[app][audio][mpv]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 8.0);
    t.add_videos({"clip.mp4"});

    const auto output = facade.library_show().session().outputs().front();
    OutputListener listener(facade.library_show().mixer()->mixer(), output.id);
    const auto leave_out = [&](const QString& type) {
        const QVariantList types = type.isEmpty() ? QVariantList{} : QVariantList{type};
        set_output(facade, QString::fromStdString(output.name),
                   {{QStringLiteral("disabledContentTypes"), types}});
        // The sources are routed anew from the next block; what was cleared
        // just before fades out in that one. Both are past once the second
        // is mixed.
        REQUIRE(listener.wait_for_blocks(2));
        listener.reset();
    };
    const auto stack_loud = [&](const QString& stack) {
        return QTest::qWaitFor([&] { return t.level(stack.toStdString()) > -60.0f; }, 5000);
    };
    const auto now_heard = [&] { return QTest::qWaitFor([&] { return listener.heard(); }, 5000); };

    // Audio left out: its stack plays it, the output has none of it, and it
    // comes in while playing once it is not left out.
    leave_out(QStringLiteral("audio"));
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    REQUIRE(stack_loud(t.audio_stack));
    REQUIRE(listener.wait_for_blocks(15));
    CHECK_FALSE(listener.heard());
    leave_out({});
    CHECK(now_heard());
    facade.library_show().stacks()->clearAllStacks();

    // The same for a video's sound, and leaving out the other type is no matter.
    leave_out(QStringLiteral("video"));
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("clip.mp4")));
    REQUIRE(stack_loud(QStringLiteral("main")));
    REQUIRE(listener.wait_for_blocks(15));
    CHECK_FALSE(listener.heard());
    leave_out(QStringLiteral("audio"));
    CHECK(now_heard());
}

TEST_CASE("An output with every stack off carries no sound", "[app][audio][mpv]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 8.0);
    const auto output = facade.library_show().session().outputs().front();
    const OutputListener listener(facade.library_show().mixer()->mixer(), output.id);
    const auto turn_off = [&](const QStringList& stacks) {
        set_output(facade, QString::fromStdString(output.name), {{QStringLiteral("disabledStackIds"), stacks}});
    };

    QStringList all;
    for (const auto& stack : facade.library_show().session().stack_defs()) {
        all.append(QString::fromStdString(stack.id));
    }
    turn_off(all);
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    REQUIRE(QTest::qWaitFor([&] { return t.level(t.audio_stack.toStdString()) > -60.0f; }, 5000));
    REQUIRE(listener.wait_for_blocks(15));
    CHECK_FALSE(listener.heard());
    // Its strip is still there, silent.
    CHECK(seventhslide::test::row_with(*facade.library_show().mixer()->outputs(),
                                       seventhslide::app::MixerChannelModel::ChannelIdRole,
                                       QString::fromStdString(output.id))
              .isValid());
    turn_off({});
    CHECK(QTest::qWaitFor([&] { return listener.heard(); }, 5000));
}

TEST_CASE("Audio plays on its own stack and player beside a video", "[app][audio][mpv]")
{
    AudioFacade t;
    auto& facade = t.facade;

    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("bed.wav")));
    REQUIRE(t.stack(t.audio_stack).audio_mode_active());
    REQUIRE(facade.library_show().playback()->audio_player_count() == 1);
    // Played from the library, it still names itself as what is live.
    REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("bed.wav"));

    // A video on Main plays alongside: the audio keeps its stack and player.
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("clip.mp4")));
    REQUIRE(t.stack(QStringLiteral("main")).video_mode_active());
    REQUIRE(t.stack(t.audio_stack).audio_mode_active());
    REQUIRE(facade.library_show().playback()->audio_player_count() == 1);

    // The focused stack's transport: audio has one, but no picture.
    facade.library_show().stacks()->setFocusedStackId(t.audio_stack);
    REQUIRE(facade.library_show().program()->mediaTransport());
    REQUIRE_FALSE(facade.library_show().program()->videoMode());

    // A second audio stack gets a second player.
    const auto lobby = new_stack(facade, "Lobby", "info");
    facade.library_show().stacks()->armSendTo(lobby);
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("lobby.wav")));
    REQUIRE(t.stack(lobby).audio_mode_active());
    REQUIRE(facade.library_show().playback()->audio_player_count() == 2);

    // Clearing a stack releases its player; the other keeps playing.
    REQUIRE(facade.library_show().stacks()->clearStack(lobby).isEmpty());
    REQUIRE(facade.library_show().playback()->audio_player_count() == 1);
    REQUIRE(t.stack(t.audio_stack).audio_mode_active());

    // A song sent to the audio stack replaces the audio and its player goes.
    facade.library_show().stacks()->armSendTo(t.audio_stack);
    facade.library_show().live()->play_song(demo_song());
    REQUIRE(t.stack(t.audio_stack).content_kind() == seventhslide::model::ContentKind::Song);
    REQUIRE(facade.library_show().playback()->audio_player_count() == 0);
}

TEST_CASE("Audio played again announces its length once its file opens", "[app][audio][signals]")
{
    AudioFacade t;
    auto& facade = t.facade;
    // Long enough that it does not end while the test waits: its end
    // announces the media state as well, and would hide a length not
    // announced.
    t.add_tone("hymn.wav", 10.0);
    facade.library_show().stacks()->setFocusedStackId(t.audio_stack);
    // What the seek bar reads each time it hears the media state change.
    double announced = 0.0;
    QObject::connect(facade.library_show().program(), &seventhslide::app::SideView::mediaStateChanged,
                     [&] { announced = facade.library_show().program()->mediaDurationSec(); });

    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("hymn.wav")));
    REQUIRE(QTest::qWaitFor([&] { return announced > 5.0; }, 5000));

    // Played again and again, quickly: each time a new player, whose length
    // is not known as the change is announced. Its file opens before the
    // next tick (none runs while this thread sleeps), and the length, the
    // same as the last play's, still reaches the seek bar.
    for (int i = 0; i < 3; ++i) {
        REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("hymn.wav")));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        REQUIRE(facade.library_show().program()->mediaDurationSec() == Catch::Approx(10.0).margin(0.1));
        REQUIRE(QTest::qWaitFor([&] { return announced > 5.0; }, 3000));
        REQUIRE(announced == Catch::Approx(10.0).margin(0.1));
        REQUIRE(facade.library_show().program()->mediaPlaying());
    }
}

TEST_CASE("Seeking audio moves only the clock", "[app][audio][signals]")
{
    AudioFacade t;
    auto& facade = t.facade;
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("bed.wav")));
    facade.library_show().stacks()->setFocusedStackId(t.audio_stack);
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().program()->mediaDurationSec() > 0.5; }, 5000));

    // Audio has no picture: a scrub repaints nothing and reloads no preview.
    QSignalSpy previews(facade.library_show().playback(), &seventhslide::app::PlaybackController::previewChanged);
    QSignalSpy repaints(facade.library_show().playback(), &seventhslide::app::PlaybackController::repaintRequested);
    QSignalSpy positions(facade.library_show().program(), &seventhslide::app::SideView::mediaPositionChanged);
    REQUIRE(facade.library_show().program()->mediaSeek(0.5));
    CHECK(previews.count() == 0);
    CHECK(repaints.count() == 0);
    CHECK(positions.count() >= 1);
    CHECK(facade.library_show().program()->mediaPositionSec() == Catch::Approx(0.5).margin(0.05));
}

TEST_CASE("Audio sought back from its end stays paused, and plays on from there",
          "[app][audio]")
{
    AudioFacade t;
    auto& facade = t.facade;
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("bed.wav")));
    facade.library_show().stacks()->setFocusedStackId(t.audio_stack);
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().program()->mediaPositionSec() > 0.9; }, 5000));
    REQUIRE(QTest::qWaitFor([&] { return !facade.library_show().program()->mediaPlaying(); }, 5000));

    // The transport shows Play at the end; a seek leaves it showing the truth.
    REQUIRE(facade.library_show().program()->mediaSeek(0.3));
    REQUIRE_FALSE(facade.library_show().program()->mediaPlaying());
    QTest::qWait(300);
    REQUIRE(facade.library_show().program()->mediaPositionSec() == Catch::Approx(0.3).margin(0.02));

    // Played, the clock the seek bar hears moves on from there.
    double heard = 0.0;
    QObject::connect(facade.library_show().program(), &seventhslide::app::SideView::mediaPositionChanged,
                     [&] { heard = facade.library_show().program()->mediaPositionSec(); });
    REQUIRE(facade.library_show().program()->mediaPlay());
    REQUIRE(QTest::qWaitFor([&] { return heard > 0.4; }, 5000));
}

TEST_CASE("Play after audio reached its end starts it over", "[app][audio]")
{
    AudioFacade t;
    auto& facade = t.facade;
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("bed.wav")));
    facade.library_show().stacks()->setFocusedStackId(t.audio_stack);
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().program()->mediaPositionSec() > 0.9; }, 5000));
    REQUIRE(QTest::qWaitFor([&] { return !facade.library_show().program()->mediaPlaying(); }, 5000));

    // The button shows Play at the end, and pressing it plays from the start.
    REQUIRE(facade.library_show().program()->mediaPlay());
    REQUIRE(facade.library_show().program()->mediaPlaying());
    REQUIRE(facade.library_show().program()->mediaPositionSec() < 0.5);
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().program()->mediaPositionSec() > 0.1; }, 5000));
    REQUIRE(facade.library_show().program()->mediaPlaying());
}

TEST_CASE("An item's actions pause, move and play the sound and the video on other stacks",
          "[app][audio][mpv][actions]")
{
    using seventhslide::model::MediaAction;
    using seventhslide::model::MediaWork;
    using seventhslide::model::PlayAction;
    AudioFacade t;
    t.add_tone("long.wav", 60.0);
    t.add_videos({"clip.mp4"});
    auto& show = t.facade.library_show();
    const auto lower = new_stack(t.facade, "Lower", "info");
    REQUIRE(t.facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(show.rundown()->addDivider(QStringLiteral("Cues")));
    REQUIRE(add_audio(*show.rundown(), QStringLiteral("long.wav")));
    const auto id = [&show](std::size_t row) { return *show.session().service_items()[row].item_id; };
    const auto used = [&](std::vector<seventhslide::model::Action> actions) {
        REQUIRE(show.rundown()->set_item_actions(id(0), actions).isEmpty());
        REQUIRE(show.live()->selectServiceItem(0));
    };
    const auto sound = t.audio_stack.toStdString();
    const auto& heard = t.stack(t.audio_stack);

    // Put on by one action and moved by the next, before its file is open.
    used({PlayAction{id(1)}, MediaAction{MediaWork::Seek, sound, 20}});
    REQUIRE(QTest::qWaitFor([&] { return heard.media_position_sec() > 20.05; }, 5000));
    CHECK(heard.is_playing());
    used({MediaAction{MediaWork::Pause, sound}, MediaAction{MediaWork::Skip, sound, 10}});
    CHECK_FALSE(heard.is_playing());
    const double at = heard.media_position_sec();
    CHECK(at > 30.0);
    used({MediaAction{MediaWork::Play, sound}});
    REQUIRE(QTest::qWaitFor([&] { return heard.media_position_sec() > at + 0.1; }, 5000));

    // A video held paused is given the picture where it is moved to.
    REQUIRE(show.live()->playVideo(QStringLiteral("clip.mp4"), false, true, lower));
    const auto& seen = t.stack(lower);
    REQUIRE(QTest::qWaitFor([&] { return seen.media_position_sec() > 0.2; }, 5000));
    used({MediaAction{MediaWork::Pause, lower.toStdString()}, MediaAction{MediaWork::Seek, lower.toStdString(), 5}});
    REQUIRE(QTest::qWaitFor([&] {
        const auto& pictures = show.playback()->content_frames();
        const auto found = pictures.find(seventhslide::scene::content_video_key(seen.media_instance()));
        return found != pictures.end() && found->second.clock && found->second.clock->position_sec > 4.9;
    }, 5000));
    CHECK_FALSE(seen.is_playing());
}

TEST_CASE("A sound played to its end on a Program is media.ended, once, naming its stack", "[app][audio]")
{
    using seventhslide::app::SessionRemoteBridge;
    using seventhslide::app::ShowEventFeed;
    AudioFacade t;
    const SessionRemoteBridge bridge(t.facade);
    std::vector<nlohmann::json> ended;
    // Kept, and checked after the wait: a failed check thrown inside a slot
    // would unwind through Qt's event loop.
    ShowEventFeed feed(t.facade, bridge,
                       {.wants = [](seventhslide::remote::Event event) {
                            return event == seventhslide::remote::Event::MediaEnded;
                        },
                        .raise = [&](seventhslide::remote::Event, const nlohmann::json& data) {
                            ended.push_back(data);
                        }});

    REQUIRE(t.facade.library_show().live()->playAudio(QStringLiteral("bed.wav")));
    REQUIRE(QTest::qWaitFor([&] { return !ended.empty(); }, 5000));
    // Stopped at its end, it is not told again.
    REQUIRE(QTest::qWaitFor([&] { return !t.stack(t.audio_stack).is_playing(); }, 5000));
    REQUIRE(ended.size() == 1);
    CHECK(ended.front().at("stack") == t.audio_stack.toStdString());
    CHECK(ended.front().at("content") == "audio");
    // Played from the library, not from a rundown row.
    CHECK(ended.front().at("item").is_null());
}

TEST_CASE("A video's sound plays through the Audio Mixer on its stack's strip",
          "[app][audio][mpv]")
{
    AudioFacade t;
    auto& facade = t.facade;
    // A clip with a 440 Hz sound track, at -18 dBFS.
    copy_video("tone_3366cc_64x36_8s.mp4", facade.media_root() / "videos" / "talk.mp4");

    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("talk.mp4")));
    REQUIRE(t.stack(QStringLiteral("main")).video_mode_active());
    // mpv draws the picture; the sound reaches Main's strip and the outputs.
    REQUIRE(QTest::qWaitFor([&] { return t.level("main") > -30.0f; }, 5000));
    const auto output_id = facade.library_show().session().outputs().front().id;
    REQUIRE(t.level(output_id, StripKind::Output) > -30.0f);

    // Paused, the sound stops with the picture.
    facade.library_show().stacks()->setFocusedStackId(QStringLiteral("main"));
    REQUIRE(facade.library_show().program()->mediaPause());
    REQUIRE(QTest::qWaitFor([&] { return t.level("main") < -60.0f; }, 5000));

    // Played again and then cleared: the sound leaves the mixer with it.
    REQUIRE(facade.library_show().program()->mediaPlay());
    REQUIRE(QTest::qWaitFor([&] { return t.level("main") > -30.0f; }, 5000));
    REQUIRE(facade.library_show().stacks()->clearStack(QStringLiteral("main")).isEmpty());
    REQUIRE(QTest::qWaitFor([&] { return t.level("main") < -60.0f; }, 5000));
}

TEST_CASE("A playing item told to loop, or whose file is gone, plays on from where it is, or stops",
          "[app][audio][mpv]")
{
    AudioFacade t;
    auto& facade = t.facade;
    auto* rundown = facade.library_show().rundown();
    auto& session = facade.library_show().session();
    auto* playback = facade.library_show().playback();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    const bool video = GENERATE(false, true);
    INFO((video ? "a video" : "an audio item"));
    if (video) {
        t.add_videos({"talk.mp4"});
        REQUIRE(add_video(*rundown, QStringLiteral("talk.mp4")));
    } else {
        t.add_tone("long.wav", 8.0);
        REQUIRE(add_audio(*rundown, QStringLiteral("long.wav")));
    }
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    const auto& stack = t.stack(video ? QStringLiteral("main") : t.audio_stack);
    auto* player = stack.media_player();
    REQUIRE(player != nullptr);
    REQUIRE_FALSE(player->loop());
    const auto pictured = [&] {
        return std::ranges::any_of(playback->content_frames(),
                                   [](const auto& shown) { return !shown.second.image.isNull(); });
    };
    REQUIRE(QTest::qWaitFor([&] { return player->position_sec() > 1.0 && pictured() == video; }, 10000));

    const auto& item = session.service_items().front();
    auto data = item.data;
    data["loop"] = true;
    session.patch_service_item_data(*item.item_id, data);
    session.refresh_service_item(*item.item_id);
    const double at = player->position_sec();
    playback->sync_backends();
    CHECK(player->position_sec() > at - 0.5);
    CHECK(stack.media_player() == player);
    CHECK(player->loop());
    CHECK(player->is_playing());
    CHECK(pictured() == video);
    CHECK(QTest::qWaitFor([&] { return player->position_sec() > at + 0.1; }, 10000));

    // Its file is not in the media folder any more.
    facade.set_media_root(t.dir.path / "elsewhere");
    playback->sync_backends();
    CHECK_FALSE(player->has_media());
    CHECK_FALSE(pictured());
}

TEST_CASE("Audio service items keep playing their files through renames", "[app][audio]")
{
    AudioFacade t;
    auto& facade = t.facade;
    auto& media = *facade.media();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);

    REQUIRE(add_audio(*facade.library_show().rundown(), QStringLiteral("bed.wav")));
    const auto folder = media.library(MediaKindQml::Audio)->createFolder(QStringLiteral("Preludes"));
    REQUIRE(folder >= 0);
    REQUIRE(media.library(MediaKindQml::Audio)->moveItems({QStringLiteral("lobby.wav"), QStringLiteral("prelude.wav")}, folder)
                .isEmpty());
    // A folder adds one item per file, in the folder's order.
    REQUIRE(add_audio_folder(*facade.library_show().rundown(), folder));
    const auto& items = facade.library_show().session().service_items();
    REQUIRE(items.size() == 3);
    for (const auto& item : items) {
        REQUIRE(item.kind() == seventhslide::model::ContentKind::Audio);
    }
    REQUIRE(items[1].data.value("filename", "") == "lobby.wav");
    REQUIRE(items[2].data.value("filename", "") == "prelude.wav");

    // Renaming a file the service plays retitles it in the library; the file
    // and the item playing it are untouched.
    REQUIRE(media.renameMediaFile(MediaKindQml::Audio, QStringLiteral("bed.wav"),
                                  QStringLiteral("Gathering"))
                .isEmpty());
    REQUIRE(facade.library_show().session().service_items()[0].data.value("filename", "") == "bed.wav");
    REQUIRE(facade.library_show().session().service_items()[0].title() == "bed.wav");
    // An item added now is titled by the new title.
    REQUIRE(add_audio(*facade.library_show().rundown(), QStringLiteral("bed.wav")));
    REQUIRE(facade.library_show().session().service_items().back().title() == "Gathering.wav");

    // A file or folder in use is hidden when deleted, its files kept.
    REQUIRE(media.library(MediaKindQml::Audio)->deleteItems({QStringLiteral("bed.wav")}, {}).isEmpty());
    REQUIRE(std::filesystem::exists(facade.media_root() / "audio" / "bed.wav"));
    REQUIRE(media.library(MediaKindQml::Audio)->deleteItems({}, {folder}).isEmpty());
    REQUIRE(std::filesystem::exists(facade.media_root() / "audio" / "prelude.wav"));

    // Selecting the item plays it on the audio stack.
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    const auto& stack = t.stack(t.audio_stack);
    REQUIRE(stack.audio_mode_active());
    REQUIRE(stack.playback().filename == "bed.wav");
}

namespace {

/// What Main shows on a host set only now, before any tick. The host is gone
/// from ``facade`` after.
[[nodiscard]] QImage first_picture(SessionFacade& facade)
{
    const auto main = QStringLiteral("out-main");
    seventhslide::render::OutputWindowHost host;
    auto* output = host.hold_presenter(main);
    facade.set_output_host(&host);
    host.present(main, std::make_shared<const seventhslide::scene::SceneFrame>(
                           facade.library_show().session().scene_frame("out-main").value()));
    output->settle();
    return output->surface(QSize(160, 90), Qt::black);
}

}  // namespace

TEST_CASE("A theme's background video plays from the frames the outputs are given", "[app][video]")
{
    // Found in the one composition a change makes for the outputs (none is
    // composed only to look for it), and let go when the stage is cleared.
    InOwnFolder<DiskFacade> facade;
    copy_video("solid_3366cc_64x36_20s.mp4", facade.media_root() / "theme_backgrounds" / "loop.mp4");
    auto main = make_main();
    seventhslide::test::set_look(main, {{"background_type", "video"},
                                        {"background_video", "/static/theme_backgrounds/loop.mp4"}});
    facade.set_outputs({main});

    const auto playing = [&] {
        const auto* player = facade.library_show().playback()->background_player(background_key("loop.mp4"));
        return player != nullptr && player->has_media();
    };
    // Videos sent live waiting for Play leave it moving.
    REQUIRE(facade.updateAppSettings({{QStringLiteral("autoplayVideos"), false}}).isEmpty());
    facade.library_show().live()->play_song(demo_song());
    REQUIRE(QTest::qWaitFor(playing, 5000));
    REQUIRE(QTest::qWaitFor([&] { return !background_picture(*facade.library_show().playback(), "loop.mp4").isNull(); }));

    // An output shown from now on has its picture before the next tick.
    CHECK(first_picture(facade).pixelColor(2, 2).blue() > 150);

    // A blank that takes it leaves it playing unseen, so it comes back where
    // it would have been.
    REQUIRE(facade.updateAppSettings({{QStringLiteral("blankBackgrounds"), true}}).isEmpty());
    auto& session = facade.library_show().session();
    const auto background = [&] { return session.scene_frame("out-main")->background; };
    REQUIRE(background().type == seventhslide::layout::BackgroundType::Video);
    facade.library_show().live()->toggleGlobalBlank();
    REQUIRE(background().type == seventhslide::layout::BackgroundType::Transparent);
    const auto position = [&] {
        return playing() ? facade.library_show().playback()->background_player(background_key("loop.mp4"))->position_sec() : -1.0;
    };
    const double at = position();
    CHECK(QTest::qWaitFor([&] { return position() > at; }, 5000));
    REQUIRE(at >= 0.0);

    // The setting applies to the blank that is up.
    REQUIRE(facade.updateAppSettings({{QStringLiteral("blankBackgrounds"), false}}).isEmpty());
    CHECK(background().type == seventhslide::layout::BackgroundType::Video);
    CHECK_FALSE(facade.getAppSettings().value(QStringLiteral("blankBackgrounds")).toBool());

    facade.library_show().stacks()->clearAllStacks();
    REQUIRE(QTest::qWaitFor([&] { return !playing(); }, 5000));
    // Its last picture goes with it.
    CHECK(facade.library_show().playback()->background_frames().empty());
}

TEST_CASE("An output an action freezes holds the video its item replaces", "[app][video][actions]")
{
    using seventhslide::model::Display;
    using seventhslide::model::DisplayAction;
    InOwnFolder<DiskFacade> facade;
    copy_video("solid_3366cc_64x36_20s.mp4", facade.media_root() / "videos" / "blue.mp4");
    save_picture(facade.media_root() / "images" / "red.png", {64, 36}, Qt::red);
    facade.media()->refresh();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    auto& show = facade.library_show();
    REQUIRE(add_image(*show.rundown(), QStringLiteral("red.png")));
    REQUIRE(show.rundown()
                ->set_item_actions(*show.session().service_items().front().item_id,
                                   {DisplayAction{.what = Display::Freeze}})
                .isEmpty());
    seventhslide::render::OutputWindowHost host;
    auto* output = host.hold_presenter(seventhslide::test::first_output_id(facade));
    facade.set_output_host(&host);
    const auto shown = [&] { return centre(output->surface(QSize(160, 90), Qt::black)); };
    REQUIRE(show.live()->playVideo(QStringLiteral("blue.mp4")));
    REQUIRE(QTest::qWaitFor([&] {
        output->settle();
        return shown().blue() > 150;
    }, 5000));

    REQUIRE(show.live()->selectServiceItem(0));
    REQUIRE(QTest::qWaitFor([&] { return output->current_frame()->is_frozen; }, 5000));
    CHECK(shown().blue() > 150);
    // And once the blue video has gone.
    REQUIRE(QTest::qWaitFor([&] { return show.playback()->content_frames().empty(); }, 5000));
    CHECK(shown().blue() > 150);

    REQUIRE(show.live()->toggleOutputFreeze(QString::fromStdString(show.session().outputs().front().id)));
    CHECK(QTest::qWaitFor([&] {
        output->settle();
        return shown().red() > 150;
    }, 5000));
}

TEST_CASE("An output keeps its background video's picture for the change from it", "[app][video]")
{
    // Or for the one it thaws with, when it is frozen as its theme changes.
    const bool freeze = GENERATE(false, true);
    CAPTURE(freeze);
    InOwnFolder<DiskFacade> facade;
    copy_video("solid_3366cc_64x36_20s.mp4", facade.media_root() / "theme_backgrounds" / "loop.mp4");
    auto main = make_main();
    seventhslide::test::set_look(main, {{"background_type", "video"},
                                        {"background_video", "/static/theme_backgrounds/loop.mp4"},
                                        {"bg_enable_fade", true},
                                        {"bg_fade_duration", 5000}});
    facade.set_outputs({main});
    seventhslide::render::OutputWindowHost host;
    const auto main_id = QStringLiteral("out-main");
    auto* output = host.hold_presenter(main_id);
    facade.set_output_host(&host);
    auto* playback = facade.library_show().playback();
    const auto corner = [&] {
        return output->surface(QSize(160, 90), Qt::black).pixelColor(2, 2);
    };

    facade.library_show().live()->play_song(demo_song());
    REQUIRE(QTest::qWaitFor([&] {
        output->settle();
        return corner().blue() > 150;
    }, 5000));

    // Its theme changes to a plain color: the video stops, once it is thawed.
    const auto frozen = [&] { return output->current_frame()->is_frozen; };
    if (freeze) {
        REQUIRE(facade.library_show().live()->toggleOutputFreeze(main_id));
        REQUIRE(QTest::qWaitFor(frozen, 5000));
    }
    seventhslide::test::set_look(main, {{"background_type", "color"},
                                        {"background_color", "#aa0000"}});
    facade.set_outputs({main});
    if (freeze) {
        REQUIRE(facade.library_show().session().scene_frame("out-main")->background.type
                == seventhslide::layout::BackgroundType::Video);
        REQUIRE(facade.library_show().live()->toggleOutputFreeze(main_id));
        REQUIRE(QTest::qWaitFor([&] { return !frozen(); }, 5000));
    }
    REQUIRE(QTest::qWaitFor([&] {
        return output->current_frame()->background.type
               == seventhslide::layout::BackgroundType::Color;
    }, 5000));
    REQUIRE(playback->background_frames().empty());

    // The outputs are given their pictures again: at the start of its change
    // it still shows the video.
    playback->sync_backends();
    output->set_fade_progress_for_test(0.0);
    CHECK(corner().blue() > 150);

    output->set_fade_progress_for_test(1.0);
    CHECK(corner().red() > 150);
    CHECK(corner().blue() < 50);
}

TEST_CASE("Two outputs each play their own background video", "[app][video][mpv]")
{
    InOwnFolder<DiskFacade> facade;
    const auto folder = facade.media_root() / "theme_backgrounds";
    copy_video("solid_3366cc_64x36_20s.mp4", folder / "blue.mp4");
    copy_video("red_then_blue_64x36_2s.mp4", folder / "red.mp4");
    auto main = make_main();
    OutputConfig wide{.id = "out-wide", .name = "Wide"};
    const auto show_video = [](OutputConfig& output, const char* file) {
        seventhslide::test::set_look(
            output, {{"background_type", "video"},
                     {"background_video", std::string("/static/theme_backgrounds/") + file}});
    };
    show_video(main, "blue.mp4");
    show_video(wide, "red.mp4");
    facade.set_outputs({main, wide});
    seventhslide::render::OutputWindowHost host;
    auto* on_main = host.hold_presenter(QStringLiteral("out-main"));
    auto* on_wide = host.hold_presenter(QStringLiteral("out-wide"));
    facade.set_output_host(&host);
    const auto corner = [](seventhslide::render::ScenePresenter* output) {
        return output->surface(QSize(160, 90), Qt::black).pixelColor(2, 2);
    };
    const auto is_red = [](const QColor& c) { return c.red() > 200 && c.blue() < 30; };
    const auto is_blue = [](const QColor& c) { return c.red() < 100 && c.blue() > 150; };
    // Long waits, for a slow machine.
    constexpr int k_wait_ms = 30000;

    facade.library_show().live()->play_song(demo_song());
    // The second video is red for its first half.
    CHECK(QTest::qWaitFor([&] { return is_blue(corner(on_main)) && is_red(corner(on_wide)); },
                          k_wait_ms));

    // So do the pictures of them the remote is given.
    const auto still = [&](const char* id) {
        return seventhslide::app::finish_preview(
                   facade.library_show().outputPreviews()->prepare_output_preview(
                       QString::fromLatin1(id), QSize(160, 90)))
            .pixelColor(2, 2);
    };
    CHECK(QTest::qWaitFor([&] { return is_blue(still("out-main")) && is_red(still("out-wide")); },
                          k_wait_ms));

    // A cut to a video not playing yet shows the last picture until its first.
    copy_video("red_then_blue_64x36_2s.mp4", folder / "next.mp4");
    show_video(main, "next.mp4");
    facade.set_outputs({main, wide});
    bool only_videos = true;
    CHECK(QTest::qWaitFor([&] {
        const QColor shown = corner(on_main);
        only_videos = only_videos && (is_blue(shown) || is_red(shown));
        return is_red(shown);
    }, k_wait_ms));
    CHECK(only_videos);

    // Both on one video, it plays once.
    show_video(wide, "next.mp4");
    facade.set_outputs({main, wide});
    CHECK(QTest::qWaitFor([&] {
        return facade.library_show().playback()->background_frames().size() == 1;
    }, k_wait_ms));
}

TEST_CASE("A background video's end fades into its start each time it comes round",
          "[app][video][mpv]")
{
    // Red, then blue: a picture with both is the end blended into the start.
    InOwnFolder<DiskFacade> facade;
    copy_video("red_then_blue_64x36_2s.mp4", facade.media_root() / "theme_backgrounds" / "loop.mp4");
    const auto show_with_fade = [&](int fade_ms) {
        auto main = make_main();
        seventhslide::test::set_look(main,
                                     {{"background_type", "video"},
                                      {"background_video", "/static/theme_backgrounds/loop.mp4"},
                                      {"background_video_loop_fade", fade_ms}});
        facade.set_outputs({main});
        facade.library_show().live()->play_song(demo_song());
    };
    const auto* playback = facade.library_show().playback();
    const auto colour = [&] {
        const QImage frame = background_picture(*playback, "loop.mp4");
        return frame.isNull() ? QColor() : frame.pixelColor(frame.rect().center());
    };
    const auto blended = [&] { return colour().red() > 60 && colour().blue() > 60; };
    const auto red_alone = [&] { return colour().red() > 200 && colour().blue() < 30; };

    // Long waits: a slow machine may miss a fade, and the next is a lap away.
    constexpr int k_wait_ms = 30000;
    // Longer than the video has room for: it takes what it can of it.
    show_with_fade(5000);
    REQUIRE(QTest::qWaitFor(red_alone, k_wait_ms));
    // Twice: the two players take turns.
    for (int round = 0; round < 2; ++round) {
        CAPTURE(round);
        REQUIRE(QTest::qWaitFor(blended, k_wait_ms));
        // The two together are as bright as either.
        CHECK(colour().red() + colour().blue() > 200);
        REQUIRE(QTest::qWaitFor(red_alone, k_wait_ms));
    }

    // Without the fade it goes on, on one player that loops by itself.
    REQUIRE_FALSE(playback->background_player(background_key("loop.mp4"))->loop());
    show_with_fade(0);
    REQUIRE(QTest::qWaitFor([&] { return playback->background_player(background_key("loop.mp4"))->loop(); }, k_wait_ms));
    CHECK_FALSE(background_picture(*playback, "loop.mp4").isNull());
    REQUIRE(QTest::qWaitFor([&] { return colour().blue() > 200; }, k_wait_ms));
    CHECK(QTest::qWaitFor([&] { return colour().red() > 60; }, k_wait_ms));
    CHECK(red_alone());
}

TEST_CASE("A background video plays beside a content video an output leaves out",
          "[app][video][mpv]")
{
    InOwnFolder<DiskFacade> facade;
    copy_video("solid_3366cc_64x36_20s.mp4", facade.media_root() / "theme_backgrounds" / "loop.mp4");
    copy_video("solid_3366cc_64x36_20s.mp4", facade.media_root() / "videos" / "clip.mp4");

    auto main = make_main();
    OutputConfig thirds{.id = "out-thirds", .name = "Lower Thirds",
                        .disabled_content_types = {"video"}};
    seventhslide::test::set_look(thirds,
                                 {{"background_type", "video"},
                                  {"background_video", "/static/theme_backgrounds/loop.mp4"}});
    keep_outputs(facade, {main, thirds});

    const auto background = [&] {
        const auto* player = facade.library_show().playback()->background_player(background_key("loop.mp4"));
        return player != nullptr && player->has_media();
    };
    facade.library_show().live()->play_song(demo_song());
    REQUIRE(QTest::qWaitFor(background, 5000));

    // Main shows the video; the other output leaves it out, so the background
    // behind its song plays on.
    const auto stack_id = new_stack(facade, "Videos", "video");
    facade.library_show().stacks()->setFocusedStackId(stack_id);
    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("video"), stack_id).isEmpty());
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("clip.mp4")));
    REQUIRE(facade.library_show().program()->videoMode());
    QTest::qWait(200);
    REQUIRE(background());
    REQUIRE(QTest::qWaitFor([&] { return !background_picture(*facade.library_show().playback(), "loop.mp4").isNull(); }));

    // Pausing the video leaves the background moving.
    REQUIRE(facade.library_show().program()->mediaPause());
    REQUIRE(QTest::qWaitFor([&] { return !facade.library_show().program()->mediaPlaying(); }, 5000));
    const auto frame_before = background_picture(*facade.library_show().playback(), "loop.mp4").cacheKey();
    CHECK(QTest::qWaitFor(
        [&] { return background_picture(*facade.library_show().playback(), "loop.mp4").cacheKey() != frame_before; }, 5000));

    // Once that output shows the video too, it has the stage everywhere.
    set_output(facade, QStringLiteral("Lower Thirds"),
               {{QStringLiteral("disabledContentTypes"), QVariantList{}}});
    CHECK(QTest::qWaitFor([&] { return !background(); }, 5000));
}

TEST_CASE("An audio item fades in, overlaps the next and fades out as its output says",
          "[app][audio][transition]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 6.0);
    set_output_fades(facade, QStringLiteral("Main"), 300, 50, 400);
    auto* playback = facade.library_show().playback();
    const auto stack = t.audio_stack.toStdString();

    // In from nothing.
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    CHECK(playback->audio_level(stack) < 1.0f);
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack) == 1.0f; }, 3000));
    CHECK(playback->leaving_count() == 0);

    // The next item on the same stack: the two play together, one going.
    QElapsedTimer going;
    going.start();
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("lobby.wav")));
    CHECK(playback->leaving_count() == 1);
    CHECK(playback->audio_player_count() == 1);
    REQUIRE(QTest::qWaitFor([&] { return playback->leaving_count() == 0; }, 3000));
    // Over the overlap's 400 ms, not the fade out's 50.
    CHECK(going.elapsed() > 200);
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack) == 1.0f; }, 3000));

    // Cleared: it fades out rather than stopping dead.
    REQUIRE(facade.library_show().stacks()->clearStack(t.audio_stack).isEmpty());
    CHECK(playback->audio_player_count() == 0);
    CHECK(playback->leaving_count() == 1);
    REQUIRE(QTest::qWaitFor([&] { return playback->leaving_count() == 0; }, 3000));
}

TEST_CASE("An audio item plays on through a rebuild of what is live", "[app][audio]")
{
    AudioFacade t;
    auto& facade = t.facade;
    auto* playback = facade.library_show().playback();
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("bed.wav")));
    facade.library_show().stacks()->setFocusedStackId(t.audio_stack);
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().program()->mediaPositionSec() > 0.2; }, 5000));
    const auto instance = t.stack(t.audio_stack).media_instance();
    REQUIRE(instance != 0);
    const double before = facade.library_show().program()->mediaPositionSec();
    const auto build = t.stack(t.audio_stack).build_id();

    // A theme edited under it builds what is live again. The item stays the
    // same one, on the same player: nothing is handed off, nothing reloads.
    set_theme_transition(facade, QStringLiteral("Main"), QStringLiteral("media"), QStringLiteral("video"),
                         {{QStringLiteral("type"), QStringLiteral("fade")}, {QStringLiteral("duration_ms"), 200}});
    REQUIRE(t.stack(t.audio_stack).build_id() != build);
    CHECK(t.stack(t.audio_stack).media_instance() == instance);
    CHECK(playback->audio_player_count() == 1);
    CHECK(playback->leaving_count() == 0);
    CHECK(facade.library_show().program()->mediaPositionSec() >= before);
    CHECK(facade.library_show().program()->mediaPlaying());
}

TEST_CASE("A video plays on through the transition that replaces it", "[app][mpv][transition]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_videos({"one.mp4", "two.mp4"});
    // The video's own change, and the song's that replaces it, each on its
    // kind's themes.
    const auto set_video_transition = [&](const char* type) {
        const QVariantMap fade{{QStringLiteral("type"), QString::fromLatin1(type)},
                               {QStringLiteral("duration_ms"), 600}};
        for (const auto& [kind, context] : {std::pair{"media", "video"}, std::pair{"song", "song"}}) {
            set_theme_transition(facade, QStringLiteral("Main"), QString::fromLatin1(kind),
                                 QString::fromLatin1(context), fade);
        }
    };
    auto* playback = facade.library_show().playback();
    const auto playing = [&] {
        return QTest::qWaitFor([&] { return facade.library_show().program()->mediaPlaying(); }, 5000);
    };

    set_video_transition("fade");
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("one.mp4")));
    REQUIRE(playing());
    // The next video on the stack: the first plays on, fading, then goes.
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("two.mp4")));
    CHECK(playback->leaving_video_count() == 1);
    REQUIRE(playing());
    REQUIRE(QTest::qWaitFor([&] { return playback->leaving_video_count() == 0; }, 3000));

    // A song after it: the video goes as the song comes in.
    facade.library_show().live()->play_song(demo_song());
    CHECK(playback->leaving_video_count() == 1);
    REQUIRE(QTest::qWaitFor([&] { return playback->leaving_video_count() == 0; }, 3000));

    // A theme that cuts: the video stops at once.
    set_video_transition("cut");
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("one.mp4")));
    REQUIRE(playing());
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("two.mp4")));
    QCoreApplication::processEvents();
    CHECK(playback->leaving_video_count() == 0);
}

// A video object on a Freeform slide plays its clip in its box,
// with a player of its own; one that starts on a click waits for it, its
// click a step of the slide.
TEST_CASE("A video object plays in its box, on show or on a click", "[app][mpv][builds]")
{
    MediaFacade facade;
    copy_video("solid_3366cc_64x36.mp4", facade.media_root() / "videos" / "clip.mp4");
    facade.set_outputs({make_main()});
    const auto id = add_library_freeform(facade, "Clip", 1);
    auto doc = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(doc);
    // The right half of the canvas.
    auto video = seventhslide::test::placed<seventhslide::freeform::Object>(
        seventhslide::freeform::ObjectType::Video, 960, 0, 960, 1080, "vid");
    video.filename = "clip.mp4";
    video.object_fit = "fill";
    const bool on_click = GENERATE(false, true);
    video.video.start = on_click ? seventhslide::canvas::VideoStart::OnClick
                                 : seventhslide::canvas::VideoStart::OnShow;
    doc->decks[0].slides[0].objects.push_back(video);
    REQUIRE(facade.freeformLibrary()->commit_freeform_document(id, *doc).isEmpty());

    auto* playback = facade.library_show().playback();
    QSignalSpy previews_told(playback, &seventhslide::app::PlaybackController::previewChanged);
    REQUIRE(facade.library_show().live()->playFreeform(id));
    REQUIRE(playback->object_player_count() == 1);
    // Saved, the item plays its own copy of the library's clip.
    const auto saved = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(saved);
    const auto& played = saved->decks[0].slides[0].objects.back().filename;
    REQUIRE(played.starts_with("/static/freeform_media/"));
    const auto key = seventhslide::scene::video_object_key(played);
    CHECK(facade.library_show().program()->step_count() == (on_click ? 2 : 1));
    if (on_click) {
        // Held on its first picture until the click.
        CHECK_FALSE(playback->object_playing(key));
        // That picture is all there is for the ticks, and the previews hear
        // of it.
        CHECK(QTest::qWaitFor([&] { return previews_told.count() > 0; }, 10000));
        // An output shown from now on has it at once: no tick is to come.
        CHECK(first_picture(facade).pixelColor(120, 45).blue() > 150);
        REQUIRE(facade.library_show().program()->nextSlide());
        CHECK(facade.library_show().program()->current_step() == 1);
    }
    CHECK(playback->object_playing(key));

    // Its picture comes into its box: the right half blue, the left not.
    const auto shows_clip = [&] {
        QCoreApplication::processEvents();
        const QImage preview = finish_preview(facade.library_show().outputPreviews()->prepare_output_preview(
            QStringLiteral("out-main"), QSize(160, 90)));
        if (preview.isNull()) {
            return false;
        }
        const QColor right = preview.pixelColor(120, 45);
        const QColor left = preview.pixelColor(20, 45);
        return right.blue() > 150 && right.red() < 100 && left.blue() < 100;
    };
    CHECK(QTest::qWaitFor(shows_clip, 5000));

    // Off the slide, its player goes.
    facade.library_show().stacks()->clearAllStacks();
    CHECK(playback->object_player_count() == 0);
}

TEST_CASE("A video object muted while it plays is silent on its stack's strip, and plays on",
          "[app][audio][mpv][builds]")
{
    AudioFacade t;
    auto& facade = t.facade;
    // A clip with a 440 Hz sound track, at -18 dBFS.
    copy_video("tone_3366cc_64x36_8s.mp4", facade.media_root() / "videos" / "clip.mp4");
    const auto id = add_library_freeform(facade, "Clip", 1);
    auto doc = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(doc);
    seventhslide::freeform::Object clip;
    clip.id = "vid";
    clip.type = seventhslide::freeform::ObjectType::Video;
    clip.filename = "clip.mp4";
    clip.w = 960;
    clip.h = 540;
    clip.video.loop = true;
    doc->decks[0].slides[0].objects.push_back(clip);
    REQUIRE(facade.freeformLibrary()->commit_freeform_document(id, *doc).isEmpty());

    // From here on the document as saved, in which the clip has the name its
    // player goes by.
    doc = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(doc);
    auto& saved = doc->decks[0].slides[0].objects.back();
    const auto key = seventhslide::scene::video_object_key(saved.filename);
    auto* playback = facade.library_show().playback();
    const auto stack = facade.library_show().session().focused_stack_id();
    const auto set_mute = [&](bool mute) {
        saved.video.mute = mute;
        REQUIRE(facade.freeformLibrary()->commit_freeform_document(id, *doc).isEmpty());
        // Still that clip alone, and still playing.
        CHECK(playback->object_player_count() == 1);
        CHECK(playback->object_playing(key));
    };

    REQUIRE(facade.library_show().live()->playFreeform(id));
    REQUIRE(playback->object_playing(key));
    REQUIRE(QTest::qWaitFor([&] { return t.level(stack) > -30.0f; }, 10000));
    set_mute(true);
    REQUIRE(QTest::qWaitFor([&] { return t.level(stack) < -60.0f; }, 10000));
    set_mute(false);
    CHECK(QTest::qWaitFor([&] { return t.level(stack) > -30.0f; }, 10000));
}

TEST_CASE("A video played in Preview is heard only on its cue strip, and carries on at the take",
          "[app][mpv][preview]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_videos({"one.mp4", "two.mp4"});
    const auto main = QStringLiteral("main");
    REQUIRE(facade.library_show().stacks()->setStackPreview(main, true).isEmpty());
    auto* playback = facade.library_show().playback();
    const auto cue = seventhslide::audio::cue_strip_id("main");
    const auto output_id = facade.library_show().session().outputs().front().id;
    const auto key_of = [](const seventhslide::session::StackRuntime& st) {
        return seventhslide::scene::content_video_key(st.media_instance());
    };

    // Cued: on a player of its own, paused, its picture for the Preview well
    // alone.
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("one.mp4")));
    const auto one = key_of(t.stack(main, StackSide::Preview));
    REQUIRE(t.stack(main, StackSide::Preview).media_player() != nullptr);
    CHECK(playback->cued_count() == 1);
    CHECK_FALSE(facade.library_show().preview()->mediaPlaying());
    REQUIRE(QTest::qWaitFor(
        [&] { return seventhslide::render::source_image(&playback->cued_frames(), one) != nullptr; },
        10000));
    CHECK(seventhslide::render::source_image(&playback->content_frames(), one) == nullptr);
    CHECK_FALSE(facade.library_show().outputPreviews()->video_frame(facade.library_show().preview()).isNull());

    // Played there: heard on the cue strip, by no stack's strip or output.
    REQUIRE(facade.library_show().preview()->mediaPlay());
    REQUIRE(QTest::qWaitFor([&] { return t.level(cue) > -40.0f; }, 10000));
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().preview()->mediaPositionSec() > 0.3; }, 10000));
    CHECK(t.level("main") < -60.0f);
    CHECK(t.level(output_id, StripKind::Output) < -60.0f);

    // Taken: the same player plays on from where it was, its sound now the
    // stack's and the outputs', its picture theirs.
    auto* const player = t.stack(main, StackSide::Preview).media_player();
    const double before = facade.library_show().preview()->mediaPositionSec();
    REQUIRE(facade.library_show().stacks()->transition(main).isEmpty());
    CHECK(t.stack(main).media_player() == player);
    CHECK(facade.library_show().program()->mediaPlaying());
    CHECK(facade.library_show().program()->mediaPositionSec() >= before);
    CHECK(playback->cued_count() == 0);
    REQUIRE(QTest::qWaitFor(
        [&] { return t.level("main") > -40.0f && t.level(output_id, StripKind::Output) > -40.0f; },
        10000));
    REQUIRE(QTest::qWaitFor([&] { return t.level(cue) < -60.0f; }, 5000));
    CHECK(seventhslide::render::source_image(&playback->content_frames(), one) != nullptr);
    CHECK(seventhslide::render::source_image(&playback->cued_frames(), one) == nullptr);

    // Another cued, paused, and taken with a fade of its own: it plays from
    // its play head, and the one going plays on over the fade, then waits in
    // Preview where it was taken off, paused.
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("two.mp4")));
    // Loaded before it is moved, and moved before it is taken: mpv opens a
    // file and seeks in its own time.
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().preview()->mediaDurationSec() > 7.0; }, 10000));
    REQUIRE(facade.library_show().preview()->mediaSeek(2.0));
    REQUIRE(QTest::qWaitFor(
        [&] { return std::abs(facade.library_show().preview()->mediaPositionSec() - 2.0) < 0.3; }, 10000));
    REQUIRE(QTest::qWaitFor([&] { return t.stack(main).playback().position_sec > 1.0; }, 10000));
    auto* const going = t.stack(main).media_player();
    take(facade, main, "fade", 600);
    const double taken_off = t.stack(main, StackSide::Preview).playback().position_sec;
    REQUIRE(taken_off < 5.0);
    CHECK(key_of(t.stack(main, StackSide::Preview)) == one);
    CHECK(playback->leaving_video_count() == 1);
    CHECK(facade.library_show().program()->mediaPlaying());
    CHECK(facade.library_show().program()->mediaPositionSec() == Catch::Approx(2.0).margin(0.5));
    // While it plays out on the outputs, the Preview is given no player: its
    // well reads where it was taken off, and moving it there moves only the
    // Preview, never the picture on the outputs.
    CHECK(t.stack(main, StackSide::Preview).media_player() == nullptr);
    CHECK_FALSE(facade.library_show().preview()->mediaPlaying());
    CHECK(facade.library_show().preview()->mediaPositionSec() == Catch::Approx(taken_off));
    CHECK(facade.library_show().preview()->mediaDurationSec() > 7.0);
    REQUIRE(facade.library_show().preview()->mediaSeek(7.0));
    CHECK(facade.library_show().preview()->mediaPositionSec() == Catch::Approx(7.0));
    CHECK(going->position_sec() < 6.0);
    CHECK(going->is_playing());
    REQUIRE(QTest::qWaitFor(
        [&] { return playback->leaving_video_count() == 0 && playback->cued_count() == 1; },
        5000));
    CHECK(t.stack(main, StackSide::Preview).media_player() == going);
    REQUIRE(QTest::qWaitFor([&] { return !facade.library_show().preview()->mediaPlaying(); }, 5000));
    REQUIRE(QTest::qWaitFor(
        [&] { return std::abs(facade.library_show().preview()->mediaPositionSec() - 7.0) < 0.3; }, 5000));
    REQUIRE(QTest::qWaitFor([&] { return t.level(cue) < -60.0f; }, 5000));

    // A cut takes it back at once, nothing left going.
    take(facade, main, "cut", 0);
    CHECK(playback->leaving_video_count() == 0);
    CHECK(playback->cued_count() == 1);
    CHECK(key_of(t.stack(main)) == one);

    // Cleared, the cued one stops and lets go.
    REQUIRE(facade.library_show().stacks()->clearPreview(main).isEmpty());
    CHECK(playback->cued_count() == 0);
}

TEST_CASE("A video sent back to Preview shows its own picture there, not the one the outputs hold",
          "[app][mpv][preview]")
{
    InOwnFolder<DiskFacade> facade;
    copy_video("red_then_blue_64x36_2s.mp4", facade.media_root() / "videos" / "clip.mp4");
    REQUIRE(facade.updateAppSettings({{QStringLiteral("autoplayVideos"), false}}).isEmpty());
    auto& show = facade.library_show();
    const auto main = QStringLiteral("main");
    REQUIRE(show.stacks()->setStackPreview(main, true).isEmpty());
    const auto held = [&] {
        const auto& frames = show.playback()->content_frames();
        return frames.empty() || frames.begin()->second.image.isNull()
                   ? QColor()
                   : centre(frames.begin()->second.image);
    };

    // Live, held on its first picture; then a song taken over it. The clip is
    // not playing, so it is cued at once, its picture kept for the fade.
    REQUIRE(show.live()->playVideo(QStringLiteral("clip.mp4"), /*loop=*/false, /*live=*/true));
    REQUIRE(QTest::qWaitFor([&] { return held().red() > 200; }, 10000));
    show.live()->play_song(demo_song());
    take(facade, main, "fade", 60000);
    REQUIRE(show.preview()->videoMode());

    // Moved there to its blue half: the Preview's slide follows it.
    REQUIRE(show.preview()->mediaSeek(1.5));
    const auto slide = [&] {
        return centre(finish_preview(show.outputPreviews()->prepare_output_preview(
            first_output_id(facade), QSize(160, 90), 0, StackSide::Preview)));
    };
    CHECK(QTest::qWaitFor([&] { return slide().blue() > 200; }, 10000));
    CHECK(held().red() > 200);
}

TEST_CASE("Audio played in Preview is heard only on its cue strip, and taken onto its stack",
          "[app][audio][preview]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 6.0);
    REQUIRE(facade.library_show().stacks()->setStackPreview(t.audio_stack, true).isEmpty());
    auto* playback = facade.library_show().playback();
    const auto stack = t.audio_stack.toStdString();
    const auto cue = seventhslide::audio::cue_strip_id(stack);
    const auto output_id = facade.library_show().session().outputs().front().id;

    // Cued: nothing plays; played there, only the cue strip hears it.
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    REQUIRE(facade.library_show().stacks()->focusedStackId() == t.audio_stack);
    CHECK(playback->cued_count() == 1);
    CHECK(playback->audio_player_count() == 0);
    CHECK_FALSE(facade.library_show().preview()->mediaPlaying());
    REQUIRE(facade.library_show().preview()->mediaPlay());
    REQUIRE(QTest::qWaitFor([&] { return t.level(cue) > -40.0f; }, 5000));
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().preview()->mediaPositionSec() > 0.2; }, 5000));
    CHECK(t.level(stack) < -60.0f);
    CHECK(t.level(output_id, StripKind::Output) < -60.0f);

    // Taken: the same player on the stack's strip and the outputs.
    auto* const player = t.stack(t.audio_stack, StackSide::Preview).media_player();
    const double before = facade.library_show().preview()->mediaPositionSec();
    REQUIRE(facade.library_show().stacks()->transition(t.audio_stack).isEmpty());
    CHECK(t.stack(t.audio_stack).media_player() == player);
    CHECK(playback->audio_player_count() == 1);
    CHECK(facade.library_show().program()->mediaPositionSec() >= before);
    REQUIRE(QTest::qWaitFor(
        [&] { return t.level(stack) > -40.0f && t.level(output_id, StripKind::Output) > -40.0f; },
        5000));
    REQUIRE(QTest::qWaitFor([&] { return t.level(cue) < -60.0f; }, 5000));

    // Taken back by a cut: paused in Preview where it was taken off.
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("bed.wav")));
    take(facade, t.audio_stack, "cut", 0);
    CHECK(playback->cued_count() == 1);
    REQUIRE(QTest::qWaitFor([&] { return !facade.library_show().preview()->mediaPlaying(); }, 5000));
    CHECK(t.stack(t.audio_stack, StackSide::Preview).media_player() == player);
}

TEST_CASE("A take onto a stack under another stack's live video leaves both playing",
          "[app][mpv][preview]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_videos({"back.mp4", "front.mp4"});
    const auto front = new_stack(facade, "Front", "info");
    const auto main = QStringLiteral("main");
    REQUIRE(facade.library_show().stacks()->setStackPreview(main, true).isEmpty());
    const auto front_strip = front.toStdString();

    facade.library_show().stacks()->armSendTo(front);
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("front.mp4")));
    facade.library_show().stacks()->armSendTo(main);
    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("back.mp4")));
    REQUIRE(facade.library_show().preview()->mediaPlay());
    REQUIRE(facade.library_show().stacks()->transition(main).isEmpty());

    REQUIRE(t.stack(main).media_player() != nullptr);
    REQUIRE(t.stack(front).media_player() != nullptr);
    CHECK(facade.library_show().playback()->cued_count() == 0);
    REQUIRE(QTest::qWaitFor(
        [&] { return t.level("main") > -40.0f && t.level(front_strip) > -40.0f; }, 10000));
    REQUIRE(QTest::qWaitFor(
        [&] { return t.picture_of(main) != nullptr && t.picture_of(front) != nullptr; }, 10000));
    CHECK(t.stack(main).media_player() != t.stack(front).media_player());

    // The front one cleared, the one behind plays on.
    const double before = t.stack(main).playback().position_sec;
    REQUIRE(facade.library_show().stacks()->clearStack(front).isEmpty());
    REQUIRE(t.stack(main).media_player() != nullptr);
    REQUIRE(QTest::qWaitFor([&] { return t.level(front_strip) < -60.0f; }, 5000));
    REQUIRE(QTest::qWaitFor(
        [&] { return t.stack(main).playback().position_sec > before + 0.3; }, 10000));
    CHECK(t.level("main") > -40.0f);
}

TEST_CASE("An audio take comes in and goes back as its output's fades say",
          "[app][audio][preview]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 6.0);
    set_output_fades(facade, QStringLiteral("Main"), 300, 600);
    REQUIRE(facade.library_show().stacks()->setStackPreview(t.audio_stack, true).isEmpty());
    auto* playback = facade.library_show().playback();
    const auto stack = t.audio_stack.toStdString();

    // Taken by a cut, it still comes up over its fade in, as it would sent
    // there.
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    REQUIRE(facade.library_show().preview()->mediaPlay());
    take(facade, t.audio_stack, "cut", 0);
    CHECK(playback->audio_level(stack) < 1.0f);
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack) == 1.0f; }, 3000));

    // Sent back by a cut, it fades out first, then waits in Preview.
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("lobby.wav")));
    take(facade, t.audio_stack, "cut", 0);
    CHECK(playback->leaving_count() == 1);
    REQUIRE(QTest::qWaitFor(
        [&] { return playback->leaving_count() == 0 && playback->cued_count() == 1; }, 3000));
    REQUIRE(QTest::qWaitFor([&] { return !facade.library_show().preview()->mediaPlaying(); }, 3000));
}

TEST_CASE("Each output fades an audio item by its own fades", "[app][audio][transition]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 6.0);
    const auto stage = add_output(facade, QStringLiteral("Stage"));
    // The room cuts; the stage brings it up over 400 ms and down over 800 ms.
    set_output_fades(facade, QStringLiteral("Main"), 0, 0);
    set_output_fades(facade, stage, 400, 800);
    const auto main_id = output_id(facade, QStringLiteral("Main")).toStdString();
    const auto stage_id = output_id(facade, stage).toStdString();
    auto& mixer = facade.library_show().mixer()->mixer();
    OutputListener main_ear(mixer, main_id);
    OutputListener stage_ear(mixer, stage_id);
    auto* playback = facade.library_show().playback();
    const auto stack = t.audio_stack.toStdString();

    // In: at once on Main, from nothing on Stage. The stack's strip hears it
    // at the louder.
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    CHECK(playback->audio_level(stack, main_id) == 1.0f);
    CHECK(playback->audio_level(stack, stage_id) < 1.0f);
    CHECK(playback->audio_level(stack) == 1.0f);
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack, stage_id) == 1.0f; }, 3000));
    REQUIRE(QTest::qWaitFor([&] { return main_ear.heard() && stage_ear.heard(); }, 5000));

    // Cleared: gone from Main at once, fading on Stage, and let go once
    // Stage's fade is over.
    REQUIRE(facade.library_show().stacks()->clearStack(t.audio_stack).isEmpty());
    CHECK(playback->leaving_count() == 1);
    QTest::qWait(50);
    main_ear.reset();
    stage_ear.reset();
    QTest::qWait(150);
    CHECK_FALSE(main_ear.heard());
    CHECK(stage_ear.heard());
    REQUIRE(QTest::qWaitFor([&] { return playback->leaving_count() == 0; }, 3000));
}

TEST_CASE("A video's sound goes with its picture on each output, over that output's change",
          "[app][mpv][transition]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_videos({"clip.mp4"});
    const auto stage = add_output(facade, QStringLiteral("Stage"));
    // What replaces the video: a song, which comes in over a fade on Main and
    // cuts on Stage, each by its own output's Song theme.
    const auto set_song_transition = [&](const QString& output, const char* type, int ms) {
        set_theme_transition(facade, output, QStringLiteral("song"), QStringLiteral("song"),
                             {{QStringLiteral("type"), QString::fromLatin1(type)},
                              {QStringLiteral("duration_ms"), ms}});
    };
    set_song_transition(QStringLiteral("Main"), "fade", 800);
    set_song_transition(stage, "cut", 0);
    auto& mixer = facade.library_show().mixer()->mixer();
    OutputListener main_ear(mixer, output_id(facade, QStringLiteral("Main")).toStdString());
    OutputListener stage_ear(mixer, output_id(facade, stage).toStdString());
    auto* playback = facade.library_show().playback();

    REQUIRE(facade.library_show().live()->playVideo(QStringLiteral("clip.mp4")));
    REQUIRE(QTest::qWaitFor([&] { return main_ear.heard() && stage_ear.heard(); }, 10000));

    // The song comes in: the video's sound goes out with its picture on
    // Main, and at once on Stage, where the song cuts in.
    facade.library_show().live()->play_song(demo_song());
    CHECK(playback->leaving_video_count() == 1);
    QTest::qWait(50);
    main_ear.reset();
    stage_ear.reset();
    QTest::qWait(150);
    CHECK(main_ear.heard());
    CHECK_FALSE(stage_ear.heard());
    REQUIRE(QTest::qWaitFor([&] { return playback->leaving_video_count() == 0; }, 3000));
}

TEST_CASE("A service's fades hold over each output's, and an audio file's over both",
          "[app][audio][service]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 6.0);
    const auto stage = add_output(facade, QStringLiteral("Stage"));
    set_output_fades(facade, QStringLiteral("Main"), 0, 0);
    set_output_fades(facade, stage, 0, 900);
    const auto main_id = output_id(facade, QStringLiteral("Main")).toStdString();
    const auto stage_id = output_id(facade, stage).toStdString();
    const auto stack = t.audio_stack.toStdString();
    const auto on = [&] { return facade.library_show().session().audio_fades_on(stack); };
    auto* library = facade.library();
    auto* media = facade.media();
    const auto service = library->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    REQUIRE(add_audio(*facade.library_show().rundown(), QStringLiteral("long.wav")));
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    CHECK(on().at(main_id) == AudioFades{});
    CHECK(on().at(stage_id) == AudioFades{0, 900, 0});

    // The open service's fade in on Main; Stage's still all its own. Left
    // empty, a field is the output's.
    const auto main_key = QString::fromStdString(main_id);
    const auto stage_key = QString::fromStdString(stage_id);
    const QVariantMap fade_in{{QStringLiteral("fade_in_ms"), 500}};
    const auto details = [&] {
        return library->serviceDetails(service).value(QStringLiteral("audioFades")).toMap();
    };
    const auto set_fades = [&](const QVariantMap& fades) {
        return library->updateService(service, {{QStringLiteral("audioFades"), fades}});
    };
    REQUIRE(set_fades({{main_key, fade_in}}).isEmpty());
    CHECK(details() == QVariantMap{{main_key, fade_in}});
    CHECK(on().at(main_id) == AudioFades{500, 0, 0});
    CHECK(on().at(stage_id) == AudioFades{0, 900, 0});

    // Set on Stage too: each output its own.
    REQUIRE(set_fades({{main_key, fade_in}, {stage_key, fade_in}}).isEmpty());
    CHECK(details() == QVariantMap{{main_key, fade_in}, {stage_key, fade_in}});
    CHECK(on().at(main_id) == AudioFades{500, 0, 0});
    CHECK(on().at(stage_id) == AudioFades{500, 900, 0});

    // The file's own, over the service's, in an item added since: it keeps
    // a copy of them. The item added before keeps what it had: none.
    REQUIRE(media->setAudioFileFades(QStringLiteral("long.wav"),
                                     {{QStringLiteral("fade_in_ms"), 0},
                                      {QStringLiteral("fade_out_ms"), 2000}})
                .isEmpty());
    CHECK(media->audioFileFades(QStringLiteral("long.wav"))
          == QVariantMap{{QStringLiteral("fade_in_ms"), 0}, {QStringLiteral("fade_out_ms"), 2000}});
    CHECK(on().at(main_id) == AudioFades{500, 0, 0});
    REQUIRE(add_audio(*facade.library_show().rundown(), QStringLiteral("long.wav")));
    REQUIRE(facade.library_show().live()->selectServiceItem(1));
    CHECK(on().at(main_id) == AudioFades{0, 2000, 0});
    CHECK(on().at(stage_id) == AudioFades{0, 2000, 0});

    // The file's given back: the item keeps its copy.
    REQUIRE(media->setAudioFileFades(QStringLiteral("long.wav"), {}).isEmpty());
    CHECK(media->audioFileFades(QStringLiteral("long.wav")).isEmpty());
    CHECK(on().at(stage_id) == AudioFades{0, 2000, 0});
    // The service's given back, the first item plays by the outputs' again.
    REQUIRE(set_fades({}).isEmpty());
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    CHECK(on().at(stage_id) == AudioFades{0, 900, 0});

    // Another service open has none of this one's.
    REQUIRE(set_fades({{main_key, QVariantMap{{QStringLiteral("overlap_ms"), 700}}}}).isEmpty());
    CHECK(on().at(main_id).overlap_ms == 700);
    REQUIRE(library->createService(QStringLiteral("Evening")) > 0);
    CHECK(on().at(main_id).overlap_ms == 0);
    CHECK_FALSE(media->setAudioFileFades(QStringLiteral("nothing.wav"), {}).isEmpty());
}

TEST_CASE("A service's audio item is renamed and given fades of its own without starting over",
          "[app][audio][service]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 8.0);
    set_output_fades(facade, QStringLiteral("Main"), 0, 900);
    const auto main_id = output_id(facade, QStringLiteral("Main")).toStdString();
    const auto stack = t.audio_stack.toStdString();
    auto& show = facade.library_show();
    auto& rundown = *show.rundown();
    const auto on_main = [&] { return show.session().audio_fades_on(stack).at(main_id); };
    const auto data = [&](std::size_t row) { return show.session().service_items().at(row).data; };
    const auto row_id = [&](std::size_t row) {
        return static_cast<qint64>(show.session().service_items().at(row).item_id.value());
    };

    REQUIRE(facade.media()
                ->setAudioFileFades(QStringLiteral("long.wav"), {{QStringLiteral("fade_in_ms"), 300}})
                .isEmpty());
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(add_audio(rundown, QStringLiteral("long.wav")));
    REQUIRE(add_audio(rundown, QStringLiteral("long.wav")));
    REQUIRE(rundown.setItemsStack({row_id(0)}, t.audio_stack).isEmpty());
    REQUIRE(rundown.addDivider(QStringLiteral("Word")));
    const auto before = data(0);
    const auto other = data(1);

    const auto item = rundown.audioItem(row_id(0));
    CHECK(item.value(QStringLiteral("filename")) == QStringLiteral("long.wav"));
    CHECK(item.value(QStringLiteral("stem")) == QStringLiteral("long"));
    CHECK(item.value(QStringLiteral("extension")) == QStringLiteral(".wav"));
    CHECK(item.value(QStringLiteral("fades")).toMap() == QVariantMap{{QStringLiteral("fade_in_ms"), 300}});

    REQUIRE(show.live()->selectServiceItem(0));
    const auto& live = t.stack(t.audio_stack);
    const auto instance = live.playback().instance;
    const QVariantMap fades{{QStringLiteral("fade_out_ms"), 2000}, {QStringLiteral("on_play_pause"), true}};
    REQUIRE(rundown.setAudioItem(row_id(0), QStringLiteral("Walk in"), fades).isEmpty());

    // Only the title and the fades are other than they were.
    auto expected = before;
    expected["title"] = "Walk in.wav";
    expected["audio_fades"] = {{"fade_out_ms", 2000}, {"on_play_pause", true}};
    CHECK(data(0) == expected);
    CHECK(facade.service_repo()->get_item(row_id(0))->data == expected);
    // What is live follows, without starting over.
    CHECK(on_main() == AudioFades{0, 2000, 0, true});
    CHECK(show.live()->current_title() == QStringLiteral("Walk in.wav"));
    CHECK(live.playback().instance == instance);
    // The same file's other row, and the library's file, stay as they were.
    CHECK(data(1) == other);
    CHECK(facade.media_repo()->audio_fades("long.wav") == nlohmann::json{{"fade_in_ms", 300}});
    CHECK(facade.media()->title_of(seventhslide::db::MediaKind::Audio, "long.wav") == "long.wav");

    // Given none of its own, it plays by the output's, not the file's.
    REQUIRE(rundown.setAudioItem(row_id(0), QStringLiteral("Walk in"), {}).isEmpty());
    CHECK_FALSE(data(0).contains("audio_fades"));
    CHECK(on_main() == AudioFades{0, 900, 0});

    CHECK(rundown.setAudioItem(row_id(0), QStringLiteral(" / "), {}) == refusal::name_required());
    CHECK(rundown.setAudioItem(row_id(2), QStringLiteral("x"), {}) == refusal::not_audio());
    CHECK(rundown.setAudioItem(0, QStringLiteral("x"), {}) == refusal::service_item_gone());
    CHECK(rundown.audioItem(row_id(2)).isEmpty());
    CHECK(rundown.audioItem(0).isEmpty());
    CHECK(data(0).at("title") == "Walk in.wav");
}

TEST_CASE("A service's fades end as its library closes", "[app][audio][service][library]")
{
    InOwnFolder<LibrariesFacade> facade;
    set_output_fades(facade, QStringLiteral("Main"), 0, 900);
    const auto main_id = output_id(facade, QStringLiteral("Main")).toStdString();
    const auto stack = facade.library_show().stacks()->focusedStackId().toStdString();
    const auto on_main = [&] {
        return facade.library_show().session().audio_fades_on(stack).at(main_id);
    };
    auto* library = facade.library();
    const auto service = library->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    const QVariantMap fade_in{{QStringLiteral("fade_in_ms"), 500}};
    REQUIRE(library
                ->updateService(service, {{QStringLiteral("audioFades"),
                                           QVariantMap{{QString::fromStdString(main_id), fade_in}}}})
                .isEmpty());
    REQUIRE(on_main() == AudioFades{500, 900, 0});

    // The same outputs again, and no service open.
    auto* libraries = facade.libraries();
    REQUIRE(libraries->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(libraries->switchLibrary(QStringLiteral("kids")).isEmpty());
    REQUIRE(libraries->switchLibrary(QStringLiteral("default")).isEmpty());
    CHECK(on_main() == AudioFades{0, 900, 0});
}

TEST_CASE("An audio file's own fades bring it in, and out once it is cleared",
          "[app][audio][file-fades]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 6.0);
    // The output cuts; only the file says fade.
    set_output_fades(facade, QStringLiteral("Main"), 0, 0);
    REQUIRE(facade.media()
                ->setAudioFileFades(QStringLiteral("long.wav"),
                                    {{QStringLiteral("fade_in_ms"), 300},
                                     {QStringLiteral("fade_out_ms"), 600}})
                .isEmpty());
    auto* playback = facade.library_show().playback();
    const auto stack = t.audio_stack.toStdString();

    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    CHECK(playback->audio_level(stack) < 1.0f);
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack) == 1.0f; }, 3000));
    REQUIRE(facade.library_show().stacks()->clearStack(t.audio_stack).isEmpty());
    CHECK(playback->leaving_count() == 1);
}

TEST_CASE("A sound fading out does not outlast its library", "[app][audio][library]")
{
    AudioFacade t;
    t.add_tone("long.wav", 6.0);
    set_output_fades(t.facade, QStringLiteral("Main"), 0, 5000);
    auto* playback = t.facade.library_show().playback();
    REQUIRE(t.facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    REQUIRE(playback->audio_player_count() == 1);

    t.facade.close_library();
    CHECK(playback->audio_player_count() == 0);
    CHECK(playback->leaving_count() == 0);
}

TEST_CASE("Play and Pause fade an audio item when its fades say so", "[app][audio][transport]")
{
    AudioFacade t;
    auto& facade = t.facade;
    t.add_tone("long.wav", 8.0);
    const auto main_id = output_id(facade, QStringLiteral("Main")).toStdString();
    const auto stack = t.audio_stack.toStdString();
    auto* playback = facade.library_show().playback();
    auto& mixer = facade.library_show().mixer()->mixer();
    OutputListener ear(mixer, main_id);
    set_output_fades(facade, QStringLiteral("Main"), 400, 600, 0, /*on_play_pause=*/true);
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("long.wav")));
    facade.library_show().stacks()->setFocusedStackId(t.audio_stack);
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack, main_id) == 1.0f; }, 3000));

    // Pause: the transport shows it paused at once, and it goes down over
    // the fade out, still heard, then stops.
    REQUIRE(facade.library_show().program()->mediaPause());
    CHECK_FALSE(facade.library_show().program()->mediaPlaying());
    QTest::qWait(100);
    ear.reset();
    QTest::qWait(100);
    CHECK(ear.heard());
    CHECK(playback->audio_level(stack, main_id) < 1.0f);
    CHECK(playback->audio_level(stack, main_id) > 0.0f);
    CHECK_FALSE(facade.library_show().program()->mediaPlaying());
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack, main_id) == 0.0f; }, 3000));
    // Silent, it is paused on the next tick, and the transport reads the
    // place on a tick after that: on a busy computer, after a while. Once
    // two reads a tenth of a second apart agree, it holds there.
    double held = -1.0;
    QElapsedTimer resting;
    resting.start();
    while (resting.elapsed() < 3000) {
        const double was = facade.library_show().program()->mediaPositionSec();
        QTest::qWait(100);
        held = facade.library_show().program()->mediaPositionSec();
        if (held == was) {
            break;
        }
    }
    INFO("came to rest at " << held << " s after " << resting.elapsed() << " ms");
    QTest::qWait(150);
    CHECK(facade.library_show().program()->mediaPositionSec() == held);

    // Play: up from nothing over the fade in, where it was paused.
    REQUIRE(facade.library_show().program()->mediaPlay());
    CHECK(facade.library_show().program()->mediaPlaying());
    QTest::qWait(100);
    CHECK(playback->audio_level(stack, main_id) < 1.0f);
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack, main_id) == 1.0f; }, 3000));
    CHECK(facade.library_show().program()->mediaPositionSec() >= held);

    // Play while a Pause is fading out: back up from where it got to.
    REQUIRE(facade.library_show().program()->mediaPause());
    QTest::qWait(150);
    REQUIRE(facade.library_show().program()->mediaPlay());
    CHECK(facade.library_show().program()->mediaPlaying());
    REQUIRE(QTest::qWaitFor([&] { return playback->audio_level(stack, main_id) == 1.0f; }, 3000));
    // The Pause it was fading to is gone: it plays on past when that would
    // have stopped it.
    const double resumed = facade.library_show().program()->mediaPositionSec();
    REQUIRE(QTest::qWaitFor([&] { return facade.library_show().program()->mediaPositionSec() > resumed + 0.8; },
                            3000));
    CHECK(facade.library_show().program()->mediaPlaying());

    // Switched off: Pause is at once, not over the fade out's 600 ms. What
    // the mixer had made already still comes out, on a busy computer for a
    // while: it falls quiet well before a fade would have.
    set_output_fades(facade, QStringLiteral("Main"), 400, 600, 0, /*on_play_pause=*/false);
    REQUIRE(facade.library_show().program()->mediaPause());
    QElapsedTimer paused;
    paused.start();
    do {
        ear.reset();
        QTest::qWait(100);
    } while (ear.heard() && paused.elapsed() < 2000);
    INFO("quiet " << paused.elapsed() << " ms after the pause");
    CHECK_FALSE(ear.heard());
    CHECK(paused.elapsed() < 450);
    CHECK(playback->audio_level(stack, main_id) == 1.0f);
}

TEST_CASE("A sound moved while its Pause fades out goes there once it is paused", "[app][audio][transport]")
{
    AudioFacade t;
    t.add_tone("long.wav", 60.0);
    set_output_fades(t.facade, QStringLiteral("Main"), 0, 400, 0, /*on_play_pause=*/true);
    auto& show = t.facade.library_show();
    REQUIRE(show.live()->playAudio(QStringLiteral("long.wav")));
    show.stacks()->setFocusedStackId(t.audio_stack);
    auto& side = *show.program();
    REQUIRE(QTest::qWaitFor([&] { return side.mediaPositionSec() > 0.2; }, 5000));
    const auto* playback = show.playback();
    const auto main_id = output_id(t.facade, QStringLiteral("Main")).toStdString();
    const auto level = [&] { return playback->audio_level(t.audio_stack.toStdString(), main_id); };

    REQUIRE(side.mediaPause());
    REQUIRE(side.mediaSeek(30.0));
    CHECK(side.mediaPositionSec() == 30.0);
    REQUIRE(QTest::qWaitFor([&] { return level() == 0.0f; }, 5000));
    double at = -1.0;
    CHECK(seventhslide::test::settle_while([&] {
        const double was = at;
        at = side.mediaPositionSec();
        return at != was;
    }, seventhslide::test::scaled(5000)));
    CHECK(at == Catch::Approx(30.0).margin(0.001));
    CHECK_FALSE(side.mediaPlaying());

    // Played again before the fade is over, it plays on from there.
    REQUIRE(side.mediaPlay());
    REQUIRE(side.mediaPause());
    REQUIRE(side.mediaSeek(10.0));
    REQUIRE(side.mediaPlay());
    REQUIRE(QTest::qWaitFor([&] { return side.mediaPositionSec() > 10.1; }, 5000));
    CHECK(side.mediaPositionSec() < 15.0);
}

TEST_CASE("A sound that ends as its Pause fades out still goes where it was moved to", "[app][audio][transport]")
{
    AudioFacade t;
    t.add_tone("short.wav", 2.0);
    set_output_fades(t.facade, QStringLiteral("Main"), 0, 2500, 0, /*on_play_pause=*/true);
    auto& show = t.facade.library_show();
    REQUIRE(show.live()->playAudio(QStringLiteral("short.wav")));
    show.stacks()->setFocusedStackId(t.audio_stack);
    auto& side = *show.program();
    REQUIRE(QTest::qWaitFor([&] { return side.mediaPositionSec() > 0.2; }, 5000));
    QSignalSpy ended(show.playback(), &seventhslide::app::PlaybackController::programMediaEnded);
    const auto main_id = output_id(t.facade, QStringLiteral("Main")).toStdString();

    // Two seconds long, it ends on the way down.
    REQUIRE(side.mediaPause());
    REQUIRE(side.mediaSeek(0.4));
    REQUIRE(QTest::qWaitFor(
        [&] { return show.playback()->audio_level(t.audio_stack.toStdString(), main_id) == 0.0f; }, 5000));
    CHECK(ended.count() == 0);
    CHECK(side.mediaPositionSec() == Catch::Approx(0.4).margin(0.001));
    REQUIRE(side.mediaPlay());
    CHECK(side.mediaPositionSec() >= 0.39);
}
