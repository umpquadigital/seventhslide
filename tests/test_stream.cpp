// An SRT or RTMP stream, or a recording: the rules its few settings follow, and
// the streamer end to end, with a receiver, a server or a player reading what
// arrives the way OBS, a decoder or a service does.

extern "C" {
#include <libavformat/avio.h>
#include <libavutil/log.h>
}

#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "stream_test_receiver.hpp"
#include "test_wait.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>
#include <seventhslide/stream/stream_settings.hpp>
#include <seventhslide/stream/streamer.hpp>
#include <seventhslide/util/frame_ratio.hpp>

#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <numbers>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/resource.h>
#endif

using namespace seventhslide::stream;
using seventhslide::test::StreamTestReceiver;
using namespace std::chrono_literals;

namespace {

/// Settings for a stream of ``codec`` that waits on a free port. Skips the test
/// where FFmpeg cannot send SRT.
[[nodiscard]] StreamSettings on_free_port(VideoCodec codec)
{
    if (!srt_supported()) {
        SKIP("this FFmpeg cannot send SRT");
    }
    const StreamSettings s{.port = seventhslide::test::free_udp_port(), .codec = codec};
    REQUIRE(s.port > 0);
    return s;
}

/// Stream settings for a test, on a free port: H.264 where this computer
/// encodes it, else whatever it does. Skips the test where it cannot stream.
[[nodiscard]] StreamSettings streamable(SrtMode mode)
{
    auto s = on_free_port(VideoCodec::H264);
    s.mode = mode;
    s.host = mode == SrtMode::Caller ? "127.0.0.1" : "";
    if (usable_encoders(VideoCodec::H264).empty()) {
        if (usable_encoders(VideoCodec::H265).empty()) {
            SKIP("no H.264/H.265 encoder opens here");
        }
        s.codec = VideoCodec::H265;
    }
    return s;
}

/// An RTMP stream to ``server``, which a test runs on a free port. Skips the
/// test where this computer cannot stream so.
[[nodiscard]] StreamSettings rtmp_to(const std::string& server)
{
    if (!rtmp_supported() || usable_encoders(VideoCodec::H264).empty()) {
        SKIP("this FFmpeg cannot send RTMP, or no H.264 encoder opens here");
    }
    auto s = new_stream(StreamKind::Rtmp);
    s.server = server;
    s.stream_key = "abc-def?x=1";
    return s;
}

/// A recording in ``folder``. Skips the test where this computer cannot encode
/// one.
[[nodiscard]] StreamSettings recording_in(const std::filesystem::path& folder)
{
    if (usable_encoders(VideoCodec::H264).empty()) {
        SKIP("no H.264 encoder opens here");
    }
    auto s = new_stream(StreamKind::Recording);
    s.folder = folder.string();
    s.file_name = "Sunday";
    return s;
}

/// A folder of a test's own, removed after it.
struct TestFolder {
    QTemporaryDir dir;
    std::filesystem::path path{dir.path().toStdU16String()};

    /// The names of the files in it.
    [[nodiscard]] std::vector<std::string> files() const
    {
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(path)) {
            names.push_back(entry.path().filename().string());
        }
        std::ranges::sort(names);
        return names;
    }
};

/// ``key``'s own certificate as PEM, for the host "localhost" by its
/// alternative name: OpenSSL 4 reads no other.
[[nodiscard]] std::string localhost_certificate(const seventhslide::crypto::SigningKey& key)
{
    const auto reading = [](const std::string& pem) {
        return std::unique_ptr<BIO, decltype(&BIO_free)>(
            BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), &BIO_free);
    };
    const std::string plain = key.certificate_pem("localhost");
    const std::string secret = key.pem();
    const std::unique_ptr<X509, decltype(&X509_free)> certificate(
        PEM_read_bio_X509(reading(plain).get(), nullptr, nullptr, nullptr), &X509_free);
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> signer(
        PEM_read_bio_PrivateKey(reading(secret).get(), nullptr, nullptr, nullptr), &EVP_PKEY_free);
    const std::unique_ptr<X509_EXTENSION, decltype(&X509_EXTENSION_free)> name(
        X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, "DNS:localhost"),
        &X509_EXTENSION_free);
    REQUIRE(certificate);
    REQUIRE(signer);
    REQUIRE(name);
    REQUIRE(X509_add_ext(certificate.get(), name.get(), -1) == 1);
    REQUIRE(X509_sign(certificate.get(), signer.get(), nullptr) > 0);
    const std::unique_ptr<BIO, decltype(&BIO_free)> out(BIO_new(BIO_s_mem()), &BIO_free);
    REQUIRE(PEM_write_bio_X509(out.get(), certificate.get()) == 1);
    char* text = nullptr;
    const long size = BIO_get_mem_data(out.get(), &text);
    return {text, static_cast<std::size_t>(size)};
}

/// "127.0.0.1:port", the port free.
[[nodiscard]] std::string free_server()
{
    const int port = seventhslide::test::free_tcp_port();
    REQUIRE(port > 0);
    return "127.0.0.1:" + std::to_string(port);
}

