#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/media/media_player.hpp>
#include <seventhslide/render/media_painter.hpp>
#include <seventhslide/render/mpv_media_player.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QTest>
#include <QThread>

#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>

using seventhslide::media::format_video_countdown;
using seventhslide::render::media_area_rect;
using seventhslide::render::MpvMediaPlayer;
using seventhslide::render::paint_source_media;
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

/// How long this thread has been set aside so far, in ns: ready to run
/// while other threads or programs had the processors. Told only on Linux,
/// where the kernel keeps its scheduler's statistics.
std::optional<unsigned long long> set_aside_ns_so_far()
{
#ifdef __linux__
    // The thread's time on a processor, then its time waiting for one.
    std::ifstream schedstat("/proc/thread-self/schedstat");
    unsigned long long running_ns = 0;
    unsigned long long waiting_ns = 0;
    if (schedstat >> running_ns >> waiting_ns && running_ns > 0) {
        return waiting_ns;
    }
#endif
    return std::nullopt;
}

/// How long ``fn`` took, in milliseconds, less any time this thread was set
/// aside meanwhile: on a busy computer another thread or program can have
/// the processor as long as a wait would take. Where that is not told,
/// every millisecond counts.
template <typename Fn>
double ms_taken(Fn&& fn)
{
    const auto start = std::chrono::steady_clock::now();
    const auto set_aside = set_aside_ns_so_far();
    fn();
    const auto set_aside_after = set_aside_ns_so_far();
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (set_aside && set_aside_after) {
        return ms - static_cast<double>(*set_aside_after - *set_aside) / 1e6;
    }
    return ms;
}

/// The longest a call may take: a wait of 50 ms is one too long. A
/// player's first load is held to it too: it makes the player's mpv core on
/// another thread (making one took 53 to 64 ms on CI's Windows runner, and
/// the first in a program up to 0.6 s on macOS).
constexpr double k_longest_ms = 50.0;

