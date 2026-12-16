#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/media/media_player.hpp>
#include <seventhslide/render/mpv_media_player.hpp>
#include <seventhslide/render/video_painter.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QTest>
#include <QThread>

#include <chrono>
#include <cmath>
#include <fstream>
#include <string>

#ifdef __linux__
#include <sys/resource.h>
#endif

using seventhslide::media::format_video_countdown;
using seventhslide::render::MpvMediaPlayer;
using seventhslide::render::paint_video_media;
using seventhslide::render::video_area_rect;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::scene::SceneVideoMedia;

using seventhslide::test::nearly_rgb;
using namespace std::chrono_literals;

TEST_CASE("format_video_countdown counts down with a minus sign", "[media]")
{
    REQUIRE(format_video_countdown(10.0, 70.0) == "-01:00");
    REQUIRE(format_video_countdown(65.0, 70.0) == "-00:05");
    REQUIRE(format_video_countdown(0.0, 0.0).empty());
    REQUIRE(format_video_countdown(5.0, -1.0).empty());
}

TEST_CASE("MpvMediaPlayer constructs and idles", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE_FALSE(p.has_media());
    REQUIRE_FALSE(p.is_playing());
    REQUIRE_FALSE(p.load("", false));
}

// mpv leaves the fourth byte of each pixel undefined; the frame handed to
// painters must still be opaque, in the format the painters expect.
TEST_CASE("MpvMediaPlayer frames are opaque premultiplied ARGB", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", true));
    p.play();

    // Before the first frame decodes, mpv clears the target and that black
    // plate is what comes back; wait for the clip itself.
    QImage frame;
    REQUIRE(QTest::qWaitFor([&] {
        frame = p.current_frame();
        return !frame.isNull() && nearly_rgb(frame.pixel(0, 0), 0x33, 0x66, 0xcc);
    }, 10000));
    REQUIRE(frame.size() == QSize(64, 36));
    REQUIRE(frame.format() == QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < frame.height(); ++y) {
        for (int x = 0; x < frame.width(); ++x) {
            const QRgb px = frame.pixel(x, y);
            INFO("pixel " << x << "," << y << " = " << std::hex << px);
            REQUIRE(qAlpha(px) == 255);
            REQUIRE(nearly_rgb(px, 0x33, 0x66, 0xcc));
        }
    }

    // The frames after it, drawn into frames no longer held, are as opaque.
    frame = QImage();
    int seen = 0;
    qint64 last = 0;
    bool opaque = true;
    bool premultiplied = true;
    REQUIRE(QTest::qWaitFor([&] {
        const QImage next = p.current_frame();
        if (next.isNull() || next.cacheKey() == last) {
            return false;
        }
        last = next.cacheKey();
        ++seen;
        premultiplied = premultiplied && next.format() == QImage::Format_ARGB32_Premultiplied;
        for (int y = 0; y < next.height(); ++y) {
            for (int x = 0; x < next.width(); ++x) {
                opaque = opaque && qAlpha(next.pixel(x, y)) == 255;
            }
        }
        return seen >= 5;
    }, 10000));
    CHECK(premultiplied);
    CHECK(opaque);
}

