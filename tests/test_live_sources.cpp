// Live sources (step 5): a source found, played and put in a service; one
// receiver per source live, its pictures on the outputs' previews and the
// Controller, placed by the theme's Video area; its sound on its stack's
// strip. With a stand-in receiver (fake_live_receiver.hpp), and with NDI
// from this machine's own NDI output where the runtime is installed.

#include "session_facade_fixture.hpp"

#include "fake_live_receiver.hpp"
#include "live_library_controller.hpp"
#include "live_source_item.hpp"
#include "live_sources.hpp"
#include "live_thumb_item.hpp"
#include "open_library.hpp"
#include "output_preview_controller.hpp"
#include "pixel_compare.hpp"
#include "rundown_adds.hpp"
#include "test_wait.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/media_painter.hpp>
#include <seventhslide/render/ndi_output.hpp>
#include <seventhslide/render/ndi_receive.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/render/scene_presenter.hpp>

#include <nlohmann/json.hpp>

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QPointer>
#include <QThread>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

#include <atomic>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace seventhslide::test::rundown_adds;

using namespace seventhslide::test::facade;
using seventhslide::model::LiveSource;
using seventhslide::test::centre;
using seventhslide::test::FakeLiveReceivers;

namespace {

QStringList rundown_titles(SessionFacade& facade)
{
    QStringList out;
    auto* m = facade.library_show().rundown()->items();
    for (int r = 0; r < m->rowCount(); ++r) {
        out.push_back(m->data(m->index(r, 0), seventhslide::app::ServiceItemModel::TitleRole).toString());
    }
    return out;
}

std::vector<LiveSource> two_cameras()
{
    return {{"ndi", "STAGE (Camera 2)"}, {"ndi", "STAGE (Camera 1)"}};
}

} // namespace

TEST_CASE("A live source is remembered by its kind and name", "[live]")
{
    using seventhslide::model::ContentKind;
    CHECK(seventhslide::model::to_string(ContentKind::Live) == "live");
    CHECK(seventhslide::model::content_kind_from_string("live") == ContentKind::Live);

    const LiveSource camera{"ndi", "STAGE (Camera 1)"};
    const auto data = seventhslide::model::live_item_data(camera);
    CHECK(seventhslide::model::live_source_from_item_data(data) == camera);
    CHECK(seventhslide::model::live_source_key(camera) == "ndi:STAGE (Camera 1)");

    seventhslide::model::ServiceItem item{.item_type = "live", .data = data};
    CHECK(item.title() == "STAGE (Camera 1)");

    // A capture device, by its name too.
    const LiveSource webcam{"device", "HD Pro Webcam C920"};
    CHECK(seventhslide::model::live_source_from_item_data(seventhslide::model::live_item_data(webcam))
          == webcam);
    CHECK(seventhslide::model::live_source_key(webcam) == "device:HD Pro Webcam C920");

    // A DeckLink input, by its device's name.
    const LiveSource card{"decklink", "DeckLink Mini Recorder"};
    CHECK(seventhslide::model::live_source_from_item_data(seventhslide::model::live_item_data(card))
          == card);

    // A kind this build does not know, or no name: none.
    CHECK(seventhslide::model::live_source_from_item_data({{"kind", "sdi"}, {"name", "x"}}).empty());
    CHECK(seventhslide::model::live_source_from_item_data({{"kind", "ndi"}, {"name", ""}}).empty());
    CHECK(seventhslide::model::live_source_key({}).empty());
}

TEST_CASE("A live source's picture fills the Video area, contained", "[live][render]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::scene::SceneFrame frame;
    frame.canvas_width = 1920;
    frame.canvas_height = 1080;
    frame.mode = seventhslide::scene::SceneMode::Live;
    frame.live = seventhslide::scene::SceneLiveMedia{.source = "ndi:CAM"};
    // A square picture in the right half of the canvas.
    frame.live->area = {.enabled = true, .x = 960, .y = 0, .width = 960, .height = 1080};
    QImage square(100, 100, QImage::Format_RGB32);
    square.fill(Qt::green);
    const seventhslide::render::SourceFrames pictures{{"ndi:CAM", {square, {}}}};
    seventhslide::render::SceneResources res;
    res.source_frames = &pictures;
    const QImage out = seventhslide::render::render_scene_frame_image(frame, 192, 108,
                                                                      QColor(Qt::black), res);
    CHECK(out.pixelColor(144, 54) == QColor(Qt::green));
    CHECK(out.pixelColor(40, 54) == QColor(Qt::black));
    CHECK(seventhslide::render::frame_sources_of(frame) == std::vector<std::string>{"ndi:CAM"});

    // No Video area in the theme: nothing.
    frame.live->area.enabled = false;
    CHECK(seventhslide::render::render_scene_frame_image(frame, 192, 108, QColor(Qt::black), res)
              .pixelColor(144, 54)
          == QColor(Qt::black));
}

namespace {

/// A live source's frame on a 1920x1080 canvas, its Video area the right
/// half, over the black the scene builder gives media. ``clear``: its theme
/// lets go of it once its signal is lost.
seventhslide::scene::SceneFrame camera_frame(const std::string& source, bool clear = true)
{
    namespace scene = seventhslide::scene;
    scene::SceneFrame frame;
    frame.canvas_width = 1920;
    frame.canvas_height = 1080;
    frame.mode = scene::SceneMode::Live;
    frame.background.type = seventhslide::layout::BackgroundType::Color;
    frame.background.color = "#000000";
    frame.live = scene::SceneLiveMedia{.source = source};
    frame.live->area = {.enabled = true, .x = 960, .y = 0, .width = 960, .height = 1080};
    frame.live->clear_when_lost = clear;
    return frame;
}

/// ``pres`` over nothing (a keyed output's transparency), small unless told.
QImage keyed(const seventhslide::render::ScenePresentation& pres,
             const seventhslide::render::SourceFrames& frames,
             QSize size = {192, 108})
{
    seventhslide::render::SceneResources res;
    res.source_frames = &frames;
    return seventhslide::render::render_scene_presentation_image(
        pres, size.width(), size.height(), QColor(Qt::transparent), res);
}

/// What every media theme of ``output`` has a live source show once its
/// signal is lost: "hold" or "clear".
void set_signal_loss(SessionFacade& facade, const QString& output, const QString& loss)
{
    const QString media = QStringLiteral("media");
    const auto themes = facade.library_show().themes()->list(output, media);
    REQUIRE_FALSE(themes.isEmpty());
    for (const auto& row : themes) {
        const auto id = row.toMap().value(QStringLiteral("id")).toString();
        const auto theme = facade.library_show().themes()->theme_map(output, media, id);
        auto style = theme.value(QStringLiteral("style")).toMap();
        style.insert(QStringLiteral("live_signal_loss"), loss);
        REQUIRE(facade.library_show().themes()
                    ->update_theme(output, media, id, theme.value(QStringLiteral("name")).toString(),
                                   seventhslide::app::to_json(QVariant(style)), {})
                    .isEmpty());
    }
}

} // namespace

