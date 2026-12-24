#include <catch2/catch_approx.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include "test_qt_app.hpp"
#include "video_with_sound.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/audio_file_player.hpp>
#include <seventhslide/audio/audio_format.hpp>
#include <seventhslide/media/media_player.hpp>
#include <seventhslide/render/mpv_media_player.hpp>

#include <QElapsedTimer>
#include <QTest>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <string>
#include <utility>

using seventhslide::app::picture_drift;
using seventhslide::app::picture_speed_for_drift;
using seventhslide::app::VideoWithSound;
using Catch::Approx;
namespace audio = seventhslide::audio;

TEST_CASE("The picture's drift from its sound, the short way round a loop", "[app][video][audio]")
{
    REQUIRE(picture_drift(5.10, 5.00, 20.0, false) == Approx(0.10));
    REQUIRE(picture_drift(4.95, 5.00, 20.0, false) == Approx(-0.05));
    // At a loop's restart the picture has started over and the sound not yet
    // (or the other way): a few hundredths apart, not a whole loop.
    REQUIRE(picture_drift(0.02, 19.99, 20.0, true) == Approx(0.03));
    REQUIRE(picture_drift(19.99, 0.02, 20.0, true) == Approx(-0.03));
    // Not looping, the same numbers mean what they say.
    REQUIRE(picture_drift(0.02, 19.99, 20.0, false) == Approx(-19.97));
    // An unknown length cannot wrap.
    REQUIRE(picture_drift(0.02, 19.99, 0.0, true) == Approx(-19.97));
}

TEST_CASE("A video that claims an endless length counts down from the most a clock holds", "[video]")
{
    REQUIRE(seventhslide::media::format_video_countdown(0.0, 1e15) == "-35791394:07");
}

TEST_CASE("The picture's speed closes its drift, at most 10% either way", "[app][video][audio]")
{
    // In step: real time.
    REQUIRE(picture_speed_for_drift(0.0) == 1.0);
    REQUIRE(picture_speed_for_drift(0.009) == 1.0);
    REQUIRE(picture_speed_for_drift(-0.009) == 1.0);
    REQUIRE(picture_speed_for_drift(std::nan("")) == 1.0);
    // Ahead: slower. Behind: faster. By twice the drift per second.
    REQUIRE(picture_speed_for_drift(0.02) == Approx(0.96));
    REQUIRE(picture_speed_for_drift(-0.03) == Approx(1.06));
    // Never more than 10%: a far drift is the seek's job.
    REQUIRE(picture_speed_for_drift(0.4) == Approx(0.90));
    REQUIRE(picture_speed_for_drift(-0.4) == Approx(1.10));
}

namespace {

/// Lip sync holds: the picture within 45 ms of its sound, as close as
/// ITU-R BT.1359 puts the first a viewer notices of sound early.
constexpr double k_lip_sync_sec = 0.045;
/// How late the sound may be, measured as the picture ahead of it. Viewers
/// forgive late sound more (they first notice it at 125 ms), and off Linux,
/// on CI's busier macOS and Windows runners, whose ticks came up to 100 ms
/// apart, a picture held in step read 49 ms ahead: there 60 ms, EBU R37's
/// limit for late sound and short of where the picture jumps
/// (VideoWithSound::k_seek_drift_sec). Linux holds 45 ms, so a picture that
/// keeps 45 to 60 ms ahead of its sound still fails there.
#ifdef __linux__
constexpr double k_sound_late_sec = k_lip_sync_sec;
#else
constexpr double k_sound_late_sec = 0.060;
#endif

/// ``drift`` (the picture ahead of its sound, from where a picture in step
/// sits) is within lip sync.
[[nodiscard]] constexpr bool in_lip_sync(double drift)
{
    return drift >= -k_lip_sync_sec && drift <= k_sound_late_sec;
}

/// A stretch of play ended within lip sync (run_for's drift). Late sound
/// past 45 ms, allowed off Linux only, is said in the log.
[[nodiscard]] bool held_lip_sync(double drift)
{
    if (drift > k_lip_sync_sec && drift <= k_sound_late_sec) {
        WARN("The picture ended " << std::lround(drift * 1000.0)
             << " ms ahead of its sound, past lip sync on Linux");
    }
    return in_lip_sync(drift);
}
/// The longest the picture may take to come into step after a start, a jump
/// or a loop's restart: on a fast computer it takes about half a second, a
/// jump about one. Slack for a busy one: slower settling up to this passes
/// here, though a speed that closes the gap more slowly fails the test of
/// it above.
constexpr int k_settle_ms = 2500;

/// A video with sound as the app plays it: the picture on mpv, the sound on a
/// mixer. The rig mixes the sound itself, up to the time it is, as a sound
/// card keeps time. A thread keeping it (miniaudio's null device, the
/// engine's timer) wakes tens of milliseconds late at times on a busy
/// computer, and the sound then reads as behind its picture when it is the
/// thread that is late.
struct SyncRig {
    seventhslide::render::MpvMediaPlayer picture;
    audio::AudioFilePlayer sound;
    VideoWithSound video{picture, sound};
    /// Never started: play_sound() is its clock.
    audio::AudioEngine engine;
    QElapsedTimer sound_clock;
    /// Blocks mixed since ``sound_clock`` started.
    qint64 blocks = 0;
    /// The one second out of step a test may have (stays_in_step) is used.
    bool used_recovery = false;