/// FFmpeg's RTMP server takes any application and key, and says in its log
/// when they are not those it was opened with.
class RtmpServerLog {
public:
    RtmpServerLog()
    {
        const std::lock_guard lock(mu_);
        wrong_ = false;
        av_log_set_callback(&RtmpServerLog::line);
    }
    ~RtmpServerLog() { av_log_set_callback(&av_log_default_callback); }

    [[nodiscard]] static bool wrong_address()
    {
        const std::lock_guard lock(mu_);
        return wrong_;
    }

private:
    static void line(void*, int, const char* format, va_list args)
    {
        std::array<char, 512> text{};
        std::vsnprintf(text.data(), text.size(), format, args);
        const std::string_view said(text.data());
        if (said.starts_with("Unexpected stream") || said.starts_with("App field don't match")) {
            const std::lock_guard lock(mu_);
            wrong_ = true;
        }
    }

    static inline std::mutex mu_;
    static inline bool wrong_ = false;
};

using seventhslide::test::wait_until;

/// Each encoder tried is held until let go, or for 10 s at most, and then
/// refused.
struct HeldEncoderTrial {
    std::atomic<bool> trying{false};

    HeldEncoderTrial()
    {
        set_encoder_trial_for_tests([this](const std::string&) {
            trying = true;
            std::unique_lock lock(mu_);
            released_cv_.wait_for(lock, 10s, [this] { return released_; });
            return false;
        });
    }
    ~HeldEncoderTrial()
    {
        let_go();
        // Waits for the probe still running.
        set_encoder_trial_for_tests({});
    }

    void let_go()
    {
        {
            const std::lock_guard lock(mu_);
            released_ = true;
        }
        released_cv_.notify_all();
    }

private:
    std::mutex mu_;
    std::condition_variable released_cv_;
    bool released_ = false;
};

/// The most a test waits for what comes in a second: what a receiver reads, a
/// probe's end.
std::chrono::milliseconds long_enough()
{
    return std::chrono::milliseconds(seventhslide::test::scaled(10000));
}

/// Declared before a Streamer, waits after it for the stream it stopped, which
/// may still read what the test gave it or be ending its file.
struct StreamsEnded {
    ~StreamsEnded() { (void)Streamer::finish_stopped(long_enough()); }
};

/// A tone, so the stream's sound is not silence.
void push_tone(Streamer& streamer, std::size_t frames)
{
    std::vector<float> block(frames * 2);
    for (std::size_t i = 0; i < frames; ++i) {
        const auto v = static_cast<float>(0.25 * std::sin(2.0 * std::numbers::pi * 440.0
                                                          * static_cast<double>(i) / 48000.0));
        block[2 * i] = v;
        block[2 * i + 1] = v;
    }
    streamer.push_audio(block.data(), frames);
}

/// Record ``pictures`` pictures as ``settings`` say, then stop and wait for
/// the file to be ended. Its name.
std::string record(const StreamSettings& settings, int pictures)
{
    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    const std::vector<std::uint8_t> white(320 * 180 * 4, 0xFF);
    streamer.submit_picture(white.data(), 320, 180, 320 * 4);
    push_tone(streamer, 4800);
    REQUIRE(wait_until([&] { return streamer.pictures_sent() >= pictures; }, long_enough()));
    CHECK(streamer.status().state == StreamState::Sending);
    std::string file = streamer.status().file;
    streamer.stop();
    REQUIRE(Streamer::finish_stopped(long_enough()));
    return file;
}

}  // namespace

TEST_CASE("Stream settings check what the operator gave", "[stream]")
{
    StreamSettings s;
    CHECK(validate(s).empty());  // waiting on port 9000, as a new one is

    s.port = 0;
    CHECK_FALSE(validate(s).empty());
    s.port = 65536;
    CHECK_FALSE(validate(s).empty());
    s.port = 9000;

    // A caller needs somewhere to call before it sends, but may be saved
    // without (the editor asks for the address next); an address is a host,
    // not a URL.
    s.mode = SrtMode::Caller;
    CHECK(validate(s).empty());
    CHECK_FALSE(missing_to_send(s).empty());
    s.host = "studio.local";
    CHECK(validate(s).empty());
    CHECK(missing_to_send(s).empty());
    s.host = "srt://studio.local";
    CHECK_FALSE(validate(s).empty());
    s.host = "studio.local:9000";
    CHECK_FALSE(validate(s).empty());
    s.host = "fd00::12";  // IPv6 has its colons
    CHECK(validate(s).empty());
    // A listener waits on every address: what it kept from calling is not
    // used, so not checked.
    s.mode = SrtMode::Listener;
    s.host = "studio.local:9000";
    CHECK(validate(s).empty());
    s.mode = SrtMode::Caller;
    s.host = "192.168.1.20";

    // SRT's passphrase limits.
    s.passphrase = "short";
    CHECK_FALSE(validate(s).empty());
    s.passphrase = "long enough phrase";
    CHECK(validate(s).empty());
    s.passphrase = std::string(80, 'x');
    CHECK_FALSE(validate(s).empty());
    s.passphrase.clear();

    s.bitrate_kbps = 100;
    CHECK_FALSE(validate(s).empty());
    s.bitrate_kbps = 8000;
    CHECK(validate(s).empty());
}