TEST_CASE("A live source shown clear paints nothing, so the stack beneath shows", "[live][render]")
{
    seventhslide::test::ensure_qt_application();
    namespace scene = seventhslide::scene;
    namespace render = seventhslide::render;
    using render::ScenePresentation;
    QImage square(100, 100, QImage::Format_RGB32);
    square.fill(Qt::green);
    const render::SourceFrames sending{{"ndi:CAM", {square, {}}}};
    // Lost: its last picture kept, for a theme that holds it.
    const render::SourceFrames lost{{"ndi:CAM", {square, {}, /*lost=*/true}}};

    // The lowest stack, its theme holding a lost source: its last picture over
    // black.
    const scene::SceneFrame holds = camera_frame("ndi:CAM", /*clear=*/false);
    QImage out = keyed(ScenePresentation::still(holds), lost);
    CHECK(out.pixelColor(144, 54) == QColor(Qt::green));
    CHECK(out.pixelColor(40, 54) == QColor(Qt::black));
    CHECK_FALSE(render::live_shown_clear(holds, &lost));

    // Its theme letting go: sending, as ever; lost, nothing at all for a
    // keyed output.
    const scene::SceneFrame alone = camera_frame("ndi:CAM");
    CHECK_FALSE(render::live_shown_clear(alone, &sending));
    CHECK(render::live_shown_clear(alone, &lost));
    out = keyed(ScenePresentation::still(alone), sending);
    CHECK(out.pixelColor(144, 54) == QColor(Qt::green));
    CHECK(out.pixelColor(40, 54) == QColor(Qt::black));
    out = keyed(ScenePresentation::still(alone), lost);
    CHECK(out.pixelColor(144, 54).alpha() == 0);
    CHECK(out.pixelColor(40, 54).alpha() == 0);
    // Lost before any picture came: the same.
    const render::SourceFrames never{{"ndi:CAM", {QImage(), {}, /*lost=*/true}}};
    CHECK(keyed(ScenePresentation::still(alone), never).pixelColor(144, 54).alpha() == 0);

    // A stack above another, as the session layers it (no black of its own
    // round the Video area): its picture over its plate hides what is
    // beneath there; shown clear, what is beneath shows there too.
    scene::SceneFrame below;
    below.mode = scene::SceneMode::Empty;
    below.background.type = seventhslide::layout::BackgroundType::Color;
    below.background.color = "#ff0000";
    scene::SceneFrame above = camera_frame("ndi:CAM");
    above.background = scene::SceneBackground{};
    above.stacked_below.push_back(scene::share_frame(below));
    out = keyed(ScenePresentation::still(above), sending);
    CHECK(out.pixelColor(144, 54) == QColor(Qt::green));
    CHECK(out.pixelColor(40, 54) == QColor(Qt::red));
    out = keyed(ScenePresentation::still(above), lost);
    CHECK(out.pixelColor(144, 54) == QColor(Qt::red));
    CHECK(out.pixelColor(40, 54) == QColor(Qt::red));
    // With black of its own, it hides what is beneath until it is shown clear.
    // At the canvas's own size, where what is hidden is not painted at all.
    const QSize full(1920, 1080);
    above.background = alone.background;
    CHECK(keyed(ScenePresentation::still(above), sending, full).pixelColor(400, 540)
          == QColor(Qt::black));
    CHECK(keyed(ScenePresentation::still(above), lost, full).pixelColor(400, 540)
          == QColor(Qt::red));
    // Coming in over it from another shown clear, it hides it only as it comes.
    scene::SceneFrame sends = camera_frame("ndi:OTHER");
    sends.stacked_below = above.stacked_below;
    ScenePresentation coming;
    coming.current = &sends;
    coming.outgoing = &above;
    coming.content_progress = 0.5;
    const render::SourceFrames one_lost{{"ndi:CAM", {square, {}, /*lost=*/true}},
                                        {"ndi:OTHER", {square, {}}}};
    const int red = keyed(coming, one_lost, full).pixelColor(400, 540).red();
    CHECK(red > 50);
    CHECK(red < 205);

    // Its picture and the black behind it alone: the design's other objects
    // stay.
    scene::SceneFrame with_shape = alone;
    scene::SceneObject box;
    box.z = 1;
    box.object.emplace();
    box.object->type = seventhslide::canvas::ObjectType::Shape;
    box.object->shape_kind = seventhslide::geom::ShapeKind::Rectangle;
    box.object->x = 0;
    box.object->y = 0;
    box.object->w = 960;
    box.object->h = 1080;
    box.object->fill.color = "#ffff00";
    with_shape.objects.push_back(box);
    out = keyed(ScenePresentation::still(with_shape), lost);
    CHECK(out.pixelColor(40, 54) == QColor(Qt::yellow));
    CHECK(out.pixelColor(144, 54).alpha() == 0);

    // Lost is a change of what it shows, the picture the same.
    CHECK(render::source_shown_key(lost, "ndi:CAM") != render::source_shown_key(sending, "ndi:CAM"));
    CHECK(render::source_shown_key(never, "ndi:CAM") != render::source_shown_key({}, "ndi:CAM"));
}

TEST_CASE("The black behind a live source shown clear comes and goes with the change",
          "[live][render]")
{
    seventhslide::test::ensure_qt_application();
    namespace scene = seventhslide::scene;
    namespace render = seventhslide::render;
    QImage square(100, 100, QImage::Format_RGB32);
    square.fill(Qt::green);
    // Camera A lost; camera B sending. Both frames' themes let go of a lost
    // source.
    const render::SourceFrames frames{{"ndi:A", {square, {}, /*lost=*/true}},
                                      {"ndi:B", {square, {}}}};
    const scene::SceneFrame a = camera_frame("ndi:A");
    const scene::SceneFrame b = camera_frame("ndi:B");
    // Left of the Video area: only the background paints there.
    const auto black_at = [&](const render::ScenePresentation& pres) {
        return keyed(pres, frames).pixelColor(40, 54).alpha();
    };

    // Taken from A to B, half way: the black (the same background on both
    // sides) comes in with B rather than all at once.
    render::ScenePresentation take;
    take.current = &b;
    take.outgoing = &a;
    take.content_progress = 0.5;
    const int halfway = black_at(take);
    CHECK(halfway > 0);
    CHECK(halfway < 255);
    // And back from B to A: it goes with B.
    take.current = &a;
    take.outgoing = &b;
    CHECK(black_at(take) > 0);
    CHECK(black_at(take) < 255);
    // Neither shown clear: the black stays, whole.
    const render::SourceFrames sending{{"ndi:A", {square, {}}}, {"ndi:B", {square, {}}}};
    CHECK(keyed(take, sending).pixelColor(40, 54) == QColor(Qt::black));
    // A lost, but its frame's theme holds it: the same.
    const scene::SceneFrame a_held = camera_frame("ndi:A", /*clear=*/false);
    take.current = &a_held;
    CHECK(keyed(take, frames).pixelColor(40, 54) == QColor(Qt::black));

    // A lost all along, held on one side and clear on the other (its theme
    // changed): its picture and its black go together, not the picture first.
    take.current = &a;
    take.outgoing = &a_held;
    take.content_progress = 0.02;
    QImage going = keyed(take, frames);
    CHECK(going.pixelColor(144, 54).green() > 200);
    CHECK(going.pixelColor(40, 54).alpha() > 200);
    take.content_progress = 0.98;
    going = keyed(take, frames);
    CHECK(going.pixelColor(144, 54).alpha() < 50);
    CHECK(going.pixelColor(40, 54).alpha() < 50);

    // A background fade outlasting the change from A to a slide with none:
    // A's black, going out after A's frame has, is still A's, and shows
    // nothing while A is lost.
    scene::SceneFrame slide;
    slide.mode = scene::SceneMode::Empty;
    const scene::SceneBackground black = a.background;
    render::ScenePresentation fade;
    fade.current = &slide;
    fade.background_outgoing = &black;
    fade.background_progress = 0.5;
    fade.background_outgoing_live = "ndi:A";
    CHECK(black_at(fade) == 0);
    // Another frame's black fades out as ever.
    fade.background_outgoing_live = {};
    CHECK(black_at(fade) > 0);
}

TEST_CASE("An output repaints as its live source is lost, its picture the same", "[live][render]")
{
    seventhslide::test::ensure_qt_application();
    namespace render = seventhslide::render;
    namespace scene = seventhslide::scene;
    QImage square(100, 100, QImage::Format_RGB32);
    square.fill(Qt::green);
    const render::SourceFrames sending{{"ndi:CAM", {square, {}}}};
    const render::SourceFrames lost{{"ndi:CAM", {square, {}, /*lost=*/true}}};
    const auto alpha = [](render::ScenePresenter& presenter) {
        return presenter.surface(QSize(192, 108), QColor(Qt::transparent)).pixelColor(40, 54).alpha();
    };

    scene::SceneFrame camera = camera_frame("ndi:CAM");
    render::ScenePresenter presenter;
    presenter.present(scene::share_frame(camera));
    presenter.set_source_frames(sending);
    REQUIRE(alpha(presenter) == 255);
    auto before = presenter.revision();
    presenter.set_source_frames(lost);
    CHECK(presenter.revision() > before);
    CHECK(alpha(presenter) == 0);
    before = presenter.revision();
    presenter.set_source_frames(sending);
    CHECK(presenter.revision() > before);
    CHECK(alpha(presenter) == 255);

    // Frozen, it holds what it showed; thawed, it shows what it is now.
    camera.is_frozen = true;
    presenter.present(scene::share_frame(camera));
    presenter.set_source_frames(lost);
    CHECK(alpha(presenter) == 255);
    camera.is_frozen = false;
    presenter.present(scene::share_frame(camera));
    CHECK(alpha(presenter) == 0);

    // Off to a slide with no background, fading: the black that was not
    // showing does not come back to fade out. It does for a theme that holds.
    for (const bool clear : {true, false}) {
        render::ScenePresenter fading;
        fading.present(scene::share_frame(camera_frame("ndi:CAM", clear)));
        fading.set_source_frames(lost);
        scene::SceneFrame slide;
        slide.mode = scene::SceneMode::Song;
        slide.background_transition = seventhslide::model::transition_from_fade(true, 500);
        fading.present(scene::share_frame(slide));
        REQUIRE(fading.is_fading());
        fading.set_fade_progress_for_test(0.5);
        CHECK((alpha(fading) == 0) == clear);
    }
}

