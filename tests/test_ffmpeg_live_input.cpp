// Live input through FFmpeg (capture devices, step 5c), read for real from
// FFmpeg's own test sources (lavfi) and from files a test writes: a picture
// at its size and rate, paced to real time, its sound at its level, also as
// the sound's rate and channels change; an input that cannot be read says
// why and is tried again; and capture devices listed without one plugged in.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ffmpeg_live_input.hpp"
#include "live_receiver.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_format.hpp>
#include <seventhslide/audio/ffmpeg.hpp>
#include <seventhslide/audio/stream_source.hpp>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}

#include <QElapsedTimer>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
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
    audio::StreamSource sound;
    FfmpegLiveInput input({"lavfi",
                           "testsrc2=size=320x180:rate=30 [out0]; sine=frequency=1000:sample_rate=48000 [out1]",
                           {}},
                          [&] { ++told; }, sound);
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
            sound.read(block.data(), audio::k_block_frames);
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
        seventhslide::audio::StreamSource sound;
        FfmpegLiveInput input({"lavfi", "no_such_filter", {}}, {}, sound);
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
        seventhslide::audio::StreamSource sound;
        FfmpegLiveInput input({"", pipe.string(), {}}, {}, sound);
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

TEST_CASE("A live input's sound is still there once the input has gone", "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    // As a receiver's is, which a stack's strip holds.
    seventhslide::audio::StreamSource lasting;
    {
        FfmpegLiveInput input({"lavfi", "sine=frequency=1000:sample_rate=48000 [out1]; "
                                        "testsrc2=size=160x90:rate=30 [out0]", {}},
                              {}, lasting);
        REQUIRE(wait_until([&] { return lasting.buffer().fill() > 0; }, 5000));
    }
    CHECK(lasting.buffer().fill() > 0);
}