TEST_CASE("An RTMP stream's settings are its server's address and its key", "[stream]")
{
    auto s = new_stream(StreamKind::Rtmp);
    // The one codec every service takes.
    CHECK(s.codec == VideoCodec::H264);
    // Saved one at a time; it is sent only with both.
    CHECK(validate(s).empty());
    CHECK(address_text(s).empty());
    CHECK(missing_to_send(s) == "Enter the server to stream to.");
    s.server = "rtmps://a.rtmps.youtube.com/live2";
    CHECK(validate(s).empty());
    CHECK(missing_to_send(s) == "Enter the stream key.");
    s.stream_key = "abcd-efgh";
    CHECK(missing_to_send(s).empty());

    for (const char* wrong : {"a.rtmps.youtube.com/live2", "https://youtube.com", "rtmp://",
                              "rtmp:///live2", "rtmp://a host/live2"}) {
        INFO(wrong);
        s.server = wrong;
        CHECK_FALSE(validate(s).empty());
    }

    // Shown and told without what may be secret: some services put the key
    // in the path, some servers want a login.
    s.server = "rtmp://user:secret@live.example.com:1936/app/secret?secret";
    CHECK(validate(s).empty());
    CHECK(address_text(s) == "rtmp://live.example.com:1936");
}

TEST_CASE("A recording's settings are its folder and its files' name", "[stream]")
{
    auto s = new_stream(StreamKind::Recording);
    CHECK(s.codec == VideoCodec::H264);
    CHECK(address_text(s) == "Recording");
    CHECK(validate(s).empty());
    CHECK(missing_to_send(s) == "Choose the folder to record to.");
    s.folder = "/recordings";
    CHECK(missing_to_send(s).empty());
}