TEST_CASE("A live source shown clear stays clear on its output through a cut away",
          "[app][live][theme]")
{
    MemoryFacade facade;
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    FakeLiveReceivers receivers{facade};
    const auto main = QString::fromStdString(facade.library_show().session().primary_output()->name);
    const auto out_id = QString::fromStdString(facade.library_show().session().primary_output()->id);
    set_signal_loss(facade, main, QStringLiteral("clear"));
    auto* presenter = host.hold_presenter(out_id);
    // As a destination over nothing has it (a keyed output).
    const auto shown = [&] {
        return centre(presenter->surface(QSize(160, 90), QColor(Qt::transparent)));
    };

    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("CAM"),
                                                         /*live=*/true));
    auto* camera = receivers.last();
    camera->draw(QColor(Qt::blue));
    QCoreApplication::processEvents();  // the present pass the play queued
    presenter->settle();
    REQUIRE(shown() == QColor(Qt::blue));
    camera->lose();
    REQUIRE(shown().alpha() == 0);
    camera->draw(QColor(Qt::green));
    REQUIRE(shown() == QColor(Qt::green));
    camera->lose();
    REQUIRE(shown().alpha() == 0);

    // Cleared: what each repaint shows until the stack's new frame comes, as
    // a destination takes it (after the change that asked for it).
    const std::string key = "ndi:CAM";
    std::vector<int> alphas;
    QObject destination;
    const auto watch = presenter->watch([&] {
        QMetaObject::invokeMethod(
            &destination, [&] { alphas.push_back(shown().alpha()); }, Qt::QueuedConnection);
    });
    REQUIRE(facade.library_show().stacks()->clearStack(facade.library_show().stacks()->focusedStackId()).isEmpty());
    CHECK(receivers.running() == 0);
    CHECK(facade.library_show().live_sources()->output_frames().contains(key));
    QCoreApplication::processEvents();
    REQUIRE(presenter->current_frame() != nullptr);
    CHECK_FALSE(presenter->current_frame()->live.has_value());
    alphas.push_back(shown().alpha());
    for (const int alpha : alphas) {
        CHECK(alpha == 0);
    }
    // Then let go of.
    CHECK(QTest::qWaitFor([&] { return facade.library_show().live_sources()->output_frames().empty(); }, 3000));
}

namespace {

/// The colour in the middle of the first output.
QColor shown_on_main(SessionFacade& facade)
{
    auto& show = facade.library_show();
    const auto id = QString::fromStdString(show.session().primary_output()->id);
    return centre(show.outputPreviews()->render_output_preview(id, QSize(160, 90)));
}

}  // namespace

TEST_CASE("A live source whose signal is lost holds its last picture, or shows clear by its theme",
          "[app][live][theme]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("CAM"),
                                                         /*live=*/true));
    REQUIRE(receivers.running() == 1);
    auto* camera = receivers.last();
    camera->draw(QColor(Qt::blue));
    auto* sources = facade.library_show().live_sources();
    const std::string key = "ndi:CAM";
    const auto main = QString::fromStdString(facade.library_show().session().primary_output()->name);
    const auto shown = [&] { return shown_on_main(facade); };
    REQUIRE(shown() == QColor(Qt::blue));
    // The theme's choice is on the live source's frame.
    const auto clear_when_lost = [&] {
        const auto frames = facade.library_show().session().scene_frames();
        REQUIRE_FALSE(frames.empty());
        REQUIRE(frames[0].live.has_value());
        return frames[0].live->clear_when_lost;
    };
    CHECK_FALSE(clear_when_lost());

    // Held, as a theme is made: lost, its last picture stays, marked lost.
    camera->lose();
    CHECK(facade.library_show().program()->liveSourceLost());
    REQUIRE(sources->output_frames().contains(key));
    CHECK(sources->output_frames().at(key).lost);
    CHECK(shown() == QColor(Qt::blue));
    // The Controller holds it whatever the outputs do, its rim saying lost.
    auto& show = facade.library_show();
    CHECK(show.outputPreviews()->live_source_frame(show.program()->live_source_key()).size()
          == QSize(1280, 720));

    // The theme set to let go of it while it is lost: the output does at once.
    set_signal_loss(facade, main, QStringLiteral("clear"));
    CHECK(clear_when_lost());
    CHECK(shown() != QColor(Qt::blue));

    // It sends again: back, and no longer lost.
    camera->draw(QColor(Qt::green));
    CHECK_FALSE(sources->output_frames().at(key).lost);
    CHECK(shown() == QColor(Qt::green));

    // Lost again, it goes as it is lost; the theme holding it again, its last
    // picture comes back.
    camera->lose();
    CHECK(shown() != QColor(Qt::green));
    set_signal_loss(facade, main, QStringLiteral("hold"));
    CHECK(shown() == QColor(Qt::green));
}

TEST_CASE("Each output's theme says what a lost live source shows there", "[app][live][theme]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    const auto created = facade.library_show().outputSettings()->createOutput(QStringLiteral("Stream"));
    REQUIRE_FALSE(created.contains(QStringLiteral("error")));
    const auto main = QString::fromStdString(facade.library_show().session().primary_output()->name);
    const auto output_id = [&](const QString& name) {
        return facade.library_show().outputSettings()->getOutputSettings(name).value(QStringLiteral("id")).toString();
    };
    const auto shown = [&](const QString& name) {
        return centre(facade.library_show().outputPreviews()->render_output_preview(output_id(name), QSize(160, 90)));
    };
    // The stream lets go of a lost source; the room holds it.
    set_signal_loss(facade, QStringLiteral("Stream"), QStringLiteral("clear"));

    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("CAM"),
                                                         /*live=*/true));
    auto* camera = receivers.last();
    camera->draw(QColor(Qt::blue));
    REQUIRE(shown(main) == QColor(Qt::blue));
    REQUIRE(shown(QStringLiteral("Stream")) == QColor(Qt::blue));

    // One camera lost, received once: each output as its theme says.
    camera->lose();
    CHECK(receivers.running() == 1);
    CHECK(shown(main) == QColor(Qt::blue));
    CHECK(shown(QStringLiteral("Stream")) != QColor(Qt::blue));
    camera->draw(QColor(Qt::green));
    CHECK(shown(main) == QColor(Qt::green));
    CHECK(shown(QStringLiteral("Stream")) == QColor(Qt::green));
}

TEST_CASE("A live source shown clear lets the stack beneath it show on the outputs",
          "[app][live][theme]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Upper")).isEmpty());
    // The first stack is beneath the one added after it.
    const auto lower = QString::fromStdString(facade.library_show().session().stack_defs().front().id);
    const auto upper = QString::fromStdString(facade.library_show().session().stack_defs().back().id);
    REQUIRE(lower != upper);

    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("WIDE"),
                                                         /*live=*/true, lower));
    auto* wide = receivers.last();
    wide->draw(QColor(Qt::blue));
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("CLOSE"),
                                                         /*live=*/true, upper));
    REQUIRE(receivers.running() == 2);
    auto* close = receivers.last();
    REQUIRE(close != wide);
    close->draw(QColor(Qt::green));
    REQUIRE(facade.library_show().session().occupied_stacks().size() == 2);
    const auto shown = [&] { return shown_on_main(facade); };
    REQUIRE(shown() == QColor(Qt::green));

    // Held: the upper camera's last picture still covers the lower one.
    close->lose();
    CHECK(shown() == QColor(Qt::green));

    // Clear: the lower camera shows through, until the upper one sends again.
    set_signal_loss(facade, QString::fromStdString(facade.library_show().session().primary_output()->name),
                    QStringLiteral("clear"));
    CHECK(shown() == QColor(Qt::blue));
    close->draw(QColor(Qt::yellow));
    CHECK(shown() == QColor(Qt::yellow));
}

TEST_CASE("The Live tab lists the sources found, by name", "[app][live]")
{
    MemoryFacade facade;
    auto* live = facade.liveLibrary();
    std::vector<LiveSource> on_network = two_cameras();
    live->set_finder([&] { return on_network; });
    CHECK(live->unavailable().isEmpty());
    const auto names = [&] {
        QStringList out;
        for (const auto& v : live->sources()) {
            out.push_back(v.toMap().value(QStringLiteral("name")).toString());
        }
        return out;
    };
    CHECK(names() == QStringList{QStringLiteral("STAGE (Camera 1)"), QStringLiteral("STAGE (Camera 2)")});

    // A source gone from the network leaves the list when it is looked at
    // again; looking happens while the tab shows.
    QSignalSpy changed(live, &seventhslide::app::LiveLibraryController::sourcesChanged);
    on_network.pop_back();
    live->refresh();
    CHECK(changed.count() == 1);
    CHECK(names() == QStringList{QStringLiteral("STAGE (Camera 2)")});
    live->refresh();
    CHECK(changed.count() == 1);
    live->setSearching(true);
    CHECK(live->searching());
    live->setSearching(false);

    // As people read names: case aside, numbers by value. Two alike but for
    // case keep their places whichever is found first.
    const auto listed = QStringList{QStringLiteral("altar"), QStringLiteral("Camera 2"), QStringLiteral("camera 10"),
                                    QStringLiteral("Lobby"), QStringLiteral("lobby")};
    on_network = {{"ndi", "camera 10"}, {"ndi", "lobby"}, {"ndi", "Lobby"}, {"ndi", "Camera 2"}, {"ndi", "altar"}};
    live->refresh();
    CHECK(names() == listed);
    std::ranges::reverse(on_network);
    live->refresh();
    CHECK(names() == listed);
}