    explicit SyncRig(bool loop)
    {
        seventhslide::test::ensure_qt_application();
        engine.mixer().set_routing({{"main"}, {}});
        engine.mixer().add_source("main", &sound);
        sound_clock.start();
        REQUIRE(video.load(SEVENTHSLIDE_FIXTURES_DIR "/video/tone_3366cc_64x36_8s.mp4", loop));
        REQUIRE(QTest::qWaitFor([&] { return video.duration_sec() > 7.5; }, 10000));
        REQUIRE(sound.has_media());
    }

    ~SyncRig() { engine.mixer().remove_source(&sound); }

    /// Play the sound on to the time it is now, a whole block (10 ms) at a
    /// time, as the engine does.
    void play_sound()
    {
        std::array<float, audio::k_block_frames * audio::k_channels> heard{};
        constexpr auto block_ns = static_cast<qint64>(audio::k_block_frames) * 1'000'000'000
                                / audio::k_sample_rate;
        while ((blocks + 1) * block_ns <= sound_clock.nsecsElapsed()) {
            engine.render(heard.data(), audio::k_block_frames);
            ++blocks;
        }
    }

    /// Wait out a tick, the sound playing on: what comes next, a seek or a
    /// pause too, finds it where it is.
    void wait_a_tick()
    {
        QTest::qWait(33);
        play_sound();
    }

    [[nodiscard]] double drift() const
    {
        return picture_drift(picture.position_sec(), sound.position_sec(), video.duration_sec(),
                             video.loop());
    }

    /// The last half second of drift a stretch of play saw, from where a
    /// picture in step sits (half a frame back, at 25 fps), by the
    /// stretch's clock; and every tick of it, to say how it went.
    struct Stretch {
        std::deque<std::pair<qint64, double>> window;
        std::string trace;

        [[nodiscard]] double average() const
        {
            double sum = 0.0;
            for (const auto& sample : window) {
                sum += sample.second;
            }
            return window.empty() ? 1.0 : sum / static_cast<double>(window.size());
        }

        /// How long the window spans: at most half a second.
        [[nodiscard]] qint64 span() const
        {
            return window.empty() ? 0 : window.back().first - window.front().first;
        }

        /// In step over most of the last half second (ticks may come late):
        /// within lip sync on average, and no tick as far out as the picture
        /// would jump for. Far out both ways, or passing through, averages
        /// in.
        [[nodiscard]] bool in_step() const
        {
            return span() >= 400 && in_lip_sync(average())
                   && std::all_of(window.begin(), window.end(), [](const auto& sample) {
                          return std::abs(sample.second) < VideoWithSound::k_seek_drift_sec;
                      });
        }
    };

    /// As the app does every 33 ms: pull a frame and keep in step. Then
    /// notes the drift, unless the sound is still waiting for the picture.
    /// The sound is brought up to now before each reading of it.
    void tick(Stretch& s, const QElapsedTimer& clock)
    {
        constexpr double half_frame = 0.5 / 25.0;
        (void)picture.current_frame();
        play_sound();
        video.keep_in_step();
        play_sound();
        const qint64 now = clock.elapsed();
        s.trace += ' ' + std::to_string(now) + ':';
        if (video.sound_waiting()) {
            s.window.clear();
            s.trace += "waiting";
        } else {
            const double d = drift() + half_frame;
            s.window.emplace_back(now, d);
            s.trace += std::to_string(std::lround(d * 1000.0));
        }
        while (!s.window.empty() && s.window.front().first < now - 500) {
            s.window.pop_front();
        }
    }

    /// The drift the stretch ended on, signed; and how it got there, for the
    /// next check to show if it fails.
    static double ended_on(const Stretch& s)
    {
        UNSCOPED_INFO("drift over the last half second " << std::lround(s.average() * 1000.0)
                      << " ms; by tick (ms into the stretch: ms):" << s.trace);
        return s.average();
    }