TEST_CASE("A stream's preset trades delay for reliability and bandwidth", "[stream]")
{
    CHECK(latency_ms(StreamPreset::LowDelay) < latency_ms(StreamPreset::Reliable));
    CHECK(keyframe_seconds(StreamPreset::LowDelay) <= keyframe_seconds(StreamPreset::Reliable));

    // Automatic: less for reliable, less for H.265, in proportion to area.
    const int low_265 = auto_bitrate_kbps(VideoCodec::H265, StreamPreset::LowDelay, 1920, 1080);
    const int low_264 = auto_bitrate_kbps(VideoCodec::H264, StreamPreset::LowDelay, 1920, 1080);
    const int rel_265 = auto_bitrate_kbps(VideoCodec::H265, StreamPreset::Reliable, 1920, 1080);
    CHECK(low_265 < low_264);
    CHECK(rel_265 < low_265);
    CHECK(auto_bitrate_kbps(VideoCodec::H265, StreamPreset::LowDelay, 1280, 720)
          == static_cast<int>(std::int64_t{low_265} * 1280 * 720 / (1920 * 1080)));
    // Kept within what a link can take.
    CHECK(auto_bitrate_kbps(VideoCodec::H264, StreamPreset::Reliable, 160, 90) >= 500);
    CHECK(auto_bitrate_kbps(VideoCodec::H264, StreamPreset::LowDelay, 7680, 4320) <= 50'000);

    // Twice the pictures want half as much again.
    CHECK(auto_bitrate_kbps(VideoCodec::H265, StreamPreset::LowDelay, 1920, 1080, 60)
          == low_265 * 3 / 2);
    CHECK(auto_bitrate_kbps(VideoCodec::H265, StreamPreset::LowDelay, 1920, 1080, 15)
          == low_265 * 3 / 4);

    StreamSettings s;
    CHECK(bitrate_kbps(s, 1920, 1080) == low_265);
    CHECK(bitrate_kbps(s, 1920, 1080, 60) > low_265);
    s.bitrate_kbps = 7000;
    CHECK(bitrate_kbps(s, 1920, 1080) == 7000);
}

TEST_CASE("A stream's address is written as a receiver is told it", "[stream]")
{
    StreamSettings s;
    s.port = 9001;
    CHECK(address_text(s) == "srt://:9001");
    // Waiting on every address, whatever address it kept from calling.
    s.host = "studio.local";
    CHECK(address_text(s) == "srt://:9001");
    s.mode = SrtMode::Caller;
    CHECK(address_text(s) == "srt://studio.local:9001");
    s.host = "fd00::12";
    CHECK(address_text(s) == "srt://[fd00::12]:9001");
}

TEST_CASE("Encoders are offered hardware first", "[stream]")
{
    for (const auto codec : {VideoCodec::H265, VideoCodec::H264}) {
        const auto candidates = encoder_candidates(codec);
        REQUIRE_FALSE(candidates.empty());
        // The software one last.
        CHECK(candidates.back().rfind("lib", 0) == 0);
        for (const auto& e : usable_encoders(codec)) {
            CHECK(std::ranges::find(candidates, e.name) != candidates.end());
            CHECK(e.hardware == (e.name.rfind("lib", 0) != 0));
        }
    }
}

TEST_CASE("A stream waits for a receiver and sends it pictures and sound",
          "[stream][live]")
{
    auto settings = streamable(SrtMode::Listener);
    // An address kept from sending to a receiver (192.0.2.1 is no one's)
    // is not where it waits: it waits on every address.
    settings.host = "192.0.2.1";
    std::atomic<int> told{0};
    const StreamsEnded ended;
    Streamer streamer;
    streamer.set_status_listener([&] { ++told; });
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    REQUIRE(wait_until([&] { return streamer.status().state == StreamState::Waiting; }, 5s));
    // The state is set before the listener is told of it.
    CHECK(wait_until([&] { return told > 0; }, 5s));

    // A picture to send, and its sound.
    std::vector<std::uint8_t> picture(320 * 180 * 4, 0x80);
    streamer.submit_picture(picture.data(), 320, 180, 320 * 4);
    push_tone(streamer, 4800);

    StreamTestReceiver receiver;
    REQUIRE(receiver.open("srt://127.0.0.1:" + std::to_string(settings.port),
                          {{"mode", "caller"}}, 15s));
    CHECK(streamer.status().state == StreamState::Sending);
    CHECK_FALSE(streamer.status().encoder.name.empty());
    CHECK(receiver.info().video_codec == (settings.codec == VideoCodec::H264 ? "h264" : "hevc"));
    CHECK(receiver.info().width == 320);
    CHECK(receiver.info().height == 180);
    CHECK(receiver.info().audio_codec == "aac");
    CHECK(receiver.info().sample_rate == 48000);
    CHECK(receiver.info().channels == 2);

    // Pictures, and the sound beside them: 30 pictures a second.
    const auto counts = receiver.read_until(20, 20, long_enough());
    CHECK(counts.video >= 20);
    CHECK(counts.audio >= 20);
    CHECK(streamer.pictures_sent() >= 20);

    streamer.stop();
    CHECK(streamer.status().state == StreamState::Stopped);
}

TEST_CASE("A stream's pictures arrive at the size they are sent at", "[stream][live]")
{
    // Sizes an encoder pads out to its block size, 360 lines to 368 and 854
    // columns to 896: the stream must say how much to crop. AMD's VAAPI
    // H.265 says nothing at 360 (1080p shows a green band) and too little
    // at 854.
    int streamed = 0;
    for (const auto codec : {VideoCodec::H265, VideoCodec::H264}) {
        if (usable_encoders(codec).empty()) {
            continue;
        }
        for (const auto& [w, h] : {std::pair{854, 480}, std::pair{640, 360}}) {
            const auto s = on_free_port(codec);
            const StreamsEnded ended;
            Streamer streamer;
            std::string error;
            REQUIRE(streamer.start(s, w, h, error));
            StreamTestReceiver receiver;
            REQUIRE(receiver.open("srt://127.0.0.1:" + std::to_string(s.port),
                                  {{"mode", "caller"}}, 15s));
            INFO(streamer.status().encoder.name << " at " << w << "x" << h);
            CHECK(receiver.info().width == w);
            CHECK(receiver.info().height == h);
            // No slide yet: black, a luma of 16.
            const auto luma = receiver.first_picture_luma(long_enough());
            REQUIRE(luma.has_value());
            CHECK(*luma > 8);
            CHECK(*luma < 24);
            ++streamed;
        }
    }
    if (streamed == 0) {
        SKIP("no H.264/H.265 encoder opens here");
    }
}

TEST_CASE("A stream is sent at its destination's frame rate", "[stream][live]")
{
    auto settings = streamable(SrtMode::Listener);
    const double rate = GENERATE(5.0, 29.97, 60.0, 120.0);
    INFO(rate << " a second");
    const StreamsEnded ended;
    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error, rate));
    StreamTestReceiver receiver;
    REQUIRE(receiver.open("srt://127.0.0.1:" + std::to_string(settings.port),
                          {{"mode", "caller"}}, 15s));
    // 29.97 as NTSC has it, to the last place.
    CHECK(receiver.info().frame_rate
          == Catch::Approx(seventhslide::util::frame_ratio(rate).rate()).epsilon(1e-5));
    CHECK(streamer.status().bitrate_kbps == bitrate_kbps(settings, 320, 180, rate));
}

TEST_CASE("A stream calls its receiver, and tries again until it answers",
          "[stream][live]")
{
    const auto settings = streamable(SrtMode::Caller);
    const StreamsEnded ended;
    // Given up on, and tried again, sooner than a stream is: a handshake on
    // loopback takes far less than a second.
    Streamer streamer(
        Streamer::Options{.retry_after_ms = 200, .connect_timeout_ms = 1000});
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    // Nobody there yet: it says so, and keeps trying.
    REQUIRE(wait_until([&] { return streamer.status().state == StreamState::Retrying; }, 10s));
    CHECK(streamer.status().error.find("srt://127.0.0.1") != std::string::npos);

    // The receiver comes up: the next try reaches it.
    StreamTestReceiver receiver;
    REQUIRE(receiver.open("srt://0.0.0.0:" + std::to_string(settings.port),
                          {{"mode", "listener"}}, 20s));
    CHECK(wait_until([&] { return streamer.status().state == StreamState::Sending; }, 5s));
    CHECK(receiver.read_until(11, 0, long_enough()).video > 10);
    streamer.stop();
}