TEST_CASE("The Live tab takes a still of each source each time it shows", "[app][live]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    auto* live = facade.liveLibrary();
    std::vector<LiveSource> on_network = two_cameras();
    live->set_finder([&] { return on_network; });
    const auto row = [&](const QString& name) {
        for (const auto& v : live->sources()) {
            if (v.toMap().value(QStringLiteral("name")).toString() == name) {
                return v.toMap();
            }
        }
        return QVariantMap{};
    };
    const QString camera1 = QStringLiteral("ndi:STAGE (Camera 1)");

    // Hidden, the tab opens no streams.
    CHECK(live->previews() == 0);
    CHECK(live->thumbnail(camera1).isNull());

    // Showing: a preview stream each, closed as soon as it gives a 16:9
    // still.
    live->setSearching(true);
    // Then each looked at in full, one at a time, for its quality (NDI's
    // preview stream is smaller), closed at its first picture.
    using seventhslide::app::LiveQuality;
    REQUIRE(receivers.made.size() == 4);
    CHECK(receivers.qualities
          == std::vector{LiveQuality::Preview, LiveQuality::Preview, LiveQuality::Full, LiveQuality::Full});
    CHECK(live->previews() == 0);
    CHECK_FALSE(live->measuring());
    CHECK(receivers.running() == 0);
    CHECK(live->thumbnail(camera1).size()
          == QSize(seventhslide::app::LiveLibraryController::k_thumb_w,
                   seventhslide::app::LiveLibraryController::k_thumb_h));
    // Its quality, as it is in full, and frame rate. Its picture came.
    const auto camera = row(QStringLiteral("STAGE (Camera 1)"));
    CHECK(camera.value(QStringLiteral("key")).toString() == camera1);
    CHECK(camera.value(QStringLiteral("detail")).toString() == QStringLiteral("720p, 29.97 fps"));
    CHECK(camera.value(QStringLiteral("signal")).toString() == QStringLiteral("ok"));
    CHECK(row(QStringLiteral("STAGE (Camera 2)")).value(QStringLiteral("signal")).toString()
          == QStringLiteral("ok"));
    CHECK_FALSE(camera.value(QStringLiteral("live")).toBool());
    // Looked at again, it is not taken again.
    live->refresh();
    CHECK(receivers.made.size() == 4);

    // Live: marked, and its quality said from the stream received in full.
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("STAGE (Camera 1)")));
    const auto shown = row(QStringLiteral("STAGE (Camera 1)"));
    CHECK(shown.value(QStringLiteral("live")).toBool());
    CHECK(shown.value(QStringLiteral("detail")).toString()
          == QStringLiteral("720p, 29.97 fps"));
    CHECK_FALSE(row(QStringLiteral("STAGE (Camera 2)")).value(QStringLiteral("live")).toBool());

    // Shown again: stills taken again, the one live from its picture (no
    // second stream), the other from a preview stream.
    live->setSearching(false);
    receivers.last()->draw(QColor(Qt::red));
    live->setSearching(true);
    // The live one, then Camera 2's preview and its look in full.
    CHECK(receivers.made.size() == 7);
    CHECK(live->thumbnail(camera1).pixelColor(160, 90) == QColor(Qt::red));

    // A source gone: its still dropped.
    on_network.pop_back();
    live->refresh();
    CHECK(live->thumbnail(camera1).isNull());

    // Sources with no picture yet keep their preview streams open, at most
    // a limit of them at once.
    live->setSearching(false);
    receivers.on = false;
    on_network.clear();
    for (int i = 0; i < 20; ++i) {
        on_network.push_back({"ndi", "HOST (Camera " + std::to_string(i) + ")"});
    }
    live->setSearching(true);
    CHECK(live->previews() == seventhslide::app::LiveLibraryController::k_max_previews);
    // One with a picture gives its still, and its place goes to the next;
    // it is looked at in full.
    receivers.last()->draw(QColor(Qt::green));
    QTest::qWait(10);
    CHECK(live->previews() == seventhslide::app::LiveLibraryController::k_max_previews);
    CHECK(receivers.made.size() == 7 + 17 + 1);
    CHECK(live->measuring());
    live->setSearching(false);
    CHECK(live->previews() == 0);
    CHECK_FALSE(live->measuring());
}

TEST_CASE("What is known of this computer's cameras is kept while a signage program is open", "[app][live]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers;
    facade.set_live_receiver_factory(receivers.factory());
    auto* live = facade.liveLibrary();
    std::vector<LiveSource> plugged_in{{"device", "Webcam"}, {"decklink", "DeckLink Mini"}};
    live->set_finder([&] { return plugged_in; });
    live->setSearching(true);
    const auto webcam = QStringLiteral("device:Webcam");
    const auto before = live->library_sources();
    REQUIRE(before.size() == 2);
    REQUIRE(before[0].toMap().value(QStringLiteral("signal")).toString() == QStringLiteral("ok"));
    REQUIRE_FALSE(before[0].toMap().value(QStringLiteral("detail")).toString().isEmpty());
    REQUIRE_FALSE(live->thumbnail(webcam).isNull());
    const auto made = receivers.made.size();

    live->set_signage(true);
    CHECK(live->sources().isEmpty());
    CHECK(live->library_sources() == before);
    CHECK_FALSE(live->thumbnail(webcam).isNull());
    SECTION("the program closes")
    {
        live->set_signage(false);
        CHECK(live->sources() == before);
        CHECK(receivers.made.size() == made);
    }
    SECTION("one is unplugged meanwhile")
    {
        plugged_in.erase(plugged_in.begin());
        live->refresh();
        CHECK(live->thumbnail(webcam).isNull());
        CHECK(live->library_sources().size() == 1);
    }
    live->setSearching(false);
}

TEST_CASE("A source lost while it is live is looked at again once it is off", "[app][live]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    auto* live = facade.liveLibrary();
    live->set_finder([] { return std::vector<LiveSource>{{"ndi", "STAGE (Camera 1)"}}; });
    live->setSearching(true);
    const auto signal = [&] {
        return live->sources().value(0).toMap().value(QStringLiteral("signal")).toString();
    };
    CHECK(signal() == QStringLiteral("ok"));

    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("STAGE (Camera 1)")));
    const QPointer<seventhslide::test::FakeLiveReceiver> on_air = receivers.last();
    REQUIRE(on_air != nullptr);
    on_air->lose();
    CHECK(signal() == QStringLiteral("lost"));

    facade.library_show().stacks()->clearAllStacks();
    CHECK(seventhslide::test::wait_until([&] { return signal() == QStringLiteral("ok"); }));
    live->setSearching(false);
}

namespace {

/// A source's thumbnail item, whose picture a test can look at.
class ShownThumb : public seventhslide::app::LiveThumbItem {
public:
    /// The middle of the picture it shows; invalid for none.
    [[nodiscard]] QColor shown() const { return frame().isNull() ? QColor() : centre(frame()); }
};

} // namespace