namespace {

/// A stretch of a test file's sound: a 1 kHz tone at half level, the same
/// on each channel.
struct Tone {
    int rate = 0;
    int channels = 0;
    double seconds = 0.0;
};

/// A muxer's context, its file closed and the context freed when it goes.
struct OutputFile {
    AVFormatContext* ctx = nullptr;
    OutputFile() = default;
    OutputFile(const OutputFile&) = delete;
    OutputFile& operator=(const OutputFile&) = delete;
    ~OutputFile()
    {
        if (ctx != nullptr) {
            avio_closep(&ctx->pb);
            avformat_free_context(ctx);
        }
    }
};

/// Writes ``path``: a NUT file with a small grey picture 10 times a second,
/// and MP2 sound of ``tones`` one after another in one stream, each made by
/// an encoder of its own. MP2 says its rate and channels in each frame, so
/// the decoded sound changes them where the tones change, as a stream that
/// switches programme does. Empty when written; what this FFmpeg lacks when
/// it cannot write or read such a file.
std::string write_tones(const std::filesystem::path& path, const std::vector<Tone>& tones)
{
    const AVCodec* mp2 = avcodec_find_encoder(AV_CODEC_ID_MP2);
    if (mp2 == nullptr || avcodec_find_decoder(AV_CODEC_ID_MP2) == nullptr
        || avcodec_find_decoder(AV_CODEC_ID_RAWVIDEO) == nullptr
        || av_guess_format("nut", nullptr, nullptr) == nullptr
        || av_find_input_format("nut") == nullptr) {
        return "this FFmpeg cannot write MP2 and raw pictures into NUT, or read them back";
    }
    constexpr int picture_side = 16;
    constexpr AVRational picture_rate{10, 1};
    OutputFile out;
    REQUIRE(avformat_alloc_output_context2(&out.ctx, nullptr, "nut", path.string().c_str()) >= 0);

    AVStream* video = avformat_new_stream(out.ctx, nullptr);
    REQUIRE(video != nullptr);
    video->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
    video->codecpar->codec_id = AV_CODEC_ID_RAWVIDEO;
    video->codecpar->codec_tag = avcodec_pix_fmt_to_codec_tag(AV_PIX_FMT_RGB24);
    video->codecpar->format = AV_PIX_FMT_RGB24;
    video->codecpar->width = picture_side;
    video->codecpar->height = picture_side;
    video->time_base = av_inv_q(picture_rate);

    // The sound stream as the first tone's encoder describes it.
    std::vector<seventhslide::audio::CodecPtr> encoders;
    for (const Tone& tone : tones) {
        seventhslide::audio::CodecPtr enc(avcodec_alloc_context3(mp2));
        REQUIRE(enc);
        enc->sample_fmt = AV_SAMPLE_FMT_S16;
        enc->sample_rate = tone.rate;
        av_channel_layout_default(&enc->ch_layout, tone.channels);
        enc->bit_rate = tone.channels == 1 ? 128000 : 192000;
        enc->time_base = AVRational{1, tone.rate};
        REQUIRE(avcodec_open2(enc.get(), mp2, nullptr) >= 0);
        encoders.push_back(std::move(enc));
    }
    AVStream* sound = avformat_new_stream(out.ctx, nullptr);
    REQUIRE(sound != nullptr);
    REQUIRE(avcodec_parameters_from_context(sound->codecpar, encoders.front().get()) >= 0);
    sound->time_base = encoders.front()->time_base;

    REQUIRE(avio_open(&out.ctx->pb, path.string().c_str(), AVIO_FLAG_WRITE) >= 0);
    REQUIRE(avformat_write_header(out.ctx, nullptr) >= 0);

    seventhslide::audio::PacketPtr packet(av_packet_alloc());
    REQUIRE(packet);
    const auto put = [&](AVStream* to, AVRational from) {
        av_packet_rescale_ts(packet.get(), from, to->time_base);
        packet->stream_index = to->index;
        REQUIRE(av_interleaved_write_frame(out.ctx, packet.get()) >= 0);
    };

    double total = 0.0;
    for (std::size_t t = 0; t < tones.size(); ++t) {
        const Tone& tone = tones[t];
        AVCodecContext* enc = encoders[t].get();
        // Where this tone starts, in its encoder's time base (its samples).
        const auto offset = static_cast<std::int64_t>(std::llround(total * tone.rate));
        seventhslide::audio::FramePtr block(av_frame_alloc());
        REQUIRE(block);
        block->nb_samples = enc->frame_size;
        block->format = enc->sample_fmt;
        block->sample_rate = enc->sample_rate;
        REQUIRE(av_channel_layout_copy(&block->ch_layout, &enc->ch_layout) >= 0);
        REQUIRE(av_frame_get_buffer(block.get(), 0) >= 0);
        const auto drain = [&] {
            while (avcodec_receive_packet(enc, packet.get()) >= 0) {
                packet->pts += offset;
                packet->dts += offset;
                put(sound, enc->time_base);
            }
        };
        const auto samples = static_cast<std::int64_t>(tone.seconds * tone.rate);
        for (std::int64_t at = 0; at < samples; at += enc->frame_size) {
            REQUIRE(av_frame_make_writable(block.get()) >= 0);
            auto* pcm = reinterpret_cast<std::int16_t*>(block->data[0]);
            for (int i = 0; i < enc->frame_size; ++i) {
                const double v = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0
                                                 * static_cast<double>(at + i) / tone.rate);
                for (int c = 0; c < tone.channels; ++c) {
                    pcm[i * tone.channels + c] = static_cast<std::int16_t>(std::lround(v * 32767.0));
                }
            }
            block->pts = at;
            REQUIRE(avcodec_send_frame(enc, block.get()) >= 0);
            drain();
        }
        REQUIRE(avcodec_send_frame(enc, nullptr) >= 0);
        drain();
        total += tone.seconds;
    }

    // The picture, all the way through.
    const auto pictures = static_cast<std::int64_t>(total * av_q2d(picture_rate));
    for (std::int64_t k = 0; k < pictures; ++k) {
        REQUIRE(av_new_packet(packet.get(), picture_side * picture_side * 3) >= 0);
        std::fill_n(packet->data, packet->size, std::uint8_t{0x80});
        packet->pts = k;
        packet->dts = k;
        packet->duration = 1;
        packet->flags |= AV_PKT_FLAG_KEY;
        put(video, av_inv_q(picture_rate));
    }
    REQUIRE(av_write_trailer(out.ctx) >= 0);
    return {};
}