TEST_CASE("An encrypted stream reaches only a receiver with its passphrase",
          "[stream][live]")
{
    auto settings = streamable(SrtMode::Listener);
    settings.passphrase = "a passphrase for testing";
    const StreamsEnded ended;
    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    const std::string url = "srt://127.0.0.1:" + std::to_string(settings.port);
    {
        StreamTestReceiver wrong;
        CHECK_FALSE(wrong.open(url, {{"mode", "caller"}, {"passphrase", "not the passphrase"}}, 5s));
    }
    StreamTestReceiver right;
    REQUIRE(right.open(url, {{"mode", "caller"}, {"passphrase", settings.passphrase}}, 15s));
    CHECK(right.read_until(11, 0, long_enough()).video > 10);
}

TEST_CASE("An RTMP stream reaches its server's application with its key", "[stream][live]")
{
    const std::string host = free_server();
    // As services give it, some with a slash after it.
    const auto settings = rtmp_to("rtmp://" + host + "/live2/");
    // The last two: what the server would say of another key or application.
    const std::string expected = GENERATE("live2/abc-def?x=1", "live2/other", "other/abc-def?x=1");
    INFO("a server expecting " << expected);
    const RtmpServerLog log;

    std::mutex mu;
    std::string ended_text;
    const StreamsEnded ended;
    Streamer streamer(Streamer::Options{.retry_after_ms = 200});
    // Kept as it is told: the next try's error follows it.
    streamer.set_status_listener([&] {
        const std::string told = streamer.status().error;
        if (told.find("ended the stream") != std::string::npos) {
            const std::lock_guard lock(mu);
            ended_text = told;
        }
    });
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    // Nobody there yet: it says so, without the key, and keeps trying.
    REQUIRE(wait_until([&] { return streamer.status().state == StreamState::Retrying; }, 10s));
    CHECK(streamer.status().error
          == "rtmp://" + host + " cannot be reached or refused the stream. "
             "Check the server and the stream key.");

    const std::vector<std::uint8_t> white(320 * 180 * 4, 0xFF);
    streamer.submit_picture(white.data(), 320, 180, 320 * 4);
    push_tone(streamer, 4800);
    auto server = std::make_unique<StreamTestReceiver>();
    REQUIRE(server->open("rtmp://" + host + "/" + expected, {{"listen", "1"}}, 20s));
    CHECK(streamer.status().state == StreamState::Sending);
    CHECK(log.wrong_address() == (expected != "live2/abc-def?x=1"));
    CHECK(server->info().video_codec == "h264");
    CHECK(server->info().width == 320);
    CHECK(server->info().height == 180);
    CHECK(server->info().audio_codec == "aac");
    CHECK(server->info().sample_rate == 48000);
    const auto counts = server->read_until(20, 20, long_enough());
    CHECK(counts.video >= 20);
    CHECK(counts.audio >= 20);
    CHECK(server->first_picture_luma(long_enough()).value_or(0) > 200);

    // Ended by the server so soon, the key is the likely reason.
    server.reset();
    CHECK(wait_until(
        [&] {
            const std::lock_guard lock(mu);
            return !ended_text.empty();
        },
        long_enough()));
    const std::lock_guard lock(mu);
    CHECK(ended_text.find("abc-def") == std::string::npos);
}

TEST_CASE("An RTMP server that does not answer is given up on", "[stream][live]")
{
    // The system takes the connection; nothing reads it.
    QTcpServer silent;
    REQUIRE(silent.listen(QHostAddress::LocalHost));
    const auto settings =
        rtmp_to("rtmp://127.0.0.1:" + std::to_string(silent.serverPort()) + "/live");
    const StreamsEnded ended;
    Streamer streamer(Streamer::Options{.rtmp_timeout_ms = 500});
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    CHECK(wait_until([&] { return streamer.status().state == StreamState::Retrying; },
                     long_enough()));
}

TEST_CASE("An RTMPS server is sent a stream only when its certificate is trusted", "[stream][live]")
{
    const bool trusted = GENERATE(true, false);
    INFO((trusted ? "trusted" : "not trusted"));
    const std::string port = std::to_string(seventhslide::test::free_tcp_port());
    const auto settings = rtmp_to("rtmps://localhost:" + port + "/live");

    const QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const std::string certificate = dir.filePath(QStringLiteral("cert.pem")).toStdString();
    const std::string key = dir.filePath(QStringLiteral("key.pem")).toStdString();
    const auto made = seventhslide::crypto::SigningKey::generate();
    std::ofstream(certificate) << localhost_certificate(made);
    std::ofstream(key) << made.pem();

    // What the server is sent, once it has shown its certificate.
    auto sent = std::async(std::launch::async, [&] {
        const auto until = std::chrono::steady_clock::now() + long_enough();
        const AVIOInterruptCB interrupt{
            [](void* end) {
                return std::chrono::steady_clock::now()
                               > *static_cast<const std::chrono::steady_clock::time_point*>(end)
                           ? 1
                           : 0;
            },
            const_cast<std::chrono::steady_clock::time_point*>(&until)};
        AVDictionary* options = nullptr;
        av_dict_set(&options, "listen", "1", 0);
        av_dict_set(&options, "cert_file", certificate.c_str(), 0);
        av_dict_set(&options, "key_file", key.c_str(), 0);
        // The stream has no certificate to show.
        av_dict_set(&options, "tls_verify", "0", 0);
        AVIOContext* io = nullptr;
        std::uint8_t first = 0;
        const bool some =
            avio_open2(&io, ("tls://127.0.0.1:" + port).c_str(), AVIO_FLAG_READ, &interrupt, &options) >= 0
            && avio_read(io, &first, 1) == 1;
        av_dict_free(&options);
        avio_closep(&io);
        return some;
    });
    const StreamsEnded ended;
    Streamer streamer(Streamer::Options{
        .retry_after_ms = 200,
        .certificates = [&] { return trusted ? certificate : std::string(); }});
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    CHECK(sent.get() == trusted);
}