TEST_CASE("A source's thumbnail is its session's, and follows only the one it holds", "[app][live]")
{
    seventhslide::test::ensure_qt_application();
    FakeLiveReceivers first_receivers;
    FakeLiveReceivers second_receivers;
    // The second's source gives no picture until the test draws one.
    second_receivers.on = false;
    MemoryFacade first;
    first.set_live_receiver_factory(first_receivers.factory());
    auto second = std::make_unique<SessionFacade>();
    REQUIRE(second->open_memory_database());
    second->set_live_receiver_factory(second_receivers.factory());
    const std::vector<LiveSource> camera{LiveSource{"ndi", "STAGE (Camera 1)"}};
    first.liveLibrary()->set_finder([&] { return camera; });
    second->liveLibrary()->set_finder([&] { return camera; });

    ShownThumb thumb;
    thumb.setSourceKey(QStringLiteral("ndi:STAGE (Camera 1)"));
    QSignalSpy changed(&thumb, &seventhslide::app::LiveThumbItem::sessionChanged);
    thumb.setSession(&first);
    CHECK(changed.size() == 1);
    // No still taken yet: nothing shown, and no size.
    CHECK_FALSE(thumb.shown().isValid());
    CHECK(thumb.implicitWidth() == 0);
    // The session's still, as it is taken.
    first.liveLibrary()->setSearching(true);
    CHECK(thumb.shown() == QColor(Qt::blue));
    CHECK(thumb.implicitWidth() == seventhslide::app::LiveLibraryController::k_thumb_w);

    // Another session, with no still of the source yet: none shown, until
    // its own is taken.
    thumb.setSession(second.get());
    CHECK(changed.size() == 2);
    CHECK_FALSE(thumb.shown().isValid());
    second->liveLibrary()->setSearching(true);
    CHECK_FALSE(thumb.shown().isValid());
    REQUIRE(second_receivers.last() != nullptr);
    second_receivers.last()->draw(QColor(Qt::green));
    CHECK(seventhslide::test::wait_until([&] { return thumb.shown() == QColor(Qt::green); }));
    // The first's stills are no longer what it shows.
    first.liveLibrary()->setSearching(false);
    first.liveLibrary()->setSearching(true);
    CHECK(thumb.shown() == QColor(Qt::green));

    // The session going while the item holds it: it lets go of it as it
    // goes, as if set to none, and shows nothing of it.
    second.reset();
    CHECK(thumb.session() == nullptr);
    CHECK(changed.size() == 3);
    CHECK_FALSE(thumb.shown().isValid());
    thumb.setSourceKey(QStringLiteral("ndi:STAGE (Camera 2)"));
    CHECK_FALSE(thumb.shown().isValid());
    CHECK(thumb.implicitWidth() == 0);
    // And it takes another.
    thumb.setSourceKey(QStringLiteral("ndi:STAGE (Camera 1)"));
    thumb.setSession(&first);
    CHECK(thumb.shown() == QColor(Qt::blue));
}

TEST_CASE("A capture device's preview stream lets go of it before it goes live", "[app][live]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    receivers.on = false;
    auto* live = facade.liveLibrary();
    live->set_finder([] { return std::vector<LiveSource>{{"device", "Webcam"}}; });
    live->setSearching(true);
    REQUIRE(live->previews() == 1);
    QPointer<seventhslide::test::FakeLiveReceiver> preview = receivers.last();

    // When the outputs' receiver is made, the preview's is gone already.
    bool preview_open_then = true;
    auto factory = receivers.factory();
    facade.set_live_receiver_factory([&](const LiveSource& source, seventhslide::app::LiveQuality quality) {
        if (quality == seventhslide::app::LiveQuality::Full) {
            preview_open_then = !preview.isNull();
        }
        return factory(source, quality);
    });
    REQUIRE(live->previews() == 1);
    preview = receivers.last();
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("device"), QStringLiteral("Webcam")));
    CHECK_FALSE(preview_open_then);
    CHECK(live->previews() == 0);
    // Its still, once it has a picture, is of that.
    receivers.last()->draw(QColor(Qt::blue));
    QTest::qWait(10);
    CHECK(live->thumbnail(QStringLiteral("device:Webcam")).pixelColor(160, 90) == QColor(Qt::blue));
    CHECK(live->previews() == 0);
    live->setSearching(false);
}

TEST_CASE("A capture device's quality is its preview stream's", "[app][live]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    auto* live = facade.liveLibrary();
    live->set_finder([] { return std::vector<LiveSource>{{"device", "Webcam"}}; });
    live->setSearching(true);
    // A device opens in full for its preview too: not looked at again.
    CHECK(receivers.made.size() == 1);
    CHECK_FALSE(live->measuring());
    // (The fake's preview is smaller, as NDI's is.)
    CHECK(live->sources().value(0).toMap().value(QStringLiteral("detail")).toString()
          == QStringLiteral("360p, 29.97 fps"));
    live->setSearching(false);
}

TEST_CASE("The Live tab looks for sources off the GUI thread", "[app][live]")
{
    MemoryFacade facade;
    auto* live = facade.liveLibrary();
    std::atomic<bool> on_gui{true};
    live->set_finder(
        [&] {
            on_gui = QThread::currentThread() == qApp->thread();
            return two_cameras();
        },
        true);
    CHECK(live->scanning());
    QDeadlineTimer deadline(5000);
    while (live->sources().size() < 2) {
        REQUIRE_FALSE(deadline.hasExpired());
        QTest::qWait(5);
    }
    CHECK_FALSE(on_gui);
    CHECK_FALSE(live->scanning());
    // A stream saved shows at once, without waiting for a search.
    REQUIRE(live->saveStream({}, {}, QStringLiteral("srt://stage.local:9000")).contains(QStringLiteral("key")));
    CHECK(live->sources().size() == 3);
}

TEST_CASE("A search for sources that fails is said, and the next one looks again", "[app][live]")
{
    MemoryFacade facade;
    auto* live = facade.liveLibrary();
    QSignalSpy errors(live, &seventhslide::app::LiveLibraryController::errorOccurred);
    std::atomic<int> searches{0};
    live->set_finder(
        [&] {
            if (++searches == 1) {
                throw std::runtime_error("no network");
            }
            return two_cameras();
        },
        true);
    REQUIRE(seventhslide::test::wait_until([&] { return !live->scanning(); }, 5000));
    CHECK(errors.count() == 1);
    CHECK(live->sources().size() == 0);
    live->refresh();
    REQUIRE(seventhslide::test::wait_until([&] { return !live->scanning(); }, 5000));
    CHECK(errors.count() == 1);
    CHECK(live->sources().size() == 2);
}

TEST_CASE("The Live tab looks again on the thread it looked on", "[app][live]")
{
    MemoryFacade facade;
    auto* live = facade.liveLibrary();
    // A thread's first search finds its mark unset: each new thread counts.
    std::atomic<int> threads{0};
    std::atomic<int> searches{0};
    live->set_finder(
        [&] {
            static thread_local bool counted = false;
            if (!counted) {
                counted = true;
                ++threads;
            }
            ++searches;
            return two_cameras();
        },
        true);
    for (int i = 1; i <= 5; ++i) {
        REQUIRE(seventhslide::test::wait_until([&] { return !live->scanning() && searches == i; }, 5000));
        if (i < 5) {
            live->refresh();
        }
    }
    CHECK(threads == 1);
}

namespace {

/// A well's picture of a live source, which a test can look at.
class ShownSource : public seventhslide::app::LiveSourceItem {
public:
    /// The middle of the picture it shows; invalid for none.
    [[nodiscard]] QColor shown() const { return frame().isNull() ? QColor() : centre(frame()); }
};

} // namespace

TEST_CASE("A live source plays, received once, and shows where its frame does", "[app][live]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    receivers.on = false;

    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("STAGE (Camera 1)")));
    CHECK(facade.library_show().program()->liveSourceMode());
    CHECK(facade.library_show().session().focused_stack().program.content_kind()
          == seventhslide::model::ContentKind::Live);
    CHECK(facade.library_show().program()->live_source_key() == QStringLiteral("ndi:STAGE (Camera 1)"));
    REQUIRE(receivers.running() == 1);
    CHECK(receivers.last()->source_ == LiveSource{"ndi", "STAGE (Camera 1)"});

    // Off the network: black, and the Controller says it is waiting.
    CHECK(shown_on_main(facade) == QColor(Qt::black));
    CHECK(facade.library_show().program()->liveSourceProblem().contains(QStringLiteral("Waiting")));
    ShownSource well;
    well.setShow(&facade.library_show());
    well.setView(facade.library_show().program());
    CHECK_FALSE(well.shown().isValid());

    // On: its picture, in the frame and for the Controller.
    QSignalSpy state(facade.library_show().program(), &seventhslide::app::SideView::liveSourceStateChanged);
    QSignalSpy pictures(facade.library_show().live_sources(), &seventhslide::app::LiveSources::framesChanged);
    receivers.last()->draw(QColor(Qt::blue));
    CHECK(state.count() >= 1);
    CHECK(pictures.count() == 1);
    CHECK(well.shown() == QColor(Qt::blue));
    CHECK(facade.library_show().program()->liveSourceProblem().isEmpty());
    const auto frames = facade.library_show().session().scene_frames();
    REQUIRE_FALSE(frames.empty());
    REQUIRE(frames[0].mode == seventhslide::scene::SceneMode::Live);
    REQUIRE(frames[0].live.has_value());
    CHECK(frames[0].live->area.enabled);  // the default theme's Video area
    CHECK(shown_on_main(facade) == QColor(Qt::blue));
    auto& show = facade.library_show();
    CHECK(show.outputPreviews()->live_source_frame(show.program()->live_source_key()).size()
          == QSize(1280, 720));

    // Played again: the same receiver. Something else on that stack: it stops.
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("STAGE (Camera 1)")));
    CHECK(receivers.made.size() == 1);
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, "a.png", "A");
    REQUIRE(facade.library_show().live()->playImage(QStringLiteral("a.png")));
    CHECK(receivers.running() == 0);
    CHECK(facade.library_show().live_sources()->frames().empty());
}