/// The frequency of a tone in ``channel`` of interleaved stereo ``block``,
/// by how often it crosses zero.
double frequency(const std::vector<float>& block, std::size_t channel)
{
    const std::size_t frames = block.size() / seventhslide::audio::k_channels;
    int crossings = 0;
    for (std::size_t i = 1; i < frames; ++i) {
        const bool was = block[(i - 1) * seventhslide::audio::k_channels + channel] >= 0.0f;
        const bool is = block[i * seventhslide::audio::k_channels + channel] >= 0.0f;
        crossings += was != is ? 1 : 0;
    }
    return crossings / 2.0 * seventhslide::audio::k_sample_rate / static_cast<double>(frames);
}

}  // namespace

TEST_CASE("A live input whose sound changes rate and channels keeps its pitch and level",
          "[live][ffmpeg]")
{
    seventhslide::test::ensure_qt_application();
    namespace audio = seventhslide::audio;
    std::vector<Tone> tones;
    SECTION("mono at 44.1 kHz, then stereo at 48 kHz")
    {
        tones = {{44100, 1, 1.0}, {48000, 2, 1.0}};
    }
    SECTION("its rate alone")
    {
        tones = {{48000, 2, 1.0}, {44100, 2, 1.0}};
    }
    SECTION("its channels alone")
    {
        tones = {{48000, 2, 1.0}, {48000, 1, 1.0}};
    }
    seventhslide::test::TempDir dir;
    const auto path = dir.path / "tones.nut";
    if (const std::string missing = write_tones(path, tones); !missing.empty()) {
        SKIP(missing);
    }
    audio::StreamSource heard;
    {
        // Read through to its end (in two seconds, paced by its stamps),
        // and let go before it opens the file again.
        FfmpegLiveInput input({"", path.string(), {}}, {}, heard);
        REQUIRE(wait_until(
            [&] { return input.problem().find("stopped sending") != std::string::npos; }));
    }
    // It keeps the newest 0.67 s: all of it the second tone.
    REQUIRE(heard.buffer().fill() > audio::k_sample_rate / 2);
    // The first 10 ms read fade in from older sound (what piled up unread is
    // dropped), so the second half is measured.
    std::vector<float> block(std::size_t{4800} * audio::k_channels);
    heard.read(block.data(), 4800);
    block.erase(block.begin(), block.begin() + static_cast<std::ptrdiff_t>(block.size() / 2));
    CHECK(frequency(block, 0) == Catch::Approx(1000.0).epsilon(0.03));
    CHECK(frequency(block, 1) == Catch::Approx(1000.0).epsilon(0.03));
    float loudest = 0.0f;
    float apart = 0.0f;
    for (std::size_t i = 0; i < block.size(); i += audio::k_channels) {
        loudest = std::max(loudest, std::abs(block[i]));
        apart = std::max(apart, std::abs(block[i] - block[i + 1]));
    }
    // At its level, the same on both sides.
    CHECK(loudest == Catch::Approx(0.5f).margin(0.05f));
    CHECK(apart < 0.05f);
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
    seventhslide::audio::StreamSource sound;
    FfmpegLiveInput input(std::move(spec), {}, sound);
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
        seventhslide::audio::StreamSource sound;
        FfmpegLiveInput input(std::move(spec), {}, sound);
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

/// When a paced reader can read.
struct Reader {
    /// When it first asks for a packet: what came before was read ahead as
    /// the input opened, and is there already.
    double first_ask = 0.0;
    /// Held up (its computer busy) from ``stall_from`` until ``stall_to``:
    /// what comes meanwhile waits for it. The first to come was waited for,
    /// as a reader held up inside its read.
    double stall_from = 0.0;
    double stall_to = 0.0;
    /// The packet whose read took long though it was there already (the
    /// reader held up inside it): it seems waited for.
    int slow_read = -1;

    /// ``t``, or the end of the stall it falls in.
    [[nodiscard]] double free_at(double t) const
    {
        return t >= stall_from && t < stall_to ? stall_to : t;
    }
};

/// One reader handing on packets as a pacer says, each packet arriving at
/// ``arrive(k)`` seconds stamped ``stamp(k)``: how long after it arrived each
/// was handed on, in seconds. The reader waited for a packet that came after
/// it asked for it, however soon after, and takes no time to decode.
template <class Arrive, class Stamp>
std::vector<double> paced_delays(bool real_time, int packets, Arrive arrive, Stamp stamp,
                                 Reader reader = {})
{
    StampPacer pacer(real_time);
    const StampPacer::Clock::time_point origin{};
    double asks = reader.first_ask;
    std::vector<double> delays;
    delays.reserve(static_cast<std::size_t>(packets));
    for (int k = 0; k < packets; ++k) {
        const double came = arrive(k);
        const bool waited = came > asks || k == reader.slow_read;
        const double now = reader.free_at(std::max(asks, came));
        const auto at = origin + std::chrono::duration_cast<StampPacer::Clock::duration>(
                                     std::chrono::duration<double>(now));
        const auto held = pacer.wait(stamp(k), at, waited);
        asks = reader.free_at(now + std::chrono::duration<double>(held).count());
        delays.push_back(asks - came);
    }
    return delays;
}

/// The longest of ``delays`` from the ``from``-th on.
double longest_from(const std::vector<double>& delays, int from)
{
    return *std::max_element(delays.begin() + from, delays.end());
}

/// 30 a second, each second one sent with the one before it.
double in_pairs(int k)
{
    return (k - k % 2) / 30.0;
}

/// Whether, from the ``from``-th on, each sent with the one before it (as
/// ``in_pairs``) was held about a 30th of a second.
bool evened_from(const std::vector<double>& delays, int from)
{
    for (std::size_t k = static_cast<std::size_t>(from) | 1U; k < delays.size(); k += 2) {
        if (delays[k] < 0.025 || delays[k] > 0.05) {
            return false;
        }
    }
    return true;
}

/// Pictures with B-frames, sent I0 P3 B1 B2 P6 B4 B5 ...: where the k-th
/// sent is shown.
int shown_at(int k)
{
    if (k == 0) {
        return 0;
    }
    const int group = (k - 1) / 3;
    constexpr int at[] = {3, 1, 2};
    return 3 * group + at[(k - 1) % 3];
}

/// Pictures stamped 67 ms ahead of the sound sent with them: every other
/// packet is sound, stamped as it is sent.
double interleaved_stamp(int k)
{
    return (k / 2) / 30.0 + (k % 2 == 0 ? 2.0 / 30.0 : 0.0);
}

} // namespace