namespace {

/// How long ``fn`` took, in milliseconds.
template <typename Fn>
double ms_taken(Fn&& fn)
{
    const auto start = std::chrono::steady_clock::now();
    fn();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

/// How many times this thread has stopped to wait for something (a lock, a
/// reply), not counting the times it was only set aside for another thread.
/// Where that cannot be told, every call counts as one that may have waited.
long waits_so_far()
{
#ifdef __linux__
    rusage usage{};
    getrusage(RUSAGE_THREAD, &usage);
    return usage.ru_nvcsw;
#else
    static long calls = 0;
    return ++calls;
#endif
}

/// Whether waits_so_far() tells a wait from being set aside. Where it does
/// not, a call slowed only because another thread or program had the
/// processor counts the same as one that waited.
#ifdef __linux__
constexpr bool k_waits_told_apart = true;
#else
constexpr bool k_waits_told_apart = false;
#endif

/// The longest a call may take: a wait of 50 ms is one too long. A
/// player's first load is held to it too: it makes the player's mpv core on
/// another thread (making one took 53 to 64 ms on CI's Windows runner, and
/// the first in a program up to 0.6 s on macOS).
constexpr double k_longest_ms = 50.0;

/// Where waits are not told apart, the longest a call set aside on a busy
/// computer is taken to have been (51 to 56 ms on CI's Windows runner, and
/// 66 ms while mpv made the program's first core on its own thread).
/// Slower, it is a wait however it came about: waits on mpv as a file
/// opened took 107 ms and more on macOS.
constexpr double k_longest_set_aside_ms = 100.0;

/// The slowest call timed: which, how long it took, and when it started, in
/// ms from the player's first load.
struct Slowest {
    double ms = 0.0;
    std::string call;
    double at_ms = 0.0;
};

/// The slowest calls of one run, apart: those from the player's first load
/// until a call took its core up, and those after.
struct Run {
    Slowest making_core;
    Slowest after;
    /// The clip went round within the time its calls were timed.
    bool looped = false;
};

/// What a failure says of the slowest call.
std::string describe(const Slowest& slowest)
{
    if (slowest.call.empty()) {
        return "none";
    }
    return slowest.call + ", " + std::to_string(slowest.ms) + " ms at "
           + std::to_string(slowest.at_ms) + " ms";
}

/// Plays a looping clip on a new player as the app does, and loads another
/// file after it, timing every call.
Run time_player_calls()
{
    MpvMediaPlayer p;
    Run run;
    QElapsedTimer since_load;
    bool loaded = false;
    bool core_taken = false;
    // A call counts only if it stopped to wait: on a busy computer one that
    // was set aside for other work can take as long without waiting at all.
    const auto timed = [&](const char* call, auto&& fn) {
        // making_core() is as of the last call: this one may take it up.
        core_taken = core_taken || (loaded && !p.making_core());
        Slowest& into = core_taken ? run.after : run.making_core;
        const double at = static_cast<double>(since_load.nsecsElapsed()) / 1e6;
        const long waits = waits_so_far();
        const double ms = ms_taken(fn);
        if (waits_so_far() != waits && ms > into.ms) {
            into = {ms, call, at};
        }
    };
    // 3 s long, looping.
    since_load.start();
    timed("load", [&] {
        REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/tone_3366cc_64x36_3s_sound_at_500ms.mp4", true));
    });
    loaded = true;
    timed("play", [&] { p.play(); });
    bool sought = false;
    double before = 0.0;
    QElapsedTimer clock;
    clock.start();
    // Until it has gone round and played on a while past where its sound
    // comes in (0.5 s): 4 s at most.
    bool played_on = false;
    while (clock.elapsed() < 4000 && !played_on) {
        // As the playback tick asks.
        double position = 0.0;
        timed("current_frame", [&] { (void)p.current_frame(); });
        timed("position_sec", [&] { position = p.position_sec(); });
        timed("is_playing", [&] { (void)p.is_playing(); });
        timed("clock_running", [&] { (void)p.clock_running(); });
        timed("duration_sec", [&] { (void)p.duration_sec(); });
        timed("frame_rate", [&] { (void)p.frame_rate(); });
        // As the app tells it: lip sync sets the speed every tick, and the
        // session sends play again after each live change.
        timed("set_speed", [&] { p.set_speed(1.0); });
        timed("play again", [&] { p.play(); });
        // Gone round by a tick before, and since played on.
        played_on = run.looped && position > 1.0;
        // Past the 2 s sought to, then back near the start: it has gone round.
        run.looped = run.looped || (before > 2.05 && position < 1.0);
        before = position;
        // Once it plays, so it reaches mpv as a seek, and late in the clip,
        // so it goes round a second later, well within the 4 s.
        if (!sought && clock.elapsed() > 1000 && (position > 0.2 || clock.elapsed() > 2000)) {
            sought = true;
            timed("seek", [&] { p.seek(2.0); });
        }
        QThread::msleep(10);
    }
    timed("pause", [&] { p.pause(); });
    timed("unload", [&] { p.unload(); });
    // A second file, as a looping cue gives way to the next.
    timed("load again", [&] {
        REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", false));
    });
    timed("unload again", [&] { p.unload(); });
    return run;
}

}  // namespace

// The window's thread asks the player on every tick and paints every output:
// a call that waits for mpv freezes them all. mpv's core is busy
// as a file opens, after a seek, and as a looping clip goes round.
TEST_CASE("No player call waits on mpv while a video starts, seeks or loops", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    // No mpv warmed up first: run alone, the first run's core is the
    // program's first, which takes mpv longest to make.
    const Run first = time_player_calls();
    INFO("until the core was taken up: " << describe(first.making_core));
    INFO("after: " << describe(first.after));
    CHECK(first.looped);
    const Slowest& slowest = first.making_core.ms > first.after.ms ? first.making_core : first.after;
    if (k_waits_told_apart || slowest.ms < k_longest_ms || slowest.ms >= k_longest_set_aside_ms) {
        CHECK(first.making_core.ms < k_longest_ms);
        CHECK(first.after.ms < k_longest_ms);
        return;
    }
    // Where waits are not told apart, a call a little too slow may have
    // been set aside, which seldom happens twice: a new player plays it all
    // again, and fails if a call is too slow there too. A call set aside
    // while mpv's thread makes the program's first core, busy on the
    // processor, counts the same. A wait the player causes on every run
    // still fails, as making each core on the calling thread would; one it
    // causes only sometimes is caught here less often than on Linux, which
    // needs no second run, and one of 50 to 100 ms that only the program's
    // first core causes is caught on Linux alone.
    WARN("A call was slow (" << describe(slowest) << "); timing every call again");
    const Run again = time_player_calls();
    INFO("again, until the core was taken up: " << describe(again.making_core));
    INFO("again, after: " << describe(again.after));
    CHECK(again.looped);
    CHECK(again.making_core.ms < k_longest_ms);
    CHECK(again.after.ms < k_longest_ms);
}

TEST_CASE("A player loaded at a place starts there, and loops round to the file's start",
          "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false, 8.0));
    // It stands there at once, and plays on from there.
    CHECK(p.position_sec() == Catch::Approx(8.0).margin(0.05));
    p.play();
    REQUIRE(QTest::qWaitFor([&] {
        (void)p.current_frame();
        return p.clock_running() && p.position_sec() > 8.2;
    }, 10000));
    CHECK(p.position_sec() < 10.0);

    // Started part way, a looping file still comes round to its start.
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/tone_3366cc_64x36_3s_sound_at_500ms.mp4",
                   true, 2.0));
    p.play();
    REQUIRE(QTest::qWaitFor([&] {
        (void)p.current_frame();
        return p.clock_running() && p.position_sec() > 2.2;
    }, 10000));
    REQUIRE(QTest::qWaitFor([&] {
        (void)p.current_frame();
        return p.position_sec() < 1.0;
    }, 10000));
}