TEST_CASE("A live source goes into a service and plays from it", "[app][live]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Live svc")) > 0);
    FakeLiveReceivers receivers{facade};

    REQUIRE(add_live_source(*facade.library_show().rundown(), QStringLiteral("ndi"),
                                                     QStringLiteral("STAGE (Camera 2)")));
    CHECK_FALSE(add_live_source(*facade.library_show().rundown(), QStringLiteral("sdi"), QStringLiteral("x")));
    REQUIRE(facade.library_show().rundown()->items()->rowCount() == 1);
    const auto row = facade.library_show().rundown()->items()->index(0);
    CHECK(facade.library_show().rundown()->items()->data(row, seventhslide::app::ServiceItemModel::TitleRole).toString()
          == QStringLiteral("STAGE (Camera 2)"));
    CHECK(facade.library_show().rundown()->items()->data(row, seventhslide::app::ServiceItemModel::ItemTypeRole).toString()
          == QStringLiteral("live"));
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    CHECK(facade.library_show().program()->liveSourceMode());
    REQUIRE(receivers.running() == 1);
    CHECK(receivers.last()->source_.name == "STAGE (Camera 2)");
}

TEST_CASE("A live source's sound plays on the strip of the stack showing it", "[app][live][audio]")
{
    MemoryFacade facade;
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("CAM")));
    const auto stack = facade.library_show().session().focused_stack().id();

    seventhslide::audio::Mixer mixer;
    seventhslide::audio::Routing routing;
    for (const auto& def : facade.library_show().session().stack_defs()) {
        routing.stacks.push_back(def.id);
    }
    routing.outputs.push_back({"leaves-out", routing.stacks, {"live"}});
    routing.outputs.push_back({"carries", routing.stacks});
    mixer.set_routing(routing);
    FakeLiveReceivers receivers;
    seventhslide::app::LiveSources sources(facade.library_show().session(), &mixer);
    sources.set_factory(receivers.factory());
    sources.sync();
    REQUIRE(receivers.running() == 1);
    CHECK(sources.sound_strip("ndi:CAM") == stack);

    std::vector<float> tone(2048 * seventhslide::audio::k_channels, 0.25f);
    for (int i = 0; i < 6; ++i) {
        receivers.last()->sound_.push(tone.data(), 2048, seventhslide::audio::k_sample_rate);
    }
    std::vector<float> listen(seventhslide::audio::k_block_frames * seventhslide::audio::k_channels);
    for (int i = 0; i < 5; ++i) {
        mixer.process(listen.data(), seventhslide::audio::k_block_frames);
    }
    CHECK(mixer.meter(seventhslide::audio::StripKind::Stack, stack).level_db[0] > -20.0f);
    // An output leaving live sources out does not carry it.
    CHECK(std::isinf(mixer.meter(seventhslide::audio::StripKind::Output, "leaves-out").level_db[0]));
    CHECK(mixer.meter(seventhslide::audio::StripKind::Output, "carries").level_db[0] > -20.0f);
}

TEST_CASE("A source cued in Preview is on no output; the take puts the same receiver live",
          "[app][live][preview]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    const auto main = facade.library_show().stacks()->focusedStackId();
    REQUIRE(facade.library_show().stacks()->setStackPreview(main, true).isEmpty());
    const auto stack = main.toStdString();
    auto* sources = facade.library_show().live_sources();
    const std::string one = "ndi:STAGE (Camera 1)";
    const std::string two = "ndi:STAGE (Camera 2)";

    // Live on Main, then the other camera cued beside it.
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("STAGE (Camera 1)"),
                                                         /*live=*/true));
    receivers.last()->draw(QColor(Qt::blue));
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("STAGE (Camera 2)")));
    REQUIRE(facade.library_show().preview()->liveSourceMode());
    REQUIRE(receivers.running() == 2);
    auto* cued = receivers.last();
    cued->draw(QColor(Qt::green));
    // Its picture for the previews alone, at full quality; its sound on the
    // cue strip.
    CHECK(receivers.qualities.back() == seventhslide::app::LiveQuality::Full);
    CHECK(sources->frames().contains(two));
    CHECK_FALSE(sources->output_frames().contains(two));
    CHECK(sources->output_frames().contains(one));
    CHECK(sources->sound_strip(two) == seventhslide::audio::cue_strip_id(stack));
    CHECK(sources->sound_strip(one) == stack);
    CHECK_FALSE(facade.library_show().outputPreviews()->live_source_frame(facade.library_show().preview()->live_source_key()).isNull());

    // Taken with a fade: the same receiver, now on the outputs and the
    // stack's strip; the camera taken off is cued, still received, and on the
    // outputs until the fade is over.
    REQUIRE(facade.library_show().stacks()->transitionWith(main, QStringLiteral("fade"), 400, QString()).isEmpty());
    CHECK(sources->receiver(two) == cued);
    CHECK(receivers.made.size() == 2);
    CHECK(sources->output_frames().contains(two));
    CHECK(sources->sound_strip(two) == stack);
    CHECK(sources->sound_strip(one) == seventhslide::audio::cue_strip_id(stack));
    CHECK(sources->output_frames().contains(one));
    REQUIRE(QTest::qWaitFor([&] { return !sources->output_frames().contains(one); }, 3000));
    CHECK(sources->receiver(one) != nullptr);
    CHECK(sources->frames().contains(one));
}

TEST_CASE("A source live on one stack and cued on another is received once, heard live",
          "[app][live][preview]")
{
    MemoryFacade facade;
    FakeLiveReceivers receivers{facade};
    const auto lobby = new_stack(facade, "Lobby", "info");
    REQUIRE(facade.library_show().stacks()->setStackPreview(lobby, true).isEmpty());
    auto* sources = facade.library_show().live_sources();
    const std::string cam = "ndi:CAM";

    // Cued on Lobby first: heard on Lobby's cue strip.
    facade.library_show().stacks()->armSendTo(lobby);
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("CAM")));
    REQUIRE(receivers.running() == 1);
    CHECK(sources->sound_strip(cam) == seventhslide::audio::cue_strip_id(lobby.toStdString()));
    CHECK(sources->output_frames().empty());

    // Then live on Main: one receiver still, its sound now Main's, its
    // picture on the outputs.
    facade.library_show().stacks()->armSendTo(QStringLiteral("main"));
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), QStringLiteral("CAM")));
    CHECK(receivers.made.size() == 1);
    CHECK(sources->sound_strip(cam) == "main");
    receivers.last()->draw(QColor(Qt::blue));
    CHECK(sources->output_frames().contains(cam));

    // Main cleared: cued on Lobby alone, heard on its cue strip again.
    REQUIRE(facade.library_show().stacks()->clearStack(QStringLiteral("main")).isEmpty());
    CHECK(receivers.running() == 1);
    CHECK(sources->sound_strip(cam) == seventhslide::audio::cue_strip_id(lobby.toStdString()));
}

TEST_CASE("NDI from this machine plays live on the outputs", "[app][live][ndi][receive]")
{
    seventhslide::test::ensure_qt_application();
    if (!seventhslide::render::ndi_receive_available()) {
        SKIP("no NDI runtime that receives");
    }
    seventhslide::render::NdiSink sink;
    REQUIRE(sink.start(QStringLiteral("SeventhSlide LiveTest"), QSize(320, 180)));
    seventhslide::scene::SceneFrame green;
    green.canvas_width = 320;
    green.canvas_height = 180;
    green.background.type = seventhslide::layout::BackgroundType::Color;
    green.background.color = "#00ff00";
    sink.present(seventhslide::scene::share_frame(green));

    MemoryFacade facade;
    // Found through the Live tab, as the operator would.
    facade.liveLibrary()->setSearching(true);
    QString name;
    (void)seventhslide::test::wait_until([&] {
        for (const auto& v : facade.liveLibrary()->sources()) {
            const auto n = v.toMap().value(QStringLiteral("name")).toString();
            if (n.contains(QStringLiteral("SeventhSlide LiveTest"))) {
                name = n;
            }
        }
        return !name.isEmpty();
    }, 10000);
    facade.liveLibrary()->setSearching(false);
    if (name.isEmpty()) {
        sink.stop();
        SKIP("this machine does not see its own NDI sources (mDNS)");
    }
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("ndi"), name));
    QDeadlineTimer showing(10000);
    QColor seen;
    while (true) {
        seen = shown_on_main(facade);
        if (seen.green() > 230 && seen.red() < 40 && seen.blue() < 40) {
            break;
        }
        INFO("preview centre " << seen.name().toStdString());
        REQUIRE_FALSE(showing.hasExpired());
        QTest::qWait(50);
    }
    CHECK(facade.library_show().program()->liveSourceProblem().isEmpty());
    sink.stop();
}