    /// Play for ``ms`` by the clock and return the drift averaged over the
    /// last half second. Timed by the clock, not by counting ticks: on a busy
    /// computer a tick takes longer, and counted ones played on past the
    /// file's end.
    double run_for(int ms)
    {
        Stretch s;
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms) {
            tick(s, clock);
            wait_a_tick();
        }
        return ended_on(s);
    }

    /// Play until ``done``, for at most ``ms``, and say whether it came.
    template <typename Done>
    bool run_until(Done done, int ms)
    {
        Stretch s;
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms) {
            tick(s, clock);
            if (done()) {
                return true;
            }
            wait_a_tick();
        }
        (void)ended_on(s);
        return false;
    }

    /// Play until the picture is in step with the sound, for at most ``ms``,
    /// and say whether it came. After a jump the picture lands as far out
    /// as mpv took more or less time to show the new place than was guessed
    /// (on a fast computer, about 0.1 s ahead), and closes the rest at the
    /// 10% speed limit, 100 ms a second; on a busy one ticks come late and
    /// starts land further out too. The deadline is the slowest settling
    /// the test lets pass; stays_in_step() after it shows the picture stays
    /// there.
    bool run_until_in_step(int ms)
    {
        Stretch s;
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms) {
            tick(s, clock);
            if (s.in_step()) {
                return true;
            }
            wait_a_tick();
        }
        (void)ended_on(s);
        return false;
    }

    /// Whether the picture stays with its sound for a second. A computer too
    /// busy to run mpv for a moment puts the picture out through no fault of
    /// the sync, so once in a test a second that ends out of step passes if
    /// the picture then comes back into step and stays for another. At the
    /// clip's end both stand still, which is not in step.
    bool stays_in_step()
    {
        const double drift = run_for(1000);
        bool held = held_lip_sync(drift);
        if (!held && !used_recovery) {
            used_recovery = true;
            WARN("The picture ended " << std::lround(drift * 1000.0)
                 << " ms from its sound; it is given time to come back");
            held = run_until_in_step(k_settle_ms) && held_lip_sync(run_for(1000));
        }
        return held && !sound.ended();
    }
};

}  // namespace

TEST_CASE("A video's picture follows its sound's clock", "[app][video][audio][mpv]")
{
    SyncRig rig(false);
    auto& video = rig.video;

    // The sound waits for mpv's clock to start, then the two go together...
    video.play();
    REQUIRE(video.sound_waiting());
    REQUIRE_FALSE(rig.sound.is_playing());
    REQUIRE(rig.run_until_in_step(k_settle_ms));
    REQUIRE(rig.sound.is_playing());
    // ...and stay together.
    REQUIRE(rig.stays_in_step());

    // Playing on, play again (as the app sends after any change) is nothing new.
    video.play();
    REQUIRE_FALSE(video.sound_waiting());

    // Knocked well out of step, the picture jumps back to the sound, and
    // stays with it. Back, to leave the rest of the test room in the 8 s
    // clip; forward is the next test's.
    rig.sound.seek(rig.sound.position_sec() - 1.2);
    REQUIRE(std::abs(rig.drift()) > 1.0);
    REQUIRE(rig.run_until_in_step(k_settle_ms));
    REQUIRE(rig.stays_in_step());

    // A seek on the transport: both go, the sound waiting for mpv.
    video.seek(0.5);
    REQUIRE(video.sound_waiting());
    REQUIRE(rig.run_until_in_step(k_settle_ms));
    REQUIRE(rig.stays_in_step());

    // Paused, both stop; played again, they start together.
    video.pause();
    REQUIRE_FALSE(rig.sound.is_playing());
    REQUIRE(QTest::qWaitFor([&] { return !video.is_playing(); }, 5000));
    video.play();
    REQUIRE(rig.run_until_in_step(k_settle_ms));
    REQUIRE(rig.stays_in_step());
}

TEST_CASE("A picture left behind its sound jumps ahead to it", "[app][video][audio][mpv]")
{
    SyncRig rig(false);
    rig.video.play();
    REQUIRE(rig.run_until_in_step(k_settle_ms));
    // Knocked out of step the other way from the test before, the picture
    // jumps forward, which can take mpv longer, and stays with the sound.
    rig.sound.seek(rig.sound.position_sec() + 1.2);
    REQUIRE(rig.drift() < -1.0);
    REQUIRE(rig.run_until_in_step(k_settle_ms));
    REQUIRE(rig.stays_in_step());
}

