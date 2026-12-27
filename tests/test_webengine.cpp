// Qt WebEngine's renderer drawing a real page off screen, and that page on an
// output's preview. It needs a display and Qt WebEngine's set-up before the
// application exists, so it runs only when asked:
//
//   SEVENTHSLIDE_TEST_WEBENGINE=1 ./build/bin/seventhslide_tests_app "[webengine]"

#include <catch2/catch_test_macros.hpp>

#ifdef SEVENTHSLIDE_HAS_WEBENGINE

#include "file_test_helpers.hpp"
#include "font_fixtures.hpp"
#include "session_facade_fixture.hpp"
#include "test_wait.hpp"
#include "wav_fixture.hpp"

#include "web_thumbs.hpp"
#include "webengine_renderer.hpp"

#include <seventhslide/audio/audio_format.hpp>
#include <seventhslide/audio/audio_source.hpp>
#include <seventhslide/layout/qt_font_faces.hpp>

#include <QDeadlineTimer>
#include <QFontDatabase>
#include <QTest>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <numbers>

using seventhslide::app::WebRenderer;
using seventhslide::test::wait_until;
using seventhslide::test::write_file;

namespace {

/// Skips the test unless it was asked for.
void need_webengine()
{
    if (!qEnvironmentVariableIsSet("SEVENTHSLIDE_TEST_WEBENGINE")) {
        SKIP("set SEVENTHSLIDE_TEST_WEBENGINE=1 to run");
    }
}

/// A page that is one colour edge to edge.
QString solid_page(const char* css_colour)
{
    return QStringLiteral("data:text/html,<body style='margin:0;background:%1'></body>")
        .arg(QString::fromUtf8(css_colour));
}

/// Waits until ``renderer``'s picture is ``colour`` at ``at``.
void wait_for_colour(const WebRenderer& renderer, const QPoint& at, const QColor& colour)
{
    const auto drawn = [&] {
        const QImage frame = renderer.frame();
        return frame.isNull() ? QColor() : frame.pixelColor(at);
    };
    const bool came = wait_until([&] { return drawn() == colour; });
    INFO("waiting for " << colour.name().toStdString() << " at "
                        << renderer.url().toString().toStdString() << ", page is "
                        << (drawn().isValid() ? drawn().name().toStdString() : "not drawn"));
    REQUIRE(came);
}

/// Presses and lets go of ``button`` at ``at`` on the page.
void click(WebRenderer& renderer, const QPointF& at, Qt::MouseButton button = Qt::LeftButton)
{
    // Each event is made as it is sent: a device's point is shared by its
    // events, so a release made early would turn the press into one.
    {
        QMouseEvent press(QEvent::MouseButtonPress, at, at, at, button, button, {});
        REQUIRE(renderer.send_input(&press));
    }
    QMouseEvent release(QEvent::MouseButtonRelease, at, at, at, button, Qt::NoButton, {});
    REQUIRE(renderer.send_input(&release));
}

} // namespace

TEST_CASE("Qt WebEngine draws a page off screen for the outputs", "[webengine][.]")
{
    need_webengine();

    // The renderer alone: the page's colour at the page's size.
    auto renderer = seventhslide::app::webengine_renderer_factory()();
    renderer->load(QUrl(solid_page("%23ff0000")), QSize(640, 360), 1.0);
    wait_for_colour(*renderer, {320, 180}, Qt::red);
    CHECK(renderer->frame().size() == QSize(640, 360));
    CHECK(renderer->problem().isEmpty());
    CHECK(renderer->frame().format() == QImage::Format_ARGB32_Premultiplied);

    // The right way up: red over blue.
    auto split = seventhslide::app::webengine_renderer_factory()();
    split->load(QUrl(QStringLiteral(
                    "data:text/html,<body style='margin:0'>"
                    "<div style='height:180px;background:%23ff0000'></div>"
                    "<div style='height:180px;background:%230000ff'></div></body>")),
                QSize(640, 360), 1.0);
    wait_for_colour(*split, {320, 90}, Qt::red);
    wait_for_colour(*split, {320, 270}, Qt::blue);

    // Read on demand, a picture is there only when asked for.
    auto thumb = seventhslide::app::webengine_renderer_factory()();
    thumb->set_pictures_on_demand(true);
    thumb->load(QUrl(solid_page("%2300ff00")), QSize(320, 180), 1.0);
    QTest::qWait(500);
    CHECK(thumb->frame().isNull());
    REQUIRE(wait_until([&] {
        return !thumb->picture_now().isNull()
               && thumb->frame().pixelColor(160, 90) == QColor(Qt::green);
    }));

    // A page that cannot load says why.
    auto missing = seventhslide::app::webengine_renderer_factory()();
    missing->load(QUrl(QStringLiteral("file:///nonexistent/seventhslide/page.html")),
                  QSize(320, 180), 1.0);
    REQUIRE(wait_until([&] { return !missing->problem().isEmpty(); }));

    // Through the session: a page from the library, live, shows on the
    // output's preview.
    const seventhslide::test::TempDir dir;
    const auto file = dir.path / "page.html";
    write_file(file, "<body style='margin:0;background:#0000ff'></body>");
    MemoryFacade facade;
    facade.set_web_renderer_factory(seventhslide::app::webengine_renderer_factory());
    const auto saved = facade.webLibrary()->savePage(
        -1, {{QStringLiteral("url"), QString::fromStdString(file.string())},
             {QStringLiteral("width"), 640},
             {QStringLiteral("height"), 360}});
    REQUIRE(saved.contains(QStringLiteral("id")));
    REQUIRE(facade.library_show().live()->playWebPage(saved.value(QStringLiteral("id")).toLongLong()));
    const auto out_id = QString::fromStdString(facade.library_show().session().primary_output()->id);
    REQUIRE(wait_until([&] {
        const QImage preview = finish_preview(
            facade.library_show().outputPreviews()->prepare_output_preview(out_id, QSize(160, 90)));
        return !preview.isNull() && preview.pixelColor(80, 45) == QColor(Qt::blue);
    }));
}

