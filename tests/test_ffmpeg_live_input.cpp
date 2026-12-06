// Live input through FFmpeg (capture devices, step 5c), read for real from
// FFmpeg's own test sources (lavfi): a picture at its size and rate, paced to
// real time, its sound at its level; an input that cannot be read says why
// and is tried again; and capture devices listed without one plugged in.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ffmpeg_live_input.hpp"
#include "live_receiver.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_format.hpp>

#include <QElapsedTimer>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using seventhslide::app::FfmpegLiveInput;
using seventhslide::test::wait_until;

TEST_CASE("A live input's picture and sound arrive, paced to real time", "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    namespace audio = seventhslide::audio;
    std::atomic<int> told{0};
    // A test picture at 30 frames a second, and a 1 kHz tone at FFmpeg's
    // default level (an eighth of full scale).
    FfmpegLiveInput input({"lavfi",
                           "testsrc2=size=320x180:rate=30 [out0]; sine=frequency=1000:sample_rate=48000 [out1]",
                           {}},
                          [&] { ++told; });
    REQUIRE(wait_until([&] { return !input.frame().isNull(); }, 10000));
    CHECK(input.frame().size() == QSize(320, 180));
    CHECK(input.stats().frame_rate == Catch::Approx(30.0));
    CHECK(input.problem().empty());

    // Paced: about 30 pictures a second, not as fast as they can be made.
    const auto before = input.stats().frames;
    QThread::msleep(1000);
    const auto in_a_second = input.stats().frames - before;
    CHECK(in_a_second >= 20);
    CHECK(in_a_second <= 45);
    CHECK(told > 0);

    // Its sound, at its level (mono, on both sides at full level).
    std::vector<float> block(audio::k_block_frames * audio::k_channels);
    float loudest = 0.0f;
    REQUIRE(wait_until(
        [&] {
            input.sound().read(block.data(), audio::k_block_frames);
            loudest = 0.0f;
            for (const float v : block) {
                loudest = std::max(loudest, std::abs(v));
            }
            return loudest > 0.1f;
        },
        5000));
    CHECK(loudest == Catch::Approx(0.125f).margin(0.01f));
}

TEST_CASE("A live input that cannot be read says why, and stops at once", "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    QElapsedTimer t;
    t.start();
    {
        FfmpegLiveInput input({"lavfi", "no_such_filter", {}}, {});
        REQUIRE(wait_until([&] { return !input.problem().empty(); }, 5000));
        CHECK(input.frame().isNull());
        CHECK(input.problem().find("Cannot open it") != std::string::npos);
    }
    // Gone without waiting out its two seconds between tries.
    CHECK(t.elapsed() < FfmpegLiveInput::k_retry_ms + 1500);
}

#if !defined(_WIN32)
TEST_CASE("An input stuck inside FFmpeg is let go, and stopping it does not hang",
          "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    // Opening a pipe nobody writes to blocks in open(), where FFmpeg's
    // interrupt never reaches: as a Mac camera that sends no frame blocks
    // avfoundation.
    seventhslide::test::TempDir dir;
    const auto pipe = dir.path / "nobody_writes";
    REQUIRE(::mkfifo(pipe.c_str(), 0600) == 0);
    QElapsedTimer t;
    t.start();
    {
        FfmpegLiveInput input({"", pipe.string(), {}}, {});
        QThread::msleep(300);
    }
    CHECK(t.elapsed() < 300 + FfmpegLiveInput::k_stop_wait_ms + 1000);
    // The reader it let go ends once the pipe has a writer and is closed.
    const int writer = ::open(pipe.c_str(), O_WRONLY | O_NONBLOCK);
    if (writer >= 0) {
        ::close(writer);
    }
}
#endif

TEST_CASE("Capture devices are listed, none here or some", "[live][ffmpeg]")
{
    // A machine with none lists none; one with some lists each once, named.
    // Off the window's thread, as always.
    std::vector<seventhslide::app::CaptureDevice> devices;
    std::thread([&devices] { devices = seventhslide::app::capture_devices(); }).join();
    for (const auto& d : devices) {
        CHECK_FALSE(d.name.empty());
        CHECK_FALSE(d.url.empty());
    }
    CHECK(std::string(seventhslide::app::capture_input_format()).size() > 0);
}