TEST_CASE("A paced input waits for its stamps, and a jump in them starts the clock again",
          "[live][ffmpeg]")
{
    StampPacer pacer(false);
    const StampPacer::Clock::time_point t0{};
    CHECK(pacer.wait(100.0, t0, false) == Ms(0));
    CHECK(pacer.wait(100.25, t0, false) == Ms(250));
    CHECK(pacer.wait(100.25, t0 + Ms(400), false) == Ms(0));
    CHECK(pacer.wait(103.0, t0 + Ms(400), false) == Ms(2600));
    // Past five seconds ahead: the clock starts again from this packet.
    CHECK(pacer.wait(200.0, t0 + Ms(400), false) == Ms(0));
    CHECK(pacer.wait(200.5, t0 + Ms(400), false) == Ms(500));
}

TEST_CASE("A real-time input whose sender's clock runs fast or slow builds no delay",
          "[live][ffmpeg]")
{
    // 30 pictures a second for ten minutes, sent in pairs, stamped by a clock
    // 0.1% fast, 0.1% slow, or 1% slow: still evened out.
    constexpr int packets = 30 * 600;
    for (const double rate : {1.001, 0.999, 0.99}) {
        INFO(rate);
        const auto delays =
            paced_delays(true, packets, in_pairs, [rate](int k) { return rate * k / 30.0; });
        CHECK(longest_from(delays, 0) < 0.1);
        CHECK(delays.back() < 0.05);
        CHECK(evened_from(delays, 2));
    }

    // Paced by its stamps, the fast one falls behind by the clocks'
    // difference: 0.6 s after ten minutes.
    const auto paced = paced_delays(
        false, packets, [](int k) { return k / 30.0; }, [](int k) { return 1.001 * k / 30.0; });
    CHECK(paced.back() > 0.5);
}