TEST_CASE("A player answers at once what it was just told", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false));
    CHECK_FALSE(p.is_playing());
    CHECK(p.position_sec() == 0.0);
    p.play();
    CHECK(p.is_playing());
    // Running means the picture moves: mpv stops being idle a moment before
    // its first frame moves, and the sound waits for the picture itself.
    bool ran_still = false;
    REQUIRE(QTest::qWaitFor([&] {
        (void)p.current_frame();
        const bool running = p.clock_running();
        ran_still = ran_still || (running && p.position_sec() == 0.0);
        return running && p.position_sec() > 0.3;
    }, 10000));
    CHECK_FALSE(ran_still);
    CHECK(p.duration_sec() == Catch::Approx(20.0).margin(0.1));
    CHECK(p.frame_rate() > 0.0);

    // A seek is where it was sent at once, and the clock waits for mpv to
    // start again from there.
    p.seek(5.0);
    CHECK(p.position_sec() == Catch::Approx(5.0).margin(0.05));
    CHECK_FALSE(p.clock_running());
    REQUIRE(QTest::qWaitFor([&] {
        (void)p.current_frame();
        return p.clock_running();
    }, 3000));
    CHECK(p.position_sec() >= 5.0);
    CHECK(p.position_sec() < 6.0);

    p.pause();
    CHECK_FALSE(p.is_playing());
    CHECK_FALSE(p.clock_running());
    // mpv plays on until it takes the pause up, then stands.
    const double paused_at = p.position_sec();
    double at = paused_at;
    CHECK(seventhslide::test::settle_while([&] {
        const double now = p.position_sec();
        const bool moved = now != at;
        at = now;
        return moved;
    }, seventhslide::test::scaled(5000)));
    CHECK(at - paused_at < 1.0);
}