TEST_CASE("A live input's sound can go to a sound that outlives it", "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    // As a receiver's is, which a stack's strip holds across inputs.
    seventhslide::audio::StreamSource lasting;
    {
        FfmpegLiveInput input({"lavfi", "sine=frequency=1000:sample_rate=48000 [out1]; "
                                        "testsrc2=size=160x90:rate=30 [out0]", {}},
                              {}, &lasting);
        CHECK(&input.sound() == &lasting);
        REQUIRE(wait_until([&] { return lasting.buffer().fill() > 0; }, 5000));
    }
    CHECK(lasting.buffer().fill() > 0);
}


TEST_CASE("Two capture devices of one name are told apart by their ports", "[live][ffmpeg]")
{
    using seventhslide::app::ListedDevice;
    const auto names = [](std::vector<ListedDevice> listed) {
        std::map<std::string, std::string> by_url;
        for (const auto& d : seventhslide::app::tell_apart(std::move(listed))) {
            by_url[d.url] = d.name;
        }
        return by_url;
    };
    // Listed in one order, then the other: each camera keeps its name.
    const ListedDevice left{{"C920", "/dev/video2"}, "usb-0000:00:14.0-1"};
    const ListedDevice right{{"C920", "/dev/video0"}, "usb-0000:00:14.0-2"};
    const ListedDevice other{{"Capture", "/dev/video4"}, "usb-0000:00:14.0-3"};
    const auto first = names({left, right, other});
    CHECK(first.at("/dev/video2") == "C920");
    CHECK(first.at("/dev/video0") == "C920 (2)");
    CHECK(first.at("/dev/video4") == "Capture");
    CHECK(names({other, right, left}) == first);
}

namespace {

/// A device lister for the tests: what it lists, after how long, and on
/// which thread it was last asked. Shared with readers that may outlive the
/// test.
struct FakeDevices {
    std::mutex mu;
    std::vector<seventhslide::app::CaptureDevice> devices;
    int delay_ms = 0;
    const QThread* asked_on = nullptr;
    std::atomic<int> asked{0};

    static seventhslide::app::CaptureDeviceLister lister(const std::shared_ptr<FakeDevices>& fake)
    {
        return [fake] {
            int delay = 0;
            {
                const std::lock_guard lock(fake->mu);
                fake->asked_on = QThread::currentThread();
                delay = fake->delay_ms;
            }
            QThread::msleep(static_cast<unsigned long>(delay));
            ++fake->asked;
            const std::lock_guard lock(fake->mu);
            return fake->devices;
        };
    }
};

}  // namespace

TEST_CASE("A capture device is looked for off the window's thread", "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    auto fake = std::make_shared<FakeDevices>();
    // Far longer than the window's thread is ever held up here, so a look
    // made on it shows however loaded the computer running the test is.
    fake->delay_ms = 1500;
    const auto factory = seventhslide::app::live_receiver_factory(FakeDevices::lister(fake));
    const seventhslide::model::LiveSource camera{std::string(seventhslide::model::k_live_kind_device),
                                                 "Test camera"};
    QElapsedTimer made;
    made.start();
    auto receiver = factory(camera, seventhslide::app::LiveQuality::Full);
    REQUIRE(receiver != nullptr);
    CHECK(made.elapsed() < 1000);

    // The window's thread goes on meanwhile: its timer is never held up long.
    QTimer tick;
    QElapsedTimer since;
    qint64 longest = 0;
    QObject::connect(&tick, &QTimer::timeout, [&] {
        longest = std::max(longest, since.restart());
    });
    since.start();
    tick.start(10);
    REQUIRE(wait_until([&] { return fake->asked > 0; }, 5000));
    tick.stop();
    CHECK(longest < 1000);
    {
        const std::lock_guard lock(fake->mu);
        CHECK(fake->asked_on != QThread::currentThread());
    }
    // None of that name: it waits for it to be plugged in.
    REQUIRE(wait_until(
        [&] { return receiver->problem().contains(QStringLiteral("to be plugged in")); }, 5000));
    QElapsedTimer stopping;
    stopping.start();
    receiver.reset();
    CHECK(stopping.elapsed() < 1000);
}