TEST_CASE("A real-time input's late packets move its clock only when they came late",
          "[live][ffmpeg]")
{
    const StampPacer::Clock::time_point t0{};
    // Started; a packet 0.5 s late that was there already moves nothing.
    StampPacer behind(true);
    CHECK(behind.wait(0.0, t0, true) == Ms(0));
    CHECK(behind.wait(0.2, t0 + Ms(700), false) == Ms(0));
    CHECK(behind.wait(0.9, t0 + Ms(700), false) == Ms(186));

    // One the reader waited for moves it by the slack, 100 ms.
    StampPacer late(true);
    CHECK(late.wait(0.0, t0, true) == Ms(0));
    CHECK(late.wait(0.2, t0 + Ms(700), true) == Ms(0));
    CHECK(late.wait(0.9, t0 + Ms(700), false) == Ms(286));

    // One stamped before the latest (a B-frame) moves nothing.
    StampPacer reordered(true);
    CHECK(reordered.wait(0.0, t0, true) == Ms(0));
    CHECK(reordered.wait(0.5, t0 + Ms(200), true) == Ms(292));
    CHECK(reordered.wait(0.1, t0 + Ms(600), true) == Ms(0));
    CHECK(reordered.wait(0.9, t0 + Ms(600), false) == Ms(286));

    // Nor does anything before the clock starts: what is there already when
    // the reader first asks.
    StampPacer opened(true);
    CHECK(opened.wait(0.0, t0 + Ms(700), false) == Ms(0));
    CHECK(opened.wait(0.5, t0 + Ms(700), false) == Ms(0));
    CHECK(opened.wait(0.6, t0 + Ms(800), true) == Ms(0));
    CHECK(opened.wait(0.9, t0 + Ms(800), false) == Ms(295));
}

TEST_CASE("A real-time input's pictures that come in pairs are handed on one by one",
          "[live][ffmpeg]")
{
    // The first pair comes before the clock starts.
    constexpr int packets = 30 * 60;
    const auto delays = paced_delays(true, packets, in_pairs, [](int k) { return k / 30.0; });
    for (int k = 3; k < packets; k += 2) {
        INFO(k);
        REQUIRE(delays[static_cast<std::size_t>(k)] > 0.025);
        REQUIRE(delays[static_cast<std::size_t>(k)] < 0.05);
    }
    for (int k = 0; k < packets; k += 2) {
        INFO(k);
        REQUIRE(delays[static_cast<std::size_t>(k)] < 0.005);
    }
}

TEST_CASE("A real-time input stamped out of order builds no delay", "[live][ffmpeg]")
{
    // Ten minutes at 30 a second, by a sender clock 0.1% fast.
    constexpr int packets = 30 * 600;
    constexpr double fast = 1.001;
    const auto arrive = [](int k) { return k / 30.0; };

    const auto reordered =
        paced_delays(true, packets, arrive, [](int k) { return fast * shown_at(k) / 30.0; });
    CHECK(longest_from(reordered, 0) < 0.1);
    CHECK(reordered.back() < 0.05);

    const auto interleaved = paced_delays(
        true, 2 * packets, [](int k) { return (k / 2) / 30.0; },
        [](int k) { return fast * interleaved_stamp(k); });
    CHECK(longest_from(interleaved, 0) < 0.1);
    CHECK(interleaved.back() < 0.05);
}

