// What an output window's view (PresenterView) costs. Hidden from the default
// run:
//   ./seventhslide_tests_dev "bench: presenter view*"
// Prints what it measures; asserts nothing about speed.

#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "scene_frame_helpers.hpp"
#include "test_wait.hpp"
#include "view_wake_count.hpp"

#include <seventhslide/render/presenter_view.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QImage>
#include <QObject>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <utility>
#include <vector>

using seventhslide::render::PresenterView;
using seventhslide::render::ScenePresenter;
using seventhslide::test::ms_since;
using seventhslide::test::plain_frame;

namespace {

[[nodiscard]] seventhslide::scene::SharedSceneFrame still_frame()
{
    return seventhslide::scene::share_frame(
        plain_frame(seventhslide::scene::SceneMode::Song, 1920, 1080, "#204080"));
}

}  // namespace

TEST_CASE("bench: presenter view while nothing moves", "[.bench]")
{
    // Windows showing a still picture: how often each view is woken, and what
    // a wake costs the window's thread (its timer's event and the look at the
    // presenter that finds nothing new; the system's own wake is not in it).
    std::printf("\npresenter view while nothing moves (2 s, a still picture)\n");
    for (const int count : {1, 4, 16}) {
        ScenePresenter presenter;
        presenter.present(still_frame());
        std::vector<std::unique_ptr<QQuickWindow>> windows;
        std::vector<PresenterView*> views;
        for (int i = 0; i < count; ++i) {
            auto window = std::make_unique<QQuickWindow>();
            window->resize(480, 270);
            auto* view = new PresenterView(window->contentItem());
            view->setSize(QSizeF(480, 270));
            view->set_presenter(&presenter);
            window->show();
            views.push_back(view);
            windows.push_back(std::move(window));
        }
        for (auto& window : windows) {
            REQUIRE(seventhslide::test::wait_until([&] {
                const QImage shown = window->grabWindow();
                return !shown.isNull() && qBlue(shown.pixel(10, 10)) > 100;
            }));
        }
        {
            const seventhslide::test::WakeCount wakes({views.begin(), views.end()});
            const auto start = std::chrono::steady_clock::now();
            seventhslide::test::run_events_for(2000);
            const double seconds = ms_since(start) / 1000.0;
            std::printf("  %2d window(s): %5.1f wakes a second each\n", count,
                        wakes.wakes / seconds / count);
        }

        auto* timer = views.front()->findChild<QTimer*>();
        REQUIRE(timer != nullptr);
        if (timer->isActive()) {
            constexpr int k_wakes = 20000;
            QTimerEvent wake(timer->timerId());
            const auto timing = std::chrono::steady_clock::now();
            for (int i = 0; i < k_wakes; ++i) {
                QCoreApplication::sendEvent(timer, &wake);
            }
            const double us = ms_since(timing) * 1000.0 / k_wakes;
            std::printf("  %2d window(s): %6.3f us a wake\n", count, us);
        }
        for (auto* view : views) {
            view->set_presenter(nullptr);
        }
    }
}

TEST_CASE("bench: presenter view new pictures", "[.bench]")
{
    // A 1080p window showing a video: what each new picture costs its render
    // thread, from synchronising the scene to the end of its rendering, and
    // to the end of the swap (where a driver may do the upload). Through whichever renderer the platform gives: under
    // Xvfb (SEVENTHSLIDE_TEST_WEBENGINE=1 QT_QPA_PLATFORM=xcb xvfb-run -a),
    // OpenGL; offscreen, the software one.
    ScenePresenter presenter;
    auto frame = plain_frame(seventhslide::scene::SceneMode::Video, 1920, 1080, "#000000");
    frame.video = seventhslide::scene::SceneVideoMedia{.source = "content 1",
                                                       .url = "/static/videos/clip.mp4"};
    presenter.present(seventhslide::scene::share_frame(std::move(frame)));
    const auto pictures = seventhslide::test::colored_pictures(QSize(1920, 1080));

    QQuickWindow window;
    window.resize(1920, 1080);
    auto* view = new PresenterView(window.contentItem());
    view->setSize(QSizeF(1920, 1080));
    view->set_presenter(&presenter);
    std::atomic<int> frames{0};
    std::atomic<qint64> render_ns{0};
    std::atomic<qint64> swap_ns{0};
    QElapsedTimer started;  // the render thread's alone
    QObject::connect(&window, &QQuickWindow::beforeSynchronizing, &window,
                     [&] { started.start(); }, Qt::DirectConnection);
    QObject::connect(&window, &QQuickWindow::afterRendering, &window, [&] {
        render_ns += started.nsecsElapsed();
    }, Qt::DirectConnection);
    QObject::connect(&window, &QQuickWindow::frameSwapped, &window, [&] {
        swap_ns += started.nsecsElapsed();
        ++frames;
    }, Qt::DirectConnection);
    window.show();
    REQUIRE(seventhslide::test::wait_until([&] { return frames.load() > 0; }));

    std::size_t next = 0;
    const auto show_next = [&] {
        const int before = frames.load();
        presenter.set_source_frames({{"content 1", {pictures[++next % pictures.size()], {}}}});
        REQUIRE(seventhslide::test::wait_until([&] { return frames.load() > before; }));
    };
    for (int i = 0; i < 10; ++i) {
        show_next();  // warm: the first texture, the shaders, the compositor's buffers
    }
    constexpr int k_pictures = 120;
    const int frames_before = frames.load();
    render_ns = 0;
    swap_ns = 0;
    for (int i = 0; i < k_pictures; ++i) {
        show_next();
    }
    const int rendered = frames.load() - frames_before;
    std::printf("\npresenter view new pictures (1080p, %s)\n",
                window.rendererInterface()->graphicsApi() == QSGRendererInterface::Software
                    ? "software"
                    : "graphics API");
    std::printf("  %d frames for %d pictures, a frame's render thread: %8.3f ms to rendered, "
                "%8.3f ms to swapped\n",
                rendered, k_pictures,
                static_cast<double>(render_ns.load()) / 1e6 / std::max(1, rendered),
                static_cast<double>(swap_ns.load()) / 1e6 / std::max(1, rendered));
    view->set_presenter(nullptr);
}