TEST_CASE("A file mpv cannot open is not media", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto path = dir.path / "broken.mp4";
    {
        std::ofstream out(path, std::ios::binary);
        for (int i = 0; i < 4096; ++i) {
            out.put(static_cast<char>((i * 7919) % 251));
        }
    }
    MpvMediaPlayer p;
    // The file is there, so loading starts; mpv says later that it failed.
    REQUIRE(p.load(path.string(), false));
    p.play();
    REQUIRE(QTest::qWaitFor([&] { return !p.is_playing() && !p.has_media(); }, 10000));
    CHECK(p.current_frame().isNull());
    CHECK(p.duration_sec() == 0.0);
}

namespace {

/// Pulls frames, as the playback tick does, until ``done`` or ``ms`` pass.
template <typename Fn>
bool plays_until(const MpvMediaPlayer& p, Fn&& done, int ms = 10000)
{
    return QTest::qWaitFor([&] {
        (void)p.current_frame();
        return done();
    }, ms);
}

/// While it lives, no mpv core starts.
struct CoresFail {
    CoresFail() { MpvMediaPlayer::fail_cores_for_tests(true); }
    ~CoresFail() { MpvMediaPlayer::fail_cores_for_tests(false); }
    CoresFail(const CoresFail&) = delete;
    CoresFail& operator=(const CoresFail&) = delete;
};

}  // namespace

// A player's first load returns before its mpv core is made: what it is told
// in the meantime is done, in order, once the core comes.
TEST_CASE("A player told things before its core is made does them in order", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", true, 8.0));
    CHECK(p.making_core());
    CHECK(p.has_media());
    CHECK(p.loop());
    CHECK(p.position_sec() == Catch::Approx(8.0).margin(0.05));
    p.play();
    CHECK(p.is_playing());
    CHECK_FALSE(p.clock_running());
    // Sought before the file opened: it starts there instead.
    p.seek(12.0);
    p.set_speed(2.0);
    CHECK(p.position_sec() == Catch::Approx(12.0).margin(0.05));
    REQUIRE(plays_until(p, [&] { return p.clock_running() && p.position_sec() > 12.2; }));
    CHECK(p.position_sec() < 14.0);
    CHECK_FALSE(p.making_core());
    CHECK(p.duration_sec() == Catch::Approx(20.0).margin(0.1));
    // At twice real time: a second and a half of the file in well under that.
    const double from = p.position_sec();
    QElapsedTimer clock;
    clock.start();
    REQUIRE(plays_until(p, [&] { return p.position_sec() >= from + 1.5; }, 5000));
    CHECK(clock.elapsed() < 1200);
}