TEST_CASE("Each recording is a file of its own, whole once it ends", "[stream][live]")
{
    const TestFolder folder;
    auto settings = recording_in(folder.path);
    settings.format = GENERATE(RecordingFormat::Mp4, RecordingFormat::Mkv);
    const std::string extension = "." + std::string(format_name(settings.format));
    INFO(extension);

    CHECK(record(settings, 60) == "Sunday" + extension);
    const auto first = std::filesystem::file_size(folder.path / ("Sunday" + extension));
    // Numbered after what is there, in any case, and nothing of it replaced.
    CHECK(record(settings, 1) == "Sunday 2" + extension);
    std::filesystem::rename(folder.path / ("Sunday 2" + extension), folder.path / ("SUNDAY 2" + extension));
    CHECK(record(settings, 1) == "Sunday 3" + extension);
    CHECK(folder.files().size() == 3);
    CHECK(std::filesystem::file_size(folder.path / ("Sunday" + extension)) == first);

    StreamTestReceiver player;
    REQUIRE(player.open("file:" + (folder.path / ("Sunday" + extension)).string(), {}, 15s));
    CHECK(player.info().video_codec == "h264");
    CHECK(player.info().width == 320);
    CHECK(player.info().height == 180);
    CHECK(player.info().audio_codec == "aac");
    CHECK(player.info().channels == 2);
    // Sixty pictures and those sent before it stopped, at 30 a second.
    CHECK(player.info().seconds >= 1.9);
    CHECK(player.info().seconds < 10);
    CHECK(player.first_picture_luma(long_enough()).has_value());
    CHECK(player.read_until(50, 80, 5s).video >= 50);
}

TEST_CASE("A recording cut off plays up to there", "[stream][live]")
{
    const TestFolder folder;
    auto settings = recording_in(folder.path);
    settings.format = GENERATE(RecordingFormat::Mp4, RecordingFormat::Mkv);
    INFO(format_name(settings.format));
    const StreamsEnded ended;
    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    // Past two keyframes, a second apart.
    REQUIRE(wait_until([&] { return streamer.pictures_sent() >= 75; }, long_enough()));
    const auto cut = folder.path / "cut";
    std::filesystem::copy_file(folder.path / streamer.status().file, cut);

    StreamTestReceiver player;
    REQUIRE(player.open("file:" + cut.string(), {}, 15s));
    CHECK(player.info().width == 320);
    CHECK(player.read_until(30, 0, 5s).video >= 30);
}

TEST_CASE("A recording's name and folder may be written in any language", "[stream][live]")
{
    const TestFolder folder;
    const auto inner = folder.path / u"Культ 礼拝";
    std::filesystem::create_directory(inner);
    auto settings = recording_in(inner);
    settings.file_name = "Domingo: João 3/16";
    settings.codec = VideoCodec::H264;
    const std::string name = record(settings, 1);
    CHECK(name == "Domingo. João 3-16.mp4");
    StreamTestReceiver player;
    CHECK(player.open("file:" + (inner / name).string(), {}, 15s));
}

TEST_CASE("A recording that cannot be made says why, once", "[stream]")
{
    const TestFolder folder;
    const auto settings = recording_in(folder.path / "gone");
    const StreamsEnded ended;
    Streamer streamer(Streamer::Options{.retry_after_ms = 1});
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    REQUIRE(wait_until([&] { return streamer.status().state == StreamState::Failed; }, long_enough()));
    CHECK(streamer.status().error == "The folder " + settings.folder + " is not there.");
    // Not made for it: a drive that is not plugged in would be a folder there.
    CHECK_FALSE(std::filesystem::exists(folder.path / "gone"));
}