TEST_CASE("Capture devices are listed after NDI, and one not plugged in is waited for",
          "[app][live]")
{
    MemoryFacade facade;
    auto* live = facade.liveLibrary();
    live->set_finder([] {
        return std::vector<LiveSource>{{"device", "A Webcam"}, {"ndi", "Z (Camera)"}};
    });
    const auto sources = live->sources();
    REQUIRE(sources.size() == 2);
    CHECK(sources[0].toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("ndi"));
    CHECK(sources[0].toMap().value(QStringLiteral("kindLabel")).toString() == QStringLiteral("NDI"));
    CHECK(sources[1].toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("device"));
    CHECK(sources[1].toMap().value(QStringLiteral("kindLabel")).toString() == QStringLiteral("Capture"));

    // The app's own receiver, for a device this computer has not got: once
    // it has looked, it waits for it to be plugged in.
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("device"), QStringLiteral("No Such Webcam 9000")));
    CHECK(facade.library_show().program()->liveSourceMode());
    CHECK(seventhslide::test::wait_until(
        [&] {
            return facade.library_show().program()->liveSourceProblem().contains(
                QStringLiteral("plugged in"));
        },
        10000));
    CHECK(facade.library_show().live_sources()->count() == 1);
}

TEST_CASE("A DeckLink input is listed last, and without Desktop Video says so", "[app][live]")
{
    MemoryFacade facade;
    auto* live = facade.liveLibrary();
    live->set_finder([] {
        return std::vector<LiveSource>{{"decklink", "Card"}, {"device", "Cam"}, {"ndi", "N (1)"}};
    });
    const auto sources = live->sources();
    REQUIRE(sources.size() == 3);
    CHECK(sources[2].toMap().value(QStringLiteral("kindLabel")).toString() == QStringLiteral("DeckLink"));
    if (seventhslide::render::bmd_runtime_available()) {
        SKIP("this machine has Desktop Video");
    }
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("decklink"), QStringLiteral("DeckLink Mini Recorder")));
    CHECK(facade.library_show().program()->liveSourceMode());
    CHECK(facade.library_show().program()->liveSourceProblem() == seventhslide::render::bmd_missing_message());
}

TEST_CASE("A stream's address is one of the kinds a stream has", "[live]")
{
    using seventhslide::model::stream_url_from_text;
    CHECK(stream_url_from_text("  SRT://stage.local:9000?latency=200  ")
          == "srt://stage.local:9000?latency=200");
    CHECK(stream_url_from_text("rtmp://live.example.com/app/key") == "rtmp://live.example.com/app/key");
    CHECK(stream_url_from_text("rtsp://192.168.1.50:554/stream1") == "rtsp://192.168.1.50:554/stream1");
    CHECK(stream_url_from_text("https://example.com/live/index.m3u8")
          == "https://example.com/live/index.m3u8");
    CHECK(stream_url_from_text("udp://@:1234") == "udp://@:1234");
    CHECK_FALSE(stream_url_from_text("example.com/live"));
    CHECK_FALSE(stream_url_from_text("file:///tmp/a.ts"));
    CHECK_FALSE(stream_url_from_text("srt://"));
    CHECK_FALSE(stream_url_from_text("srt://host 9000"));

    // Remembered by its address; named, or by its address.
    const auto data = seventhslide::model::live_item_data({"stream", "Lobby camera", "rtsp://cam/1"});
    const auto stream = seventhslide::model::live_source_from_item_data(data);
    CHECK(stream.url == "rtsp://cam/1");
    CHECK(stream.name == "Lobby camera");
    CHECK(seventhslide::model::live_source_key(stream) == "stream:rtsp://cam/1");
    CHECK(seventhslide::model::live_source_from_item_data({{"kind", "stream"}, {"name", ""}, {"url", "srt://a:1"}})
              .name
          == "srt://a:1");
    CHECK(seventhslide::model::live_source_from_item_data({{"kind", "stream"}, {"name", "x"}, {"url", "ftp://a"}})
              .empty());

    // Shown without what lets someone else send or watch it; read with it.
    using seventhslide::model::stream_display_name;
    const std::string dots = "\u2022\u2022\u2022";
    CHECK(stream_display_name("rtsp://admin:hunter2@192.168.1.50:554/stream1")
          == "rtsp://admin:" + dots + "@192.168.1.50:554/stream1");
    CHECK(stream_display_name("rtsp://viewer@cam.local/live") == "rtsp://viewer@cam.local/live");
    CHECK(stream_display_name("srt://stage.local:9000?latency=200&passphrase=s3cret-phrase")
          == "srt://stage.local:9000?latency=200&passphrase=" + dots);
    CHECK(stream_display_name("rtmp://live.example.com/app/abcd-1234-efgh")
          == "rtmp://live.example.com/app/" + dots);
    CHECK(stream_display_name("rtmp://live.example.com/app") == "rtmp://live.example.com/app");
    CHECK(stream_display_name("https://cdn.example.com/live/index.m3u8?Token=xyz&lang=en#t=5")
          == "https://cdn.example.com/live/index.m3u8?Token=" + dots + "&lang=en");
    CHECK(stream_display_name("udp://@:1234") == "udp://@:1234");
    const auto unnamed = seventhslide::model::live_source_from_item_data(
        {{"kind", "stream"}, {"name", "rtsp://u:p@cam/1"}, {"url", "rtsp://u:p@cam/1"}});
    CHECK(unnamed.name == "rtsp://u:" + dots + "@cam/1");
    CHECK(unnamed.url == "rtsp://u:p@cam/1");
    // Any address as its name counts as none, the hidden form of one too: the
    // stream dialog hands that back when the address is edited.
    for (const std::string& name :
         {std::string(" RTSP://u:p@CAM/1 "), "rtsp://u:" + dots + "@old-cam/1"}) {
        CHECK(seventhslide::model::live_source_from_item_data(
                  {{"kind", "stream"}, {"name", name}, {"url", "rtsp://u:p@cam/1"}})
              == unnamed);
    }
    // With no name at all, or one that is no text, it is named the same way.
    CHECK(seventhslide::model::live_source_from_item_data({{"kind", "stream"}, {"url", "rtsp://u:p@cam/1"}})
          == unnamed);
    CHECK(seventhslide::model::live_source_from_item_data(
              {{"kind", "stream"}, {"name", 5}, {"url", "rtsp://u:p@cam/1"}})
          == unnamed);
}

TEST_CASE("Streams are added by hand, kept with the library, edited and forgotten",
          "[app][live]")
{
    MemoryFacade facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Streams")) > 0);
    FakeLiveReceivers receivers{facade};
    auto* live = facade.liveLibrary();
    live->set_finder([] { return std::vector<LiveSource>{{"ndi", "STAGE (Camera 1)"}}; });

    CHECK(live->streamUrlFromText(QStringLiteral(" srt://a:1 ")) == QStringLiteral("srt://a:1"));
    CHECK(live->streamUrlFromText(QStringLiteral("nope")).isEmpty());
    CHECK(live->saveStream({}, QStringLiteral("x"), QStringLiteral("nope")).contains(QStringLiteral("error")));
    const auto saved = live->saveStream({}, QStringLiteral("Lobby camera"),
                                        QStringLiteral("rtsp://192.168.1.50/stream1"));
    REQUIRE(saved.value(QStringLiteral("key")).toString()
            == QStringLiteral("stream:rtsp://192.168.1.50/stream1"));
    // The same address twice is refused.
    CHECK(live->saveStream({}, QStringLiteral("Again"), QStringLiteral("rtsp://192.168.1.50/stream1"))
              .contains(QStringLiteral("error")));

    // Listed after the sources found, as a stream; nothing known of it yet.
    const auto sources = live->sources();
    REQUIRE(sources.size() == 2);
    const auto row = sources[1].toMap();
    CHECK(row.value(QStringLiteral("kind")).toString() == QStringLiteral("stream"));
    CHECK(row.value(QStringLiteral("name")).toString() == QStringLiteral("Lobby camera"));
    CHECK(row.value(QStringLiteral("url")).toString() == QStringLiteral("rtsp://192.168.1.50/stream1"));
    CHECK(row.value(QStringLiteral("detail")).toString().isEmpty());
    CHECK(row.value(QStringLiteral("signal")).toString().isEmpty());
    // Kept in the library's settings, so it syncs with it.
    const auto stored = facade.open_library().config()->get_setting("live_streams");
    REQUIRE(stored.has_value());
    CHECK(*stored == nlohmann::json::parse(R"([{"name": "Lobby camera", "url": "rtsp://192.168.1.50/stream1"}])"));

    // Played by its address, under its name; into the service with it.
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("stream"), QStringLiteral("rtsp://192.168.1.50/stream1")));
    const auto& program = facade.library_show().session().focused_stack().program;
    CHECK(seventhslide::model::live_source_from_item_data(program.media().data).name == "Lobby camera");
    REQUIRE(receivers.last() != nullptr);
    CHECK(receivers.last()->source_.url == "rtsp://192.168.1.50/stream1");
    REQUIRE(add_live_source(*facade.library_show().rundown(), QStringLiteral("stream"), QStringLiteral("rtsp://192.168.1.50/stream1")));
    CHECK(rundown_titles(facade).last() == QStringLiteral("Lobby camera"));

    // Renamed and moved; then forgotten (the service keeps its own copy).
    REQUIRE(live->saveStream(QStringLiteral("rtsp://192.168.1.50/stream1"), QStringLiteral("Foyer"),
                             QStringLiteral("rtsp://192.168.1.51/stream1"))
                .contains(QStringLiteral("key")));
    CHECK(live->sources()[1].toMap().value(QStringLiteral("name")).toString() == QStringLiteral("Foyer"));
    CHECK(live->deleteStream(QStringLiteral("rtsp://192.168.1.51/stream1")).isEmpty());
    CHECK_FALSE(live->deleteStream(QStringLiteral("rtsp://192.168.1.51/stream1")).isEmpty());
    CHECK(live->sources().size() == 1);
    CHECK(rundown_titles(facade).last() == QStringLiteral("Lobby camera"));

    // Saved with no name: named by its address, without its password, in
    // the list and the service.
    const QString secret = QStringLiteral("rtsp://admin:hunter2@192.168.1.60/main");
    REQUIRE(live->saveStream({}, {}, secret).contains(QStringLiteral("key")));
    // Another by the same name, which only its password tells apart.
    const QString other = QStringLiteral("rtsp://admin:hunter3@192.168.1.60/main");
    CHECK(live->saveStream({}, {}, other).contains(QStringLiteral("error")));
    CHECK(live->saveStream({}, other, other).contains(QStringLiteral("error")));
    CHECK(live->saveStream({}, QStringLiteral("Other"), other).contains(QStringLiteral("key")));
    REQUIRE(add_live_source(*facade.library_show().rundown(), QStringLiteral("stream"), secret));
    CHECK_FALSE(rundown_titles(facade).last().contains(QStringLiteral("hunter2")));
    for (const auto& v : live->sources()) {
        CHECK_FALSE(v.toMap().value(QStringLiteral("name")).toString().contains(QStringLiteral("hunter2")));
    }
}