TEST_CASE("A player restarted before its core is made plays from the file's start",
          "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false, 8.0));
    p.restart();
    CHECK(p.is_playing());
    CHECK(p.position_sec() == 0.0);
    REQUIRE(plays_until(p, [&] { return p.clock_running() && p.position_sec() > 0.2; }));
    CHECK(p.position_sec() < 3.0);
}

// Nothing need call the player for it to take up its core: mpv's answers
// reach it through the event loop.
TEST_CASE("A player takes up its core with no call to it", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false, 2.0));
    REQUIRE(QTest::qWaitFor([&] { return !p.making_core(); }, 10000));
    // And what waited for it went on: the file opened, paused, at its place.
    REQUIRE(QTest::qWaitFor([&] { return p.duration_sec() > 0.0; }, 10000));
    CHECK(p.duration_sec() == Catch::Approx(20.0).margin(0.1));
    CHECK(p.position_sec() == Catch::Approx(2.0).margin(0.05));
    CHECK_FALSE(p.is_playing());
}

TEST_CASE("A load replaced before the core is made opens only the last file", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false, 8.0));
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/tone_3366cc_64x36_3s_sound_at_500ms.mp4", true,
                   1.0));
    CHECK(p.loop());
    CHECK(p.position_sec() == Catch::Approx(1.0).margin(0.05));
    p.play();
    REQUIRE(plays_until(p, [&] { return p.clock_running() && p.position_sec() > 1.2; }));
    CHECK(p.duration_sec() == Catch::Approx(3.0).margin(0.1));
    CHECK(p.position_sec() < 3.0);
}

TEST_CASE("A player unloaded before its core is made plays nothing", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false));
    p.play();
    p.unload();
    CHECK_FALSE(p.has_media());
    CHECK_FALSE(p.is_playing());
    REQUIRE(QTest::qWaitFor([&] { return !p.making_core(); }, 10000));
    CHECK_FALSE(p.has_media());
    CHECK_FALSE(p.is_playing());
    CHECK(p.current_frame().isNull());
    CHECK(p.duration_sec() == 0.0);
    // Its core is there for the next file, and only that file opens.
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/tone_3366cc_64x36_3s_sound_at_500ms.mp4",
                   false));
    p.play();
    REQUIRE(plays_until(p, [&] {
        const QImage frame = p.current_frame();
        return !frame.isNull() && nearly_rgb(frame.pixel(0, 0), 0x33, 0x66, 0xcc);
    }));
    CHECK(p.duration_sec() == Catch::Approx(3.0).margin(0.1));
}

// The core maker says at once that mpv did not start; the player hears of it
// only at its next call, which is the next load.
TEST_CASE("A load after a core that did not start makes another", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    {
        const CoresFail fail;
        REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", false));
        // No call and no events: the failure waits for the player.
        QThread::msleep(100);
    }
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false));
    CHECK(p.has_media());
    p.play();
    REQUIRE(plays_until(p, [&] { return p.clock_running() && p.position_sec() > 0.2; }));
}

TEST_CASE("A player loads and plays after mpv is warmed up", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer::warm_up();
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false));
    p.play();
    REQUIRE(plays_until(p, [&] { return p.clock_running() && p.position_sec() > 0.2; }));
}

TEST_CASE("A player whose mpv cannot start is not media, and its next load tries again",
          "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    MpvMediaPlayer p;
    {
        const CoresFail fail;
        // The file is there, so loading starts; the core fails later.
        REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", false));
        p.play();
        p.set_speed(1.05);
        REQUIRE(QTest::qWaitFor([&] { return !p.has_media(); }, 10000));
        CHECK_FALSE(p.is_playing());
        CHECK_FALSE(p.clock_running());
        CHECK(p.current_frame().isNull());
    }
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", false));
    p.play();
    REQUIRE(plays_until(p, [&] { return p.clock_running(); }));
    CHECK(p.has_media());
}