TEST_CASE("Fonts come and go while a page looks for its own", "[webengine][.]")
{
    need_webengine();
    // Each family is a new one, looked for among every font there is. The page
    // turns green after 1000 of them, or 5 seconds where there are many fonts.
    auto renderer = seventhslide::app::webengine_renderer_factory()();
    renderer->load(QUrl(QStringLiteral(
                       "data:text/html,<body style='margin:0;background:red'><p>text</p><script>"
                       "let n=0;const timer=setInterval(()=>{for(let i=0;i<20;++i){"
                       "document.querySelector('p').style.fontFamily='none'+n++;"
                       "document.body.offsetWidth}"
                       "if(n>=1000||performance.now()>5000){"
                       "clearInterval(timer);document.body.style.background='lime'}"
                       "},0)</script></body>")),
                   QSize(320, 180), 1.0);

    const seventhslide::fonts::FontMatch font{
        .path = seventhslide::test::fixture_font("SSFixturePlain-Regular.ttf")};
    const bool looked = wait_until([&] {
        const auto face = seventhslide::layout::QtFontFaces::load_file(font);
        CHECK(QFontDatabase::removeApplicationFont(face.qt_font_id));
        const QImage frame = renderer->frame();
        return !frame.isNull() && frame.pixelColor(300, 170) == QColor(Qt::green);
    });
    INFO("page problem: " << renderer->problem().toStdString());
    CHECK(looked);
}