TEST_CASE("A looping video's picture keeps up with its sound across the restart",
          "[app][video][audio][mpv]")
{
    SyncRig rig(true);
    REQUIRE(rig.video.loop());
    rig.video.seek(7.2);
    rig.video.play();
    // The sound goes round...
    REQUIRE(rig.run_until([&] { return rig.sound.position_sec() < 1.0; }, 5000));
    // ...and the picture, which mpv starts over a little late (a seek of its
    // own), comes back into step with it and stays there.
    REQUIRE(rig.run_until_in_step(k_settle_ms));
    REQUIRE(rig.stays_in_step());
}

namespace {

/// What came of a video played as the app plays one it has just loaded: at
/// once, while the picture's mpv core is still being made.
struct PlayedAsLoaded {
    /// The picture's clock ran as the sound's wait ended.
    bool picture_moving = false;
    bool sound_playing = false;
    /// What VideoWithSound's wait counts: from the last tick that found the
    /// core still being made (the play, if none did) to the tick that ended
    /// the wait.
    std::chrono::duration<double, std::milli> waited{0.0};
};

PlayedAsLoaded play_as_it_loads()
{
    seventhslide::render::MpvMediaPlayer picture;
    audio::AudioFilePlayer sound;
    VideoWithSound video(picture, sound);
    audio::AudioEngine engine(audio::AudioEngine::Backend::Null);
    engine.mixer().set_routing({{"main"}, {}});
    engine.mixer().add_source("main", &sound);
    engine.start();

    REQUIRE(video.load(SEVENTHSLIDE_FIXTURES_DIR "/video/tone_3366cc_64x36_8s.mp4", false));
    CHECK(picture.making_core());
    VideoWithSound::Clock::time_point wait_from = VideoWithSound::Clock::now();
    video.play();
    REQUIRE(video.sound_waiting());
    PlayedAsLoaded played;
    QElapsedTimer clock;
    clock.start();
    while (video.sound_waiting() && clock.elapsed() < 10000) {
        (void)picture.current_frame();
        const VideoWithSound::Clock::time_point now = VideoWithSound::Clock::now();
        video.keep_in_step(now);
        // Read as keep_in_step() read it: the wait starts over on every
        // tick that finds the core still being made.
        if (picture.making_core()) {
            wait_from = now;
        }
        // Read as the wait ends: a wait that ran out started the sound
        // with the picture still.
        played.picture_moving = picture.clock_running();
        played.waited = now - wait_from;
        QTest::qWait(33);
    }
    REQUIRE_FALSE(video.sound_waiting());
    played.sound_playing = sound.is_playing();

    engine.stop();
    engine.mixer().remove_source(&sound);
    return played;
}

}  // namespace

// The sound waits for the picture, however long the core takes, and the two
// start together.
TEST_CASE("A video played as soon as it loads starts its sound with its picture",
          "[app][video][audio][mpv]")
{
    seventhslide::test::ensure_qt_application();
    PlayedAsLoaded played = play_as_it_loads();
    if (!played.picture_moving && played.waited >= VideoWithSound::k_start_wait) {
        // The sound waited its longest once the core was made, and mpv had
        // still not started the picture (over a second, after the program's
        // first core, on CI's Windows runner). mpv that slow seldom is twice:
        // a new player plays again, and fails if its picture is still too. A
        // sound that does not wait, or whose wait counts the core's making,
        // starts sooner than this and fails at once.
        WARN("The sound waited " << played.waited.count()
             << " ms with the picture still; playing again");
        played = play_as_it_loads();
    }
    INFO("the sound waited " << played.waited.count() << " ms once the core was made");
    CHECK(played.picture_moving);
    CHECK(played.sound_playing);
}

TEST_CASE("A video without a sound track plays its picture alone", "[app][video][audio][mpv]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::render::MpvMediaPlayer picture;
    audio::AudioFilePlayer sound;
    VideoWithSound video(picture, sound);

    REQUIRE(video.load(SEVENTHSLIDE_FIXTURES_DIR "/video/solid_3366cc_64x36.mp4", false));
    REQUIRE(QTest::qWaitFor([&] { return !sound.has_media(); }, 5000));
    REQUIRE(video.has_media());
    video.play();
    // Nothing to follow: the picture plays on its own clock.
    REQUIRE(QTest::qWaitFor([&] {
        (void)picture.current_frame();
        video.keep_in_step();
        return video.position_sec() > 0.2;
    }, 10000));
    REQUIRE(video.is_playing());
    REQUIRE_FALSE(sound.is_playing());
    video.unload();
    REQUIRE_FALSE(video.has_media());
}