TEST_CASE("A real-time input whose stamps start again or jump is paced from there",
          "[live][ffmpeg]")
{
    // 30 a second, sent in pairs; ten seconds in, the stamps start again
    // from 0, or jump 2 s or 100 s ahead: evened out from the next pair on.
    constexpr int packets = 600;
    const auto restarted = paced_delays(true, packets, in_pairs, [](int k) {
        return k < 300 ? k / 30.0 : (k - 300) / 30.0;
    });
    CHECK(longest_from(restarted, 0) < 0.1);
    CHECK(evened_from(restarted, 302));
    for (const double jump : {2.0, 100.0}) {
        INFO(jump);
        const auto jumped = paced_delays(true, packets, in_pairs, [jump](int k) {
            return k < 300 ? k / 30.0 : jump + k / 30.0;
        });
        CHECK(longest_from(jumped, 0) < 0.1);
        CHECK(evened_from(jumped, 302));
    }

    // Half a second ahead is waited for, and held for no more than two
    // seconds before the reader is found behind and catches up.
    const auto half = paced_delays(true, 2 * packets, in_pairs, [](int k) {
        return k < 300 ? k / 30.0 : 0.5 + k / 30.0;
    });
    CHECK(longest_from(half, 0) < 0.55);
    CHECK(longest_from(half, 300 + 60) < 0.05);
    CHECK(evened_from(half, 300 + 60));
}

TEST_CASE("A real-time input that comes unevenly holds no more than its unevenness",
          "[live][ffmpeg]")
{
    // Ten minutes at 30 a second, every seventh picture 60 ms late (the next
    // comes with it).
    constexpr int packets = 30 * 600;
    const auto delays = paced_delays(
        true, packets,
        [](int k) {
            const double sent = k / 30.0;
            const int nth = k % 7;
            if (nth == 0) {
                return sent + 0.06;
            }
            return nth == 1 ? std::max(sent, (k - 1) / 30.0 + 0.06) : sent;
        },
        [](int k) { return k / 30.0; });
    CHECK(longest_from(delays, 0) < 0.07);
    CHECK(longest_from(delays, packets - 300) < 0.07);
}

TEST_CASE("A real-time input whose sender pauses and goes on where it was holds no delay",
          "[live][ffmpeg]")
{
    // 30 a second, sent in pairs, three seconds' pause ten seconds in, the
    // stamps going on from where they were: evened out again within two
    // seconds.
    const auto delays = paced_delays(
        true, 30 * 60, [](int k) { return in_pairs(k) + (k < 300 ? 0.0 : 3.0); },
        [](int k) { return k / 30.0; });
    CHECK(longest_from(delays, 0) < 0.05);
    CHECK(evened_from(delays, 300 + 60));
}

TEST_CASE("A real-time input sent faster than real time is paced by its stamps",
          "[live][ffmpeg]")
{
    // 30 a second of stamps, sent ten times as fast as the link takes them,
    // or all there at once (a sender held back only by the reader): ten
    // seconds of them in about ten seconds once the first are caught up.
    constexpr int packets = 30 * 60;
    for (const double sent_per_second : {300.0, 0.0}) {
        INFO(sent_per_second);
        const auto arrive = [sent_per_second](int k) {
            return sent_per_second > 0.0 ? k / sent_per_second : 0.0;
        };
        const auto delays = paced_delays(true, packets, arrive, [](int k) { return k / 30.0; });
        const auto handed = [&](int k) { return arrive(k) + delays[static_cast<std::size_t>(k)]; };
        CHECK(handed(1500) - handed(1200) > 9.5);
        CHECK(handed(1500) - handed(1200) < 10.0);
    }
}