TEST_CASE("Qt WebEngine's page answers a click, a key and the wheel", "[webengine][.]")
{
    need_webengine();
    // Red; a click turns it green, a key blue, and scrolling (the page is
    // taller than the view) yellow.
    const QString page = QStringLiteral(
        "data:text/html,<body style='margin:0;height:3000px;background:red'>"
        "<script>"
        "onclick=()=>document.body.style.background='lime';"
        "onkeydown=()=>document.body.style.background='blue';"
        "onscroll=()=>document.body.style.background='yellow';"
        "</script></body>");
    auto renderer = seventhslide::app::webengine_renderer_factory()();
    renderer->load(QUrl(page), QSize(1280, 720), 1.0);
    const QPoint at(100, 100);
    const auto wait_for = [&](const QColor& colour) { wait_for_colour(*renderer, at, colour); };
    wait_for(QColor(Qt::red));

    click(*renderer, at);
    wait_for(QColor(0, 255, 0));

    QKeyEvent key(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
    REQUIRE(renderer->send_input(&key));
    wait_for(QColor(Qt::blue));

    QWheelEvent wheel(at, at, QPoint(), QPoint(0, -240), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    REQUIRE(renderer->send_input(&wheel));
    wait_for(QColor(Qt::yellow));
}

TEST_CASE("Qt WebEngine's own pop-ups do not reach the page's picture", "[webengine][.]")
{
    need_webengine();
    // One colour; a click turns it green after an alert.
    const QString page = QStringLiteral(
        "data:text/html,<body style='margin:0;background:red'>"
        "<script>onclick=()=>{alert('hello');document.body.style.background='lime'}</script>"
        "</body>");
    auto renderer = seventhslide::app::webengine_renderer_factory()();
    renderer->load(QUrl(page), QSize(640, 360), 1.0);
    const auto settle_on = [&](const QColor& colour) {
        wait_for_colour(*renderer, {5, 5}, colour);
        QTest::qWait(500);  // time for anything Chromium would draw over it
    };
    const auto uniform = [&](const QColor& colour) {
        const QImage f = renderer->frame();
        for (int y = 0; y < f.height(); y += 8) {
            for (int x = 0; x < f.width(); x += 8) {
                if (f.pixelColor(x, y) != colour) {
                    return false;
                }
            }
        }
        return true;
    };
    settle_on(QColor(Qt::red));

    // A right-click: no menu.
    const QPointF at(320, 180);
    click(*renderer, at, Qt::RightButton);
    QTest::qWait(1000);
    CHECK(uniform(QColor(Qt::red)));

    // An alert: no box, and the page carries on past it.
    click(*renderer, at);
    settle_on(QColor(0, 255, 0));
    CHECK(uniform(QColor(0, 255, 0)));
}

TEST_CASE("Qt WebEngine's pages keep what they store", "[webengine][.]")
{
    need_webengine();
    const seventhslide::test::TempDir dir;
    const auto file = dir.path / "page.html";
    // Red the first time the page is seen; green once it has stored that.
    write_file(file, "<body style='margin:0'><script>"
                     "document.body.style.background = localStorage.getItem('seen') ? 'lime' : 'red';"
                     "localStorage.setItem('seen', '1');</script></body>");
    const auto storage = dir.path / "store";
    const auto factory = seventhslide::app::webengine_renderer_factory(
        QString::fromStdString(storage.string()));
    const auto shows = [&](const QColor& colour) {
        auto renderer = factory();
        renderer->load(QUrl::fromLocalFile(QString::fromStdString(file.string())), QSize(320, 180),
                       1.0);
        wait_for_colour(*renderer, {5, 5}, colour);
    };
    shows(QColor(Qt::red));
    // Another page, later, finds it: one profile, kept on disk.
    shows(QColor(0, 255, 0));
    CHECK(std::filesystem::exists(storage));
    CHECK_FALSE(std::filesystem::is_empty(storage));
}

TEST_CASE("Qt WebEngine's page is heard through its sound, not the speakers", "[webengine][.]")
{
    need_webengine();
    const seventhslide::test::TempDir dir;
    const auto write = [&](const char* name, const char* text) { write_file(dir.path / name, text); };
    // A half-scale 440 Hz tone, ten seconds of 16-bit stereo WAV.
    {
        constexpr int rate = 48000;
        constexpr int frames = rate * 10;
        std::ofstream out(dir.path / "tone.wav", std::ios::binary);
        seventhslide::test::write_wav_header(out, 1, 2, rate, 16, frames * 4);
        for (int i = 0; i < frames; ++i) {
            const auto v = static_cast<std::int16_t>(16384 * std::sin(2 * std::numbers::pi * 440.0 * i / rate));
            const std::int16_t both[] = {v, v};
            out.write(reinterpret_cast<const char*>(both), sizeof both);
        }
    }
    write("synth.html", "<body><script>const c = new AudioContext(); const o = c.createOscillator();"
                        "const g = c.createGain(); g.gain.value = 0.5; o.connect(g);"
                        "g.connect(c.destination); o.start();</script></body>");
    write("player.html", "<body><audio src='tone.wav' autoplay loop></audio></body>");
    write("framed.html", "<body><iframe src='player.html'></iframe></body>");

    write("both.html", "<body><audio src='tone.wav' autoplay loop></audio><script>"
                       "const c = new AudioContext(); const o = c.createOscillator();"
                       "o.frequency.value = 660; const g = c.createGain(); g.gain.value = 0.5;"
                       "o.connect(g); g.connect(c.destination); o.start();</script></body>");

    // The level a page settles at: ``least`` reached, never ``most``.
    const auto heard = [&](const char* page, double least = 0.3, double most = 0.4) {
        auto renderer = seventhslide::app::webengine_renderer_factory()();
        REQUIRE(renderer->sound() != nullptr);
        renderer->load(QUrl::fromLocalFile(QString::fromStdString((dir.path / page).string())),
                       QSize(320, 180), 1.0);
        std::vector<float> block(seventhslide::audio::k_block_frames * seventhslide::audio::k_channels);
        const auto level = [&block] {
            double sum = 0.0;
            for (const float v : block) {
                sum += static_cast<double>(v) * v;
            }
            return std::sqrt(sum / static_cast<double>(block.size()));
        };
        double rms = 0.0;
        QDeadlineTimer deadline(20000);
        // The level of the latest block, until it is that of the tone.
        while (rms < least) {
            REQUIRE_FALSE(deadline.hasExpired());
            QTest::qWait(10);
            renderer->sound()->read(block.data(), seventhslide::audio::k_block_frames);
            rms = level();
        }
        // A half-scale sine: 0.35.
        CHECK(rms < most);
        // And it stays there.
        QTest::qWait(500);
        for (int i = 0; i < 20; ++i) {
            renderer->sound()->read(block.data(), seventhslide::audio::k_block_frames);
        }
        const double settled = level();
        CHECK(settled > least);
        CHECK(settled < most);
    };
    SECTION("Web Audio") { heard("synth.html"); }
    SECTION("an audio element in a frame") { heard("framed.html"); }
    // Two half-scale sines at different pitches, summed: 0.5.
    SECTION("both at once, each its own stream") { heard("both.html", 0.45, 0.55); }
}

TEST_CASE("Qt WebEngine draws a page's thumbnail once it has loaded", "[webengine][.]")
{
    need_webengine();
    const seventhslide::test::TempDir dir;
    write_file(dir.path / "page.html", "<body style='margin:0;background:#00f'></body>");
    seventhslide::app::WebThumbs thumbs([&] { return dir.path / "thumbs"; });
    thumbs.set_factory(seventhslide::app::webengine_renderer_factory());
    const seventhslide::model::WebPage page{
        .url = QUrl::fromLocalFile(QString::fromStdString((dir.path / "page.html").string()))
                   .toString()
                   .toStdString(),
        .width = 1280, .height = 720};
    thumbs.want({page});
    REQUIRE(wait_until([&] { return thumbs.pending() == 0; }, 30000));
    const QImage kept(QString::fromStdString(thumbs.path_of(page).string()));
    REQUIRE_FALSE(kept.isNull());
    CHECK(kept.size() == QSize(512, 288));
    const QColor middle = kept.pixelColor(256, 144);
    CHECK(middle.blue() > 200);
    CHECK(middle.red() < 40);
}

TEST_CASE("Qt WebEngine's page follows its links, and goes back", "[webengine][.]")
{
    need_webengine();
    const seventhslide::test::TempDir dir;
    const auto write = [&](const char* name, const char* text) { write_file(dir.path / name, text); };
    // Each page one link filling it: the next page, then one for a new window.
    write("one.html", "<body style='margin:0'><a href='two.html' style='display:block;"
                      "width:100vw;height:100vh;background:red'></a></body>");
    write("two.html", "<body style='margin:0'><a href='three.html' target='_blank' "
                      "style='display:block;width:100vw;height:100vh;background:lime'></a></body>");
    write("three.html", "<body style='margin:0;background:blue'></body>");
    const auto page = [&](const char* name) {
        return QUrl::fromLocalFile(QString::fromStdString((dir.path / name).string()));
    };
    auto renderer = seventhslide::app::webengine_renderer_factory()();
    QSignalSpy navigated(renderer.get(), &seventhslide::app::WebRenderer::navigated);
    renderer->load(page("one.html"), QSize(320, 180), 1.0);
    const QPoint at(160, 90);
    const auto wait_for = [&](const QColor& colour) { wait_for_colour(*renderer, at, colour); };
    wait_for(QColor(Qt::red));
    CHECK(renderer->url() == page("one.html"));
    CHECK_FALSE(renderer->can_go_back());

    click(*renderer, at);
    wait_for(QColor(0, 255, 0));
    CHECK(renderer->url() == page("two.html"));
    CHECK(renderer->can_go_back());
    CHECK(navigated.count() >= 1);

    // A link to a new window opens in the page itself.
    click(*renderer, at);
    wait_for(QColor(Qt::blue));
    CHECK(renderer->url() == page("three.html"));

    renderer->go_back();
    wait_for(QColor(0, 255, 0));
    CHECK(renderer->url() == page("two.html"));

    // An address gone to (typed in the controller's bar) is a link followed:
    // back comes back from it.
    REQUIRE(renderer->navigate(page("three.html")));
    wait_for(QColor(Qt::blue));
    CHECK(renderer->url() == page("three.html"));
    renderer->go_back();
    wait_for(QColor(0, 255, 0));
    CHECK(renderer->url() == page("two.html"));

    // An address that does not load says so; the next one gone to clears it
    // while it loads.
    REQUIRE(renderer->navigate(page("missing.html")));
    REQUIRE(wait_until([&] { return !renderer->problem().isEmpty(); }));
    REQUIRE(renderer->navigate(page("one.html")));
    CHECK(renderer->problem().isEmpty());
    wait_for(QColor(Qt::red));
    CHECK(renderer->problem().isEmpty());
}

#else

TEST_CASE("Qt WebEngine draws pages for the outputs", "[webengine][.]")
{
    SKIP("built without Qt WebEngine");
}

#endif