#ifndef _WIN32
TEST_CASE("A recording that cannot go on says why, and keeps what it has", "[stream][live]")
{
    const TestFolder folder;
    const auto settings = recording_in(folder.path);
    // No file may grow past this, as on a full disk.
    struct SmallFiles {
        rlimit was{};
        SmallFiles()
        {
            std::signal(SIGXFSZ, SIG_IGN);
            getrlimit(RLIMIT_FSIZE, &was);
            rlimit small = was;
            small.rlim_cur = 64 * 1024;
            setrlimit(RLIMIT_FSIZE, &small);
        }
        ~SmallFiles() { setrlimit(RLIMIT_FSIZE, &was); }
    } small_files;
    const StreamsEnded ended;
    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    // Noise, which does not compress.
    std::vector<std::uint8_t> picture(320 * 180 * 4);
    std::minstd_rand random;
    REQUIRE(wait_until(
        [&] {
            std::ranges::generate(picture, [&] { return static_cast<std::uint8_t>(random() >> 8); });
            streamer.submit_picture(picture.data(), 320, 180, 320 * 4);
            return streamer.status().state == StreamState::Failed;
        },
        long_enough()));
    CHECK(streamer.status().error.starts_with("The recording stopped: "));
    CHECK(folder.files() == std::vector<std::string>{"Sunday.mp4"});
}
#endif

TEST_CASE("A recording stopped before its first picture leaves no file", "[stream][live]")
{
    const TestFolder folder;
    std::atomic<bool> released{false};
    // Held as it is made, so the stop comes first.
    Streamer streamer(Streamer::Options{
        .before_blocking = [&] { (void)wait_until([&] { return released.load(); }, long_enough()); }});
    std::string error;
    REQUIRE(streamer.start(recording_in(folder.path), 320, 180, error));
    streamer.stop();
    released = true;
    REQUIRE(Streamer::finish_stopped(long_enough()));
    CHECK(folder.files().empty());
}

TEST_CASE("Stopping a stream leaves another sending", "[stream][live]")
{
    const auto stopped_settings = streamable(SrtMode::Listener);
    const auto kept_settings = streamable(SrtMode::Listener);
    const StreamsEnded ended;
    Streamer stopped;
    Streamer kept;
    StreamTestReceiver of_stopped;
    StreamTestReceiver of_kept;
    std::string error;
    REQUIRE(stopped.start(stopped_settings, 320, 180, error));
    REQUIRE(kept.start(kept_settings, 320, 180, error));
    REQUIRE(of_stopped.open("srt://127.0.0.1:" + std::to_string(stopped_settings.port),
                            {{"mode", "caller"}}, 15s));
    REQUIRE(of_kept.open("srt://127.0.0.1:" + std::to_string(kept_settings.port),
                         {{"mode", "caller"}}, 15s));

    stopped.stop();
    // Ten more than were sent before the stop, so some were sent after it.
    const int more = static_cast<int>(kept.pictures_sent()) + 10;
    CHECK(of_kept.read_until(more, 0, long_enough()).video >= more);
    CHECK(kept.status().state == StreamState::Sending);
}

TEST_CASE("A receiver that connects again gets the picture being sent at once", "[stream][live]")
{
    const auto settings = streamable(SrtMode::Listener);
    const StreamsEnded ended;
    // Waiting again soon after the first receiver goes.
    Streamer streamer(Streamer::Options{.retry_after_ms = 200});
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    const std::string url = "srt://127.0.0.1:" + std::to_string(settings.port);
    // Grey pictures, each handed in once as a still slide is: their luma
    // (BT.709, 16 to 235) tells them from each other and from black (16).
    const auto grey = [&](std::uint8_t level) {
        const std::vector<std::uint8_t> picture(320 * 180 * 4, level);
        streamer.submit_picture(picture.data(), 320, 180, 320 * 4);
    };
    grey(0xE0);  // luma 208
    {
        StreamTestReceiver first;
        REQUIRE(first.open(url, {{"mode", "caller"}}, 15s));
        const auto luma = first.first_picture_luma(long_enough());
        REQUIRE(luma.has_value());
        CHECK(*luma > 190);
        // The slide changes while it watches, and is then still.
        grey(0x80);  // luma 126
        REQUIRE(wait_until(
            [&] {
                const auto now = first.first_picture_luma(long_enough());
                return now && *now > 101 && *now < 151;
            },
            long_enough()));
    }
    // It goes; the stream waits for the next.
    REQUIRE(wait_until([&] { return streamer.status().state == StreamState::Waiting; },
                       long_enough()));
    // It listens a moment after saying so: tried until it answers.
    std::unique_ptr<StreamTestReceiver> second;
    REQUIRE(wait_until(
        [&] {
            second = std::make_unique<StreamTestReceiver>();
            return second->open(url, {{"mode", "caller"}}, 5s);
        },
        long_enough()));
    const auto luma = second->first_picture_luma(long_enough());
    REQUIRE(luma.has_value());
    CHECK(*luma > 101);
    CHECK(*luma < 151);
}

TEST_CASE("A stream waiting for a receiver stops at once", "[stream][live]")
{
    const auto settings = streamable(SrtMode::Listener);
    const StreamsEnded ended;
    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    REQUIRE(wait_until([&] { return streamer.status().state == StreamState::Waiting; }, 5s));
    const auto before = std::chrono::steady_clock::now();
    streamer.stop();
    CHECK(std::chrono::steady_clock::now() - before < 2s);
    CHECK_FALSE(streamer.running());
}