TEST_CASE("A real-time input's packets read ahead as it opened are caught up at once",
          "[live][ffmpeg]")
{
    // 30 a second; the reader first asks a second in.
    constexpr int packets = 30 * 60;
    const auto delays = paced_delays(
        true, packets, [](int k) { return k / 30.0; }, [](int k) { return k / 30.0; },
        Reader{.first_ask = 1.0});
    // The first second's are handed on as the reader asks, then each as it
    // comes.
    for (int k = 0; k < 30; ++k) {
        INFO(k);
        REQUIRE(delays[static_cast<std::size_t>(k)] < 1.0 - k / 30.0 + 0.001);
    }
    CHECK(longest_from(delays, 30) < 0.05);

    // Sound comes 10 ms after its picture, and the reader first asks between
    // the two: the sound it waited for is behind its picture's stamp, and
    // does not start the clock.
    const auto interleaved = paced_delays(
        true, 2 * packets, [](int k) { return (k / 2) / 30.0 + (k % 2 == 1 ? 0.01 : 0.0); },
        interleaved_stamp, Reader{.first_ask = 1.005});
    CHECK(longest_from(interleaved, 61) < 0.02);

    // A read in what was read ahead seems waited for (the reader held up
    // inside it): the clock starts behind, and stops within a second.
    const auto slow = paced_delays(
        true, packets, [](int k) { return k / 30.0; }, [](int k) { return k / 30.0; },
        Reader{.first_ask = 1.0, .slow_read = 10});
    CHECK(longest_from(slow, 90) < 0.05);

    // A server's last two seconds come first, four times as fast as they
    // were sent, then the rest as it is sent.
    const auto cached = paced_delays(
        true, packets, [](int k) { return k < 60 ? k / 120.0 : (k - 60) / 30.0 + 0.5; },
        [](int k) { return k / 30.0; });
    CHECK(longest_from(cached, 90) < 0.05);
}

TEST_CASE("A real-time input whose reader is held up catches up at once", "[live][ffmpeg]")
{
    // 30 a second for a minute, the reader held up for three seconds ten
    // seconds in. What came meanwhile is handed on as it is free again, and
    // what comes after within the slack (100 ms) of when it came.
    constexpr int packets = 30 * 60;
    const auto arrive = [](int k) { return k / 30.0; };
    const Reader held{.stall_from = 10.0, .stall_to = 13.0};

    const auto in_order = paced_delays(true, packets, arrive, arrive, held);
    CHECK(in_order[389] < 0.15);
    CHECK(longest_from(in_order, 390) < 0.15);
    CHECK(in_order.back() < 0.05);

    const auto reordered =
        paced_delays(true, packets, arrive, [](int k) { return shown_at(k) / 30.0; }, held);
    CHECK(longest_from(reordered, 390) < 0.15);
    CHECK(reordered.back() < 0.05);

    const auto interleaved = paced_delays(
        true, 2 * packets, [](int k) { return (k / 2) / 30.0; }, interleaved_stamp, held);
    CHECK(longest_from(interleaved, 780) < 0.15);
    CHECK(interleaved.back() < 0.05);
}

TEST_CASE("A real-time input's burst after its sender stalls is handed on at once",
          "[live][ffmpeg]")
{
    // 30 a second for a minute; what should come over the second second, or
    // over three seconds ten seconds in, comes all at once at their end.
    constexpr int packets = 30 * 60;
    const auto stamp = [](int k) { return k / 30.0; };
    const auto short_stall = paced_delays(
        true, packets, [](int k) { return k >= 30 && k < 60 ? 2.0 : k / 30.0; }, stamp);
    CHECK(longest_from(short_stall, 0) < 0.15);
    CHECK(short_stall.back() < 0.05);

    const auto long_stall = paced_delays(
        true, packets, [](int k) { return k >= 300 && k < 390 ? 13.0 : k / 30.0; }, stamp);
    CHECK(longest_from(long_stall, 0) < 0.15);
    CHECK(long_stall.back() < 0.05);

    // The same, each 3 ms after the one before as fast as the link takes
    // them, the rest sent on time after.
    const auto spread = paced_delays(
        true, packets,
        [](int k) {
            if (k < 300) {
                return k / 30.0;
            }
            if (k < 390) {
                return 13.0 + (k - 300) * 0.003;
            }
            return std::max(k / 30.0, 13.0 + 89 * 0.003);
        },
        stamp);
    CHECK(longest_from(spread, 0) < 0.15);
    CHECK(spread.back() < 0.05);
}