/// The most runs the calls are timed in: a run with a call too slow, or in
/// which the clip did not go round, is played again with a new player.
constexpr int k_runs = 3;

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
    const auto timed = [&](const char* call, auto&& fn) {
        // making_core() is as of the last call: this one may take it up.
        core_taken = core_taken || (loaded && !p.making_core());
        Slowest& into = core_taken ? run.after : run.making_core;
        const double at = static_cast<double>(since_load.nsecsElapsed()) / 1e6;
        const double ms = ms_taken(fn);
        if (ms > into.ms) {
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
    // comes in (0.5 s): 6 s at most.
    bool played_on = false;
    while (clock.elapsed() < 6000 && !played_on) {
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
        // so it goes round a second later, well within the 6 s.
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
    // A call can be slow with no wait of the player's: off Linux one set
    // aside counts, and anywhere one can wait a moment on a lock of mpv's
    // whose holder, one of mpv's threads, was set aside. Neither comes in
    // every run, so a run with a call too slow is played again with a new
    // player, and the test fails only if every run has one. A wait on mpv's
    // core comes in every run, as a file opens, after a seek and as the clip
    // goes round, and fails everywhere it takes 50 ms or more each time.
    // One the player causes only now and then may pass, and so may one only
    // the program's first core causes: no mpv is warmed up first, so run
    // alone, only the first run makes that core, which takes mpv longest.
    for (int attempt = 1; attempt <= k_runs; ++attempt) {
        const Run run = time_player_calls();
        INFO("run " << attempt << " of " << k_runs);
        INFO("until the core was taken up: " << describe(run.making_core));
        INFO("after: " << describe(run.after));
        const Slowest& slowest = run.making_core.ms > run.after.ms ? run.making_core : run.after;
        if (run.looped && slowest.ms < k_longest_ms) {
            return;
        }
        if (attempt < k_runs) {
            WARN((run.looped ? "A call was slow (" + describe(slowest) + ")"
                             : std::string("The clip did not go round"))
                 << "; timing every call again");
        } else {
            CHECK(run.looped);
            CHECK(run.making_core.ms < k_longest_ms);
            CHECK(run.after.ms < k_longest_ms);
        }
    }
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
    // At twice real time: a second and a half of the file at more than 1.25
    // times real time. Each place is read with the time beside it, so the
    // test set aside between two reads does not lower the rate.
    const double from = p.position_sec();
    QElapsedTimer clock;
    clock.start();
    double to = from;
    qint64 took_ms = 0;
    REQUIRE(plays_until(p, [&] {
        to = p.position_sec();
        took_ms = clock.elapsed();
        return to >= from + 1.5;
    }, 5000));
    CHECK((to - from) * 1000.0 / static_cast<double>(took_ms) > 1.25);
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
    REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
    const int before = MpvMediaPlayer::mpv_cores_for_tests();
    {
        // Its core made and not taken up: no call, no events.
        MpvMediaPlayer gone;
        REQUIRE(gone.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", true));
        REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
        CHECK(MpvMediaPlayer::mpv_cores_for_tests() == before + 1);
    }
    REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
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
    REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
    CHECK(MpvMediaPlayer::mpv_cores_for_tests() == before);
}

TEST_CASE("A player tells of each new frame, and of none once it has gone", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    std::optional<MpvMediaPlayer> p;
    int told = 0;
    int taken = 0;
    qint64 last = 0;
    p.emplace([&] {
        ++told;
        const QImage frame = p->current_frame();
        if (!frame.isNull() && frame.cacheKey() != last) {
            last = frame.cacheKey();
            ++taken;
        }
    });
    REQUIRE(p->load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", true));
    p->play();
    // The first is asked for; from then on only the calls ask.
    REQUIRE(plays_until(*p, [&] { return taken > 0; }));
    const int from = taken;
    REQUIRE(QTest::qWaitFor([&] { return taken >= from + 5; }, 10000));

    p.reset();
    const int then = told;
    REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
    QCoreApplication::processEvents();
    CHECK(told == then);
}

TEST_CASE("A player may be let go by its own call", "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    std::unique_ptr<MpvMediaPlayer> p;
    bool gone = false;
    p = std::make_unique<MpvMediaPlayer>([&] {
        p.reset();
        gone = true;
    });
    REQUIRE(p->load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", true));
    p->play();
    REQUIRE(QTest::qWaitFor([&] {
        if (p) {
            (void)p->current_frame();
        }
        return gone;
    }, 10000));
    REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
    QCoreApplication::processEvents();
    CHECK(p == nullptr);
}

TEST_CASE("A player that played leaves its core and its file to the thread that makes cores",
          "[media][mpv]")
{
    seventhslide::test::ensure_qt_application();
    REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
    const int before = MpvMediaPlayer::mpv_cores_for_tests();
    {
        MpvMediaPlayer gone;
        REQUIRE(gone.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36_20s.mp4", true));
        gone.play();
        REQUIRE(plays_until(gone, [&] { return !gone.current_frame().isNull(); }));
    }
    REQUIRE(MpvMediaPlayer::wait_for_files_closed(10s));
    CHECK(MpvMediaPlayer::mpv_cores_for_tests() == before);
    CHECK(MpvMediaPlayer::last_core_gone_on_for_tests() != std::this_thread::get_id());
}

TEST_CASE("A video's area of zero size fills the canvas", "[render]")
{
    SceneFrame frame;
    frame.mode = SceneMode::Video;
    frame.canvas_width = 1280;
    frame.canvas_height = 720;
    SceneVideoMedia media;
    media.url = "/static/videos/a.mp4";
    media.area = {.enabled = true, .x = 5, .y = 10, .width = 0, .height = 0};
    frame.video = media;
    const QRectF r = media_area_rect(frame);
    REQUIRE(r.width() == Catch::Approx(1280.0));
    REQUIRE(r.height() == Catch::Approx(720.0));
}

TEST_CASE("paint_source_media black plate", "[render]")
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
    paint_source_media(p, frame);
    p.end();

    REQUIRE(nearly_rgb(out.pixel(50, 50), 0, 0, 0));
    REQUIRE(nearly_rgb(out.pixel(150, 50), 0x11, 0x22, 0x33));
}