TEST_CASE("Stopping a stream does not wait for a connection that will not end", "[stream][live]")
{
    const auto settings = streamable(SrtMode::Listener);
    const bool sending = GENERATE(false, true);
    INFO((sending ? "closing" : "opening") << " the connection blocks");
    std::mutex mu;
    std::condition_variable changed;
    int steps = 0;
    bool released = false;
    std::atomic<int> told{0};
    const StreamsEnded ended;
    Streamer streamer(Streamer::Options{.before_blocking = [&] {
        std::unique_lock lock(mu);
        ++steps;
        changed.notify_all();
        changed.wait_for(lock, long_enough(), [&] { return released || steps <= (sending ? 1 : 0); });
    }});
    streamer.set_status_listener([&] { ++told; });
    std::string error;
    REQUIRE(streamer.start(settings, 320, 180, error));
    StreamTestReceiver receiver;
    if (sending) {
        REQUIRE(receiver.open("srt://127.0.0.1:" + std::to_string(settings.port),
                              {{"mode", "caller"}}, 15s));
    } else {
        std::unique_lock lock(mu);
        REQUIRE(changed.wait_for(lock, long_enough(), [&] { return steps == 1; }));
    }

    const auto before = std::chrono::steady_clock::now();
    streamer.stop();
    CHECK(std::chrono::steady_clock::now() - before < 2s);
    CHECK_FALSE(streamer.running());
    CHECK(streamer.status() == StreamStatus{});
    // It is left to end by itself, unheard, and can be waited for.
    CHECK_FALSE(Streamer::finish_stopped(0ms));
    const int told_by_then = told;
    {
        const std::lock_guard lock(mu);
        released = true;
    }
    changed.notify_all();
    CHECK(Streamer::finish_stopped(long_enough()));
    CHECK(told == told_by_then);
}

TEST_CASE("A stream refuses settings it cannot send", "[stream]")
{
    Streamer streamer;
    std::string error;
    StreamSettings s;
    s.mode = SrtMode::Caller;  // and no host
    CHECK_FALSE(streamer.start(s, 320, 180, error));
    CHECK_FALSE(error.empty());
    CHECK_FALSE(streamer.running());
    s = StreamSettings{};
    CHECK_FALSE(streamer.start(s, 0, 0, error));
}

TEST_CASE("A stream tries encoders not tried yet on its own thread", "[stream]")
{
    const auto s = on_free_port(VideoCodec::H264);
    // Every candidate refused, as on a computer where none opens: the first
    // stream to ask tries them all.
    const auto caller = std::this_thread::get_id();
    std::atomic<int> tried{0};
    std::atomic<bool> on_caller{false};
    set_encoder_trial_for_tests([&](const std::string&) {
        ++tried;
        if (std::this_thread::get_id() == caller) {
            on_caller = true;
        }
        return false;
    });
    struct PutBack {
        ~PutBack() { set_encoder_trial_for_tests({}); }
    } put_back;

    const StreamsEnded ended;
    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(s, 320, 180, error));
    REQUIRE(wait_until([&] { return streamer.status().state == StreamState::Failed; }, 5s));
    CHECK(tried == static_cast<int>(encoder_candidates(VideoCodec::H264).size()));
    CHECK_FALSE(on_caller);
    CHECK(streamer.status().error == "No H.264 encoder works on this computer.");
    // Known now: another start fails as this one did.
    REQUIRE(streamer.start(s, 320, 180, error));
    REQUIRE(wait_until([&] { return streamer.status().state == StreamState::Failed; }, 5s));
    CHECK(streamer.status().error == "No H.264 encoder works on this computer.");
    streamer.stop();
}

TEST_CASE("A stream stopped while its encoders are being tried stops at once", "[stream]")
{
    const auto s = on_free_port(VideoCodec::H264);
    const StreamsEnded ended;
    HeldEncoderTrial held;

    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(s, 320, 180, error));
    REQUIRE(wait_until([&] { return held.trying.load(); }, 5s));
    const auto before = std::chrono::steady_clock::now();
    streamer.stop();
    CHECK(std::chrono::steady_clock::now() - before < 2s);
    CHECK_FALSE(streamer.running());
    CHECK(streamer.status().state == StreamState::Stopped);
    // The probe goes on, and nothing is known until it ends.
    CHECK_FALSE(known_encoders(VideoCodec::H264));
}

// What the application's end waits for: a probe that a stopped stream left
// running holds it until the probe ends.
TEST_CASE("The encoders a stopped stream was trying can be waited for", "[stream]")
{
    const auto s = on_free_port(VideoCodec::H264);
    const auto limit = long_enough();
    // Any probe still queued or running ends first.
    REQUIRE(Streamer::finish_stopped(limit));
    HeldEncoderTrial held;

    Streamer streamer;
    std::string error;
    REQUIRE(streamer.start(s, 320, 180, error));
    REQUIRE(wait_until([&] { return held.trying.load(); }, 5s));
    streamer.stop();
    CHECK_FALSE(Streamer::finish_stopped(0ms));
    held.let_go();
    REQUIRE(Streamer::finish_stopped(limit));
    CHECK(known_encoders(VideoCodec::H264).has_value());
}