// A player can go at any moment, its core still being made among them; the
// next is not held up by it. The program's end waits for the cores still to
// be made for players already gone.
TEST_CASE("A player destroyed while its core is being made goes quietly", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    const auto make_and_drop = [](int count) {
        for (int i = 0; i < count; ++i) {
            MpvMediaPlayer gone;
            REQUIRE(gone.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", true));
            if (i % 3 == 1) {
                gone.play();
            } else if (i % 3 == 2) {
                gone.unload();
            }
        }
    };
    make_and_drop(12);
    {
        // Its core made (as a rule) and not taken up: no call, no events.
        MpvMediaPlayer gone;
        REQUIRE(gone.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", true));
        gone.play();
        QThread::msleep(100);
    }
    // Calls posted for players gone find none, as this one plays.
    MpvMediaPlayer p;
    REQUIRE(p.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", false));
    p.play();
    REQUIRE(plays_until(p, [&] { return p.clock_running() && p.position_sec() > 0.2; }));
    make_and_drop(12);
}

// What the application's end waits for (a Qt post routine): a core made for
// a player that went before taking it up, one whose player went while it was
// being made, and the warm-up's. None is left once it is done.
TEST_CASE("No mpv core is left once the core maker has finished", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    REQUIRE(MpvMediaPlayer::finish_making_cores_for_tests(10s));
    const int before = MpvMediaPlayer::mpv_cores_for_tests();
    {
        // Its core made and not taken up: no call, no events.
        MpvMediaPlayer gone;
        REQUIRE(gone.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", true));
        REQUIRE(MpvMediaPlayer::finish_making_cores_for_tests(10s));
        CHECK(MpvMediaPlayer::mpv_cores_for_tests() == before + 1);
    }
    REQUIRE(MpvMediaPlayer::finish_making_cores_for_tests(10s));
    CHECK(MpvMediaPlayer::mpv_cores_for_tests() == before);
    {
        // Gone once its core has begun to be made.
        MpvMediaPlayer gone;
        REQUIRE(gone.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", true));
        QElapsedTimer clock;
        clock.start();
        while (MpvMediaPlayer::mpv_cores_for_tests() == before && clock.elapsed() < 10000) {
            QThread::yieldCurrentThread();
        }
        REQUIRE(MpvMediaPlayer::mpv_cores_for_tests() == before + 1);
    }
    MpvMediaPlayer::warm_up();
    REQUIRE(MpvMediaPlayer::finish_making_cores_for_tests(10s));
    CHECK(MpvMediaPlayer::mpv_cores_for_tests() == before);
}

TEST_CASE("video_area_rect zero size fills canvas", "[render]")
{
    SceneFrame frame;
    frame.canvas_width = 1280;
    frame.canvas_height = 720;
    SceneVideoMedia media;
    media.url = "/static/videos/a.mp4";
    media.area = {.enabled = true, .x = 5, .y = 10, .width = 0, .height = 0};
    frame.video = media;
    const QRectF r = video_area_rect(frame);
    REQUIRE(r.width() == Catch::Approx(1280.0));
    REQUIRE(r.height() == Catch::Approx(720.0));
}

TEST_CASE("paint_video_media black plate", "[render]")
{
    seventhslide::test::ensure_qt_application();

    SceneFrame frame;
    frame.mode = SceneMode::Video;
    frame.canvas_width = 200;
    frame.canvas_height = 100;
    frame.background.type = seventhslide::layout::BackgroundType::Color;
    frame.background.color = "#112233";
    SceneVideoMedia media;
    media.url = "/static/videos/a.mp4";
    media.area = {.enabled = true, .x = 0, .y = 0, .width = 100, .height = 100};
    frame.video = media;

    QImage out(200, 100, QImage::Format_ARGB32_Premultiplied);
    out.fill(QColor(0x11, 0x22, 0x33));
    QPainter p(&out);
    paint_video_media(p, frame);
    p.end();

    REQUIRE(nearly_rgb(out.pixel(50, 50), 0, 0, 0));
    REQUIRE(nearly_rgb(out.pixel(150, 50), 0x11, 0x22, 0x33));
}