TEST_CASE("A capture device not plugged in is read once it is", "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    auto fake = std::make_shared<FakeDevices>();
    FfmpegLiveInput::Spec spec;
    spec.format = "lavfi";
    spec.device = "Test camera";
    spec.lister = FakeDevices::lister(fake);
    FfmpegLiveInput input(std::move(spec), {});
    REQUIRE(wait_until([&] { return input.device_missing(); }, 5000));
    CHECK(input.frame().isNull());
    CHECK(input.stats().size.isEmpty());
    {
        const std::lock_guard lock(fake->mu);
        fake->devices.push_back({"Test camera", "testsrc2=size=160x90:rate=30", {}});
    }
    REQUIRE(wait_until([&] { return !input.frame().isNull(); }, FfmpegLiveInput::k_retry_ms + 5000));
    CHECK_FALSE(input.device_missing());
    CHECK(input.frame().size() == QSize(160, 90));
}

TEST_CASE("Stopping an input still looking for its device does not wait for the look",
          "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    auto fake = std::make_shared<FakeDevices>();
    fake->delay_ms = 3000;
    QElapsedTimer t;
    {
        FfmpegLiveInput::Spec spec;
        spec.format = "lavfi";
        spec.device = "Test camera";
        spec.lister = FakeDevices::lister(fake);
        FfmpegLiveInput input(std::move(spec), {});
        REQUIRE(wait_until([&] {
            const std::lock_guard lock(fake->mu);
            return fake->asked_on != nullptr;
        }, 5000));
        t.start();
    }
    CHECK(t.elapsed() < 1500);
}

TEST_CASE("Network streams that come as they are sent are told from those read ahead",
          "[live][ffmpeg]")
{
    using seventhslide::app::arrives_in_real_time;
    for (const char* url : {"srt://10.0.0.5:9000?mode=caller", "rtmp://host/live/key",
                            "RTMPS://host/live", "rtsp://cam.local/stream", "rtsps://cam/1",
                            "udp://239.0.0.1:1234", "rtp://10.0.0.2:5004", "tcp://host:9000"}) {
        INFO(url);
        CHECK(arrives_in_real_time(url));
    }
    for (const char* url : {"https://host/live/index.m3u8", "http://host/stream.ts",
                            "file:///tmp/clip.mp4", "/home/me/clip.mp4", "C:\\clips\\a.mp4", "",
                            "srt", "lavfi"}) {
        INFO(url);
        CHECK_FALSE(arrives_in_real_time(url));
    }
}

namespace {

using seventhslide::app::StampPacer;
using Ms = std::chrono::milliseconds;

/// One reader handing on packets as a pacer says, each packet arriving at
/// ``arrive(k)`` seconds stamped ``stamp(k)``: how long after it arrived each
/// was handed on, in seconds.
template <class Arrive, class Stamp>
std::vector<double> paced_delays(bool real_time, int packets, Arrive arrive, Stamp stamp)
{
    StampPacer pacer(real_time);
    const StampPacer::Clock::time_point start{};
    double reader = 0.0;
    std::vector<double> delays;
    delays.reserve(static_cast<std::size_t>(packets));
    for (int k = 0; k < packets; ++k) {
        reader = std::max(reader, arrive(k));
        const auto now = start + std::chrono::duration_cast<StampPacer::Clock::duration>(
                                     std::chrono::duration<double>(reader));
        reader += std::chrono::duration<double>(pacer.wait(stamp(k), now)).count();
        delays.push_back(reader - arrive(k));
    }
    return delays;
}

} // namespace