TEST_CASE("The sources added by hand are read as they are stored, and entries that name none are passed over",
          "[app][live]")
{
    using nlohmann::json;
    MemoryFacade facade;
    auto* live = facade.liveLibrary();
    live->set_finder([] { return std::vector<LiveSource>{}; });
    live->set_signage(true);
    const auto names = [live](const QString& kind) {
        QStringList out;
        for (const auto& row : live->sources()) {
            if (row.toMap().value(QStringLiteral("kind")).toString() == kind) {
                out << row.toMap().value(QStringLiteral("name")).toString();
            }
        }
        return out;
    };
    auto* config = facade.open_library().config();
    config->set_setting("live_streams", json::parse(R"([
        {"name": "Hall", "url": "srt://hall:9000"},
        {"url": "srt://foyer:9000"},
        {"name": 7, "url": "srt://number:9000"},
        {"name": "Not a stream", "url": "ftp://hall"},
        {"name": "No address"},
        "srt://text:9000",
        null
    ])"));
    config->set_setting("live_device_specific", json::parse(R"([
        {"name": "Stage camera"}, {"name": ""}, {"name": 7}, {}, "Text", null
    ])"));
    live->refresh();
    CHECK(names(QStringLiteral("stream"))
          == QStringList{QStringLiteral("Hall"), QStringLiteral("srt://foyer:9000"),
                         QStringLiteral("srt://number:9000")});
    CHECK(names(QStringLiteral("device_specific")) == QStringList{QStringLiteral("Stage camera")});

    // Written with nothing beside what each is known by.
    REQUIRE(live->addDeviceSpecific(QStringLiteral("Balcony")).contains(QStringLiteral("key")));
    CHECK(config->get_setting("live_device_specific").value()
          == json::parse(R"([{"name": "Stage camera"}, {"name": "Balcony"}])"));
    REQUIRE(live->deleteStream(QStringLiteral("srt://hall:9000")).isEmpty());
    CHECK(config->get_setting("live_streams").value()
          == json::parse(R"([{"name": "srt://foyer:9000", "url": "srt://foyer:9000"},
                             {"name": "srt://number:9000", "url": "srt://number:9000"}])"));
}

TEST_CASE("A stream on this machine plays live on the outputs", "[app][live][ffmpeg][stream]")
{
    seventhslide::test::ensure_qt_application();
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        SKIP("no ffmpeg to send a stream");
    }
    // FFmpeg sends a test picture and tone as MPEG-TS over UDP, here.
    QProcess sender;
    sender.start(ffmpeg, {QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"), QStringLiteral("error"),
                          QStringLiteral("-re"), QStringLiteral("-f"), QStringLiteral("lavfi"),
                          QStringLiteral("-i"), QStringLiteral("testsrc2=size=320x180:rate=25"),
                          QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                          QStringLiteral("sine=frequency=1000:sample_rate=48000"),
                          QStringLiteral("-c:v"), QStringLiteral("mpeg2video"), QStringLiteral("-c:a"),
                          QStringLiteral("mp2"), QStringLiteral("-f"), QStringLiteral("mpegts"),
                          QStringLiteral("udp://127.0.0.1:23999?pkt_size=1316")});
    REQUIRE(sender.waitForStarted(5000));

    MemoryFacade facade;
    auto* live = facade.liveLibrary();
    REQUIRE(live->saveStream({}, QStringLiteral("Here"), QStringLiteral("udp://127.0.0.1:23999"))
                .contains(QStringLiteral("key")));
    REQUIRE(facade.library_show().live()->playLiveSource(QStringLiteral("stream"), QStringLiteral("udp://127.0.0.1:23999")));
    QDeadlineTimer deadline(20000);
    while (facade.library_show().live_sources()->frames().empty()) {
        INFO("problem: " << facade.library_show().program()->liveSourceProblem().toStdString());
        REQUIRE_FALSE(deadline.hasExpired());
        QTest::qWait(50);
    }
    CHECK(facade.library_show().live_sources()->frames().begin()->second.image.size() == QSize(320, 180));
    CHECK(facade.library_show().program()->liveSourceProblem().isEmpty());
    CHECK(shown_on_main(facade) != QColor(Qt::black));
    const auto* receiver = facade.library_show().live_sources()->receiver("stream:udp://127.0.0.1:23999");
    REQUIRE(receiver != nullptr);
    CHECK_FALSE(receiver->lost());
    CHECK_FALSE(facade.library_show().program()->liveSourceLost());
    // The stream's own row: the list also has whatever this computer can
    // capture (a webcam), and that can come first.
    const auto signal = [&] {
        const auto sources = live->sources();
        for (const auto& source : sources) {
            const auto row = source.toMap();
            if (row.value(QStringLiteral("key")).toString() == QStringLiteral("stream:udp://127.0.0.1:23999")) {
                return row.value(QStringLiteral("signal")).toString();
            }
        }
        QStringList keys;
        for (const auto& source : sources) {
            keys << source.toMap().value(QStringLiteral("key")).toString();
        }
        UNSCOPED_INFO("no row for the stream among: " << keys.join(QStringLiteral(", ")).toStdString());
        return QString();
    };
    CHECK(signal() == QStringLiteral("ok"));

    // It stops sending: lost, its last picture kept on the outputs.
    QSignalSpy state(facade.library_show().live_sources(), &seventhslide::app::LiveSources::stateChanged);
    // When the last picture came after the sender was stopped: one that came
    // late was held behind its time by the reader.
    QElapsedTimer stopped;
    stopped.start();
    qint64 last_picture_ms = -1;
    QObject pictures;
    QObject::connect(receiver, &seventhslide::app::LiveReceiver::frameChanged, &pictures,
                     [&] { last_picture_ms = stopped.elapsed(); });
    sender.kill();
    sender.waitForFinished(3000);
    deadline.setRemainingTime(seventhslide::app::k_live_lost_ms + 3000);
    while (!receiver->lost()) {
        INFO("the last picture came " << last_picture_ms << " ms after the sender was stopped");
        REQUIRE_FALSE(deadline.hasExpired());
        QTest::qWait(50);
    }
    CHECK(state.count() >= 1);
    CHECK_FALSE(receiver->frame().isNull());
    CHECK(facade.library_show().program()->liveSourceProblem().isEmpty());
    // The Controller's rim and the Live tab's row say so.
    CHECK(facade.library_show().program()->liveSourceLost());
    CHECK(signal() == QStringLiteral("lost"));
    CHECK(shown_on_main(facade) != QColor(Qt::black));
}