TEST_CASE("A paced input waits for its stamps, and a jump in them starts the clock again",
          "[live][ffmpeg]")
{
    StampPacer pacer(false);
    const StampPacer::Clock::time_point t0{};
    CHECK(pacer.wait(100.0, t0) == Ms(0));
    CHECK(pacer.wait(100.25, t0) == Ms(250));
    CHECK(pacer.wait(100.25, t0 + Ms(400)) == Ms(0));
    CHECK(pacer.wait(103.0, t0 + Ms(400)) == Ms(2600));
    // Past five seconds ahead: the clock starts again from this packet.
    CHECK(pacer.wait(200.0, t0 + Ms(400)) == Ms(0));
    CHECK(pacer.wait(200.5, t0 + Ms(400)) == Ms(500));
}

TEST_CASE("A real-time input whose sender's clock runs fast builds no delay", "[live][ffmpeg]")
{
    // 30 pictures a second for ten minutes, stamped by a clock 0.1% fast.
    constexpr int packets = 30 * 600;
    const auto arrive = [](int k) { return k / 30.0; };
    const auto stamp = [](int k) { return 1.001 * k / 30.0; };

    const auto real_time = paced_delays(true, packets, arrive, stamp);
    CHECK(*std::max_element(real_time.begin(), real_time.end()) < 0.1);

    // Paced by its stamps, the same input falls behind by the clocks'
    // difference: 0.6 s after ten minutes.
    const auto paced = paced_delays(false, packets, arrive, stamp);
    CHECK(paced.back() > 0.5);
}

TEST_CASE("A real-time input stamped out of order builds no delay", "[live][ffmpeg]")
{
    // Ten minutes at 30 a second, by a sender clock 0.1% fast.
    constexpr int packets = 30 * 600;
    constexpr double fast = 1.001;
    const auto arrive = [](int k) { return k / 30.0; };

    // B-frames: sent I0 P3 B1 B2 P6 B4 B5 ..., each stamped for when it is
    // shown.
    const auto shown = [](int k) {
        if (k == 0) {
            return 0;
        }
        const int group = (k - 1) / 3;
        const int at[] = {3, 1, 2};
        return 3 * group + at[(k - 1) % 3];
    };
    const auto reordered =
        paced_delays(true, packets, arrive, [&](int k) { return fast * shown(k) / 30.0; });
    CHECK(*std::max_element(reordered.begin(), reordered.end()) < 0.1);
    CHECK(reordered.back() < 0.05);

    // Pictures stamped 67 ms ahead of the sound sent with them: every other
    // packet is sound, stamped as it is sent.
    const auto interleaved = paced_delays(
        true, 2 * packets, [](int k) { return (k / 2) / 30.0; },
        [&](int k) { return fast * ((k / 2) / 30.0 + (k % 2 == 0 ? 2.0 / 30.0 : 0.0)); });
    CHECK(*std::max_element(interleaved.begin(), interleaved.end()) < 0.1);
    CHECK(interleaved.back() < 0.05);

    // Stamps that start again from 0 ten seconds in are paced from there.
    const auto restarted = paced_delays(
        true, 600, arrive, [](int k) { return k < 300 ? k / 30.0 : (k - 300) / 30.0; });
    CHECK(*std::max_element(restarted.begin(), restarted.end()) < 0.1);
}

TEST_CASE("A real-time input's burst after a stall is handed on at its pace, then drawn level",
          "[live][ffmpeg]")
{
    // 30 a second, but the second second's arrive together at its end.
    constexpr int packets = 30 * 120;
    const auto arrive = [](int k) { return k >= 30 && k < 60 ? 2.0 : k / 30.0; };
    const auto stamp = [](int k) { return k / 30.0; };
    const auto delays = paced_delays(true, packets, arrive, stamp);

    // Not all at once: the burst's last is handed on most of a second after
    // it came.
    CHECK(delays[59] > 0.8);
    CHECK(delays[59] < 1.0);
    // The delay drains: a minute and a half later it is gone.
    for (int k = 30 * 92; k < packets; ++k) {
        INFO(k);
        REQUIRE(delays[static_cast<std::size_t>(k)] < 0.1);
    }
}
