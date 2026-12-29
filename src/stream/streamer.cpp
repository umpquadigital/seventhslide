#include "seventhslide/stream/streamer.hpp"

#include "audio_encoder.hpp"
#include "muxer.hpp"
#include "video_encoder.hpp"

#include <seventhslide/audio/audio_format.hpp>
#include <seventhslide/audio/drift_buffer.hpp>
#include <seventhslide/audio/ffmpeg.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/util/enum_names.hpp>
#include <seventhslide/util/file_name.hpp>
#include <seventhslide/util/frame_ratio.hpp>
#include <seventhslide/util/serial_worker.hpp>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <dlfcn.h>

// FFmpeg calls srt_startup for each SRT connection it opens and srt_cleanup
// for each it closes. libsrt 1.5.4 (Ubuntu 26.04; fixed in 1.5.5) counts only
// the first startup, so one connection closing would end every other, live
// inputs included. The program's own functions are found before a library's,
// so FFmpeg calls these, and libsrt gets the first startup and last cleanup.

namespace {

std::mutex srt_users_mu;
int srt_users = 0;

int call_libsrt(const char* name)
{
    return reinterpret_cast<int (*)()>(::dlsym(RTLD_NEXT, name))();
}

}  // namespace

extern "C" {

[[gnu::visibility("default")]] int srt_startup()
{
    const std::lock_guard lock(srt_users_mu);
    const int result = srt_users == 0 ? call_libsrt("srt_startup") : 0;
    // FFmpeg does not clean up after a startup that failed.
    if (result >= 0) {
        ++srt_users;
    }
    return result;
}

[[gnu::visibility("default")]] int srt_cleanup()
{
    const std::lock_guard lock(srt_users_mu);
    return --srt_users == 0 ? call_libsrt("srt_cleanup") : 0;
}

}  // extern "C"
#endif

namespace seventhslide::stream {
namespace {

using Clock = std::chrono::steady_clock;

/// How often a stream waiting for the encoders to be tried sees whether it
/// has been stopped.
constexpr auto k_probe_check = std::chrono::milliseconds(20);
/// How long an SRT stream's stop waits for it to end before leaving it to end
/// by itself: longer than FFmpeg takes to see it is interrupted (100 ms),
/// which frees its port for a stream started next.
constexpr auto k_stop_wait = std::chrono::milliseconds(250);
/// How long a connection or a recording waits for the first picture, which is
/// on its way as a stream starts, before it begins black.
constexpr auto k_first_picture = std::chrono::seconds(1);
/// How long a stream that is stopped may take to say goodbye.
constexpr auto k_goodbye = std::chrono::milliseconds(500);
/// An RTMP server that ends the stream this soon after it began did not want
/// it: services answer a wrong stream key so.
constexpr auto k_refused_within = std::chrono::seconds(10);
/// Seven MPEG-TS packets: what fits one SRT packet on an Ethernet link.
constexpr const char* k_srt_packet_size = "1316";
/// A sender this far behind (a stall, a suspended laptop) carries on from
/// now rather than racing to catch up.
constexpr auto k_resync_after = std::chrono::milliseconds(500);
/// The most sound taken at once, after such a stall.
constexpr std::int64_t k_max_audio_step = 2 * audio::k_sample_rate;
/// The sound's own clock: a block every 10 ms, as the mixer makes them.
/// The DriftBuffer keeps 40 ms between the mixer's clock and this one; read
/// a picture's worth (33 ms) at a time it would run dry whenever the
/// mixer's blocks came a little late.
constexpr auto k_sound_period = std::chrono::milliseconds(10);

constexpr util::Named<StreamState> k_states[] = {
    {StreamState::Stopped, "stopped"},
    {StreamState::Waiting, "waiting"},
    {StreamState::Connecting, "connecting"},
    {StreamState::Sending, "sending"},
    {StreamState::Retrying, "retrying"},
    {StreamState::Failed, "failed"},
};

/// B,G,R,X rows, top first.
struct Picture {
    std::vector<std::uint8_t> bytes;
    int width = 0;
    int height = 0;
    int stride = 0;
};

/// What a connection's sound clock hands its sending loop.
struct SoundTaken {
    std::mutex mu;
    /// Interleaved stereo frames, oldest first.
    std::vector<float> frames;
};

/// What the operator is told when no encoder of ``codec`` opens here.
std::string no_encoder_text(VideoCodec codec)
{
    return codec == VideoCodec::H265 ? "No H.265 encoder works on this computer. Choose H.264."
                                     : "No H.264 encoder works on this computer.";
}

/// How a recording is written, so that one the program never ended plays, but
/// for its last second or so. Matroska is written a cluster a second. An MP4
/// is written as fragments, one a keyframe, and where FFmpeg can safely, made a
/// plain MP4 as it ends, which every editor opens.
Muxer::Container recording_container(RecordingFormat format)
{
    if (format == RecordingFormat::Mkv) {
        return {"matroska", {{"cluster_time_limit", "1000"}}};
    }
    // Before FFmpeg 8.1, a failure as it was made plain lost all of it.
    const bool hybrid = avformat_version() >= AV_VERSION_INT(62, 12, 100);
    return {"mp4", {{"movflags", hybrid ? "+frag_keyframe+hybrid_fragmented" : "+frag_keyframe"}}};
}

/// Tries the encoders streams ask for (``usable_encoders``), one codec at a
/// time and in order. A probe cannot be cut short, so a stream stopped
/// meanwhile leaves it to finish there; see ``Streamer::finish_stopped``.
util::SerialWorker& prober()
{
    static auto* const worker = new util::SerialWorker;
    return *worker;
}

/// The ends of the streams that were stopped and had not ended by then.
struct LetGo {
    std::mutex mu;
    std::vector<std::shared_future<void>> ends;
};

/// Never destroyed, as such a stream may outlast the program's end.
LetGo& let_go()
{
    static auto* const l = new LetGo;
    return *l;
}

}  // namespace

std::string_view state_name(StreamState state)
{
    return util::name_of(k_states, state);
}

/// One stream, from a start to its stop. Its thread shares it, so a stream
/// that cannot end at once ends by itself after its Streamer let it go.
struct Streamer::Run {
    // Set before the thread starts.
    Options timing;
    StreamSettings settings;
    int width = 0;
    int height = 0;
    util::FrameRatio frame_rate;
    /// Empty when none is known to open: the thread tries them.
    std::vector<EncoderInfo> encoders;

    std::atomic<bool> stopping{false};
    std::mutex wake_mu;
    std::condition_variable wake;
    /// Ready once ``run`` has returned.
    std::promise<void> ended;

    /// The newest picture handed in, swapped with ``picture_now`` by the
    /// streaming thread when ``picture_serial`` moves on. Once taken, it is
    /// the one sent before: room for the next picture, never a picture to
    /// send.
    std::mutex picture_mu;
    Picture picture;
    std::uint64_t picture_serial = 0;

    audio::DriftBuffer sound;

    mutable std::mutex status_mu;
    StreamStatus status;
    /// Held while the listener is called: none runs once a stop has cleared it.
    std::mutex listener_mu;
    StatusListener listener;

    std::atomic<std::int64_t> pictures_sent{0};

    // ---- The streaming thread's own ------------------------------------
    /// The picture being sent: kept from one connection to the next, so a
    /// receiver that connects again gets it at once. Black until the first
    /// picture is taken.
    Picture picture_now;
    /// ``picture_serial`` when ``picture_now`` was taken.
    std::uint64_t seen = 0;
    /// It cannot stream at all: no more connections are tried.
    bool failed = false;
    /// The connection is being closed, which a stop does not cut short.
    bool closing = false;
    /// When what FFmpeg is doing is given up on.
    Clock::time_point give_up = Clock::time_point::max();
    /// The file being recorded.
    std::filesystem::path recorded;

    /// From now, what FFmpeg does next may take as long as an RTMP server is
    /// given. SRT has limits of its own.
    void allow_time()
    {
        give_up = settings.kind == StreamKind::Rtmp
                      ? Clock::now() + std::chrono::milliseconds(timing.rtmp_timeout_ms)
                      : Clock::time_point::max();
    }

    /// FFmpeg asks, while it waits on a connection, whether to stop waiting.
    static int interrupted(void* opaque)
    {
        const auto& run = *static_cast<const Run*>(opaque);
        return (run.stopping && !run.closing) || Clock::now() > run.give_up ? 1 : 0;
    }

    template <typename Change>
    void update(Change change)
    {
        bool moved = false;
        {
            std::lock_guard lock(status_mu);
            StreamStatus next = status;
            change(next);
            moved = next != status;
            status = std::move(next);
        }
        if (moved) {
            std::lock_guard lock(listener_mu);
            if (listener) {
                listener();
            }
        }
    }

    /// Sleep until ``until``; true when stopped meanwhile, or when ``over``
    /// is set (under ``wake_mu``, and ``wake`` told).
    bool sleep_until(Clock::time_point until, const std::atomic<bool>* over = nullptr)
    {
        std::unique_lock lock(wake_mu);
        return wake.wait_until(lock, until, [&] {
            return stopping.load() || (over != nullptr && over->load());
        });
    }

    void run();
    /// Stop trying, and tell the operator ``why``.
    void fail(const std::string& why);
    /// The state while there is no connection.
    [[nodiscard]] StreamState reaching() const;
    /// ``encoders``, for a codec this computer had not tried yet when the
    /// stream started; ``fail`` when none opens. Returns as soon as the stream
    /// is stopped, the encoders still being tried.
    void find_encoders();
    /// One connection, from opening it to losing it. Returns why it ended,
    /// which nobody reads once stopped or ``failed``.
    std::string session();
    /// Until there is a picture to send, or none came in time.
    void await_picture();
    /// The stream sent to ``muxer`` until stopped, or until it fails: why.
    std::string carry(Muxer& muxer);
    /// The connection, open (a listener's once a receiver has come), or null
    /// with ``why`` saying why.
    AVIOContext* open_connection(std::string& why);
    /// ``open_connection`` for a recording: ``recorded``, a new file, open.
    AVIOContext* open_file(std::string& why);
    /// ``open_connection``'s for each kind: the address, and what to set.
    [[nodiscard]] std::string srt_url(AVDictionary** options) const;
    [[nodiscard]] std::string rtmp_url(AVDictionary** options) const;
    /// Why a connection could not be opened, FFmpeg having said ``code``, or
    /// was lost ``after`` it began.
    [[nodiscard]] std::string unopened_text(int code) const;
    [[nodiscard]] std::string lost_text(int code, Clock::duration after) const;
    /// The first of ``encoders`` that opens at ``bitrate``, and the sound
    /// encoder. False when either cannot, which no retry mends: ``fail``.
    bool open_encoders(VideoEncoder& video, AudioEncoder& sound_encoder, EncoderInfo& chosen,
                       int bitrate);
    /// A picture every frame and the sound taken since, until stopped. False
    /// when an encoder or a write fails.
    bool send(VideoEncoder& video, AudioEncoder& sound_encoder,
              const VideoEncoder::PacketSink& video_out, const AudioEncoder::PacketSink& sound_out);
    /// A connection's sound clock, from ``start`` until ``over``: every
    /// 10 ms, the sound the time since ``start`` holds, from ``sound`` into
    /// ``taken``.
    void take_sound(Clock::time_point start, SoundTaken& taken, const std::atomic<bool>& over);
};

void Streamer::Run::run()
{
    if (encoders.empty()) {
        find_encoders();
    }
    while (!stopping && !failed) {
        const std::string why = session();
        if (stopping || failed) {
            break;
        }
        // Another file would hide that this one ended early.
        if (settings.kind == StreamKind::Recording) {
            fail(why);
            break;
        }
        update([&](StreamStatus& s) {
            s.state = StreamState::Retrying;
            s.error = why;
        });
        sleep_until(Clock::now() + std::chrono::milliseconds(timing.retry_after_ms));
    }
}

void Streamer::Run::fail(const std::string& why)
{
    failed = true;
    update([&](StreamStatus& s) {
        s.state = StreamState::Failed;
        s.error = why;
    });
}

StreamState Streamer::Run::reaching() const
{
    return settings.kind == StreamKind::Srt && settings.mode == SrtMode::Listener
               ? StreamState::Waiting
               : StreamState::Connecting;
}

void Streamer::Run::find_encoders()
{
    update([&](StreamStatus& s) { s.state = reaching(); });
    // The probe cannot be cut short, and may wait behind another one, so the
    // prober runs it, and finishes it whether or not this stream is still
    // there to take the answer. A stop meanwhile ends this at once.
    auto found = std::make_shared<std::promise<std::vector<EncoderInfo>>>();
    auto answer = found->get_future();
    prober().post([codec = settings.codec, found] { found->set_value(usable_encoders(codec)); });
    while (answer.wait_for(k_probe_check) != std::future_status::ready) {
        if (stopping) {
            return;
        }
    }
    encoders = answer.get();
    if (encoders.empty()) {
        fail(no_encoder_text(settings.codec));
    }
}

std::string Streamer::Run::session()
{
    update([&](StreamStatus& s) { s.state = reaching(); });
    closing = false;
    if (timing.before_blocking) {
        timing.before_blocking();
    }
    allow_time();
    std::string why;
    const bool recording = settings.kind == StreamKind::Recording;
    AVIOContext* io = recording ? open_file(why) : open_connection(why);
    if (io == nullptr) {
        return why;
    }
    {
        Muxer muxer(io);
        why = carry(muxer);
        if (timing.before_blocking) {
            timing.before_blocking();
        }
        closing = true;
        give_up = Clock::now() + k_goodbye;
        muxer.finish();
    }
    // Stopped, or failed, before its first picture.
    std::error_code ec;
    if (recording && std::filesystem::file_size(recorded, ec) == 0) {
        util::remove_quietly(recorded);
    }
    return why;
}

void Streamer::Run::await_picture()
{
    const auto until = Clock::now() + k_first_picture;
    const auto none = [&] {
        std::lock_guard lock(picture_mu);
        return picture_serial == 0;
    };
    while (none() && Clock::now() < until) {
        if (sleep_until(Clock::now() + std::chrono::milliseconds(5))) {
            return;
        }
    }
}

std::string Streamer::Run::carry(Muxer& muxer)
{
    // Opened only now, so the receiver's first picture is a keyframe.
    const int bitrate = bitrate_kbps(settings, width, height, frame_rate.rate());
    VideoEncoder video;
    AudioEncoder sound_encoder;
    EncoderInfo chosen;
    if (!open_encoders(video, sound_encoder, chosen, bitrate)) {
        return {};
    }
    Muxer::Container container{"mpegts", {}};
    if (settings.kind == StreamKind::Rtmp) {
        // A live stream's length is not known, which FLV leaves room for.
        container = {"flv", {{"flvflags", "no_duration_filesize"}}};
    } else if (settings.kind == StreamKind::Recording) {
        container = recording_container(settings.format);
    }
    allow_time();
    if (!muxer.open(container, *video.context(), *sound_encoder.context())) {
        return "Could not start the stream: " + audio::av_error_text(muxer.error());
    }
    await_picture();

    update([&](StreamStatus& s) {
        s.state = StreamState::Sending;
        s.encoder = chosen;
        s.bitrate_kbps = bitrate;
        s.file = recorded.filename().string();
        s.error.clear();
    });
    pictures_sent = 0;
    sound.reset();

    const auto began = Clock::now();
    const auto video_out = [&](AVPacket* p) {
        allow_time();
        return muxer.write_video(p);
    };
    const auto sound_out = [&](AVPacket* p) {
        allow_time();
        return muxer.write_sound(p);
    };
    if (send(video, sound_encoder, video_out, sound_out)) {
        return {};
    }
    // An encoder failed, or a write did.
    if (muxer.error() >= 0) {
        return "Encoding failed.";
    }
    return lost_text(muxer.error(), Clock::now() - began);
}

AVIOContext* Streamer::Run::open_connection(std::string& why)
{
    AVDictionary* options = nullptr;
    const std::string url =
        settings.kind == StreamKind::Rtmp ? rtmp_url(&options) : srt_url(&options);
    AVIOInterruptCB interrupt{&Run::interrupted, this};
    AVIOContext* io = nullptr;
    const int ret = avio_open2(&io, url.c_str(), AVIO_FLAG_WRITE, &interrupt, &options);
    av_dict_free(&options);
    if (ret < 0) {
        why = unopened_text(ret);
        return nullptr;
    }
    return io;
}

AVIOContext* Streamer::Run::open_file(std::string& why)
{
    const std::filesystem::path folder(settings.folder);
    std::error_code ec;
    if (!std::filesystem::is_directory(folder, ec)) {
        why = "The folder " + settings.folder + " is not there.";
        return nullptr;
    }
    // Made before FFmpeg opens it, in a step that takes no file already there.
    auto taken = util::names_in_folder(folder);
    const auto name = util::place_at_free_name(
        taken, util::portable_file_name(settings.file_name, "Recording"),
        "." + std::string(format_name(settings.format)), [&](const std::string& free) {
            return util::write_new_file_atomically(folder / free, {});
        });
    if (!name) {
        why = "Could not make a file in " + settings.folder + ".";
        return nullptr;
    }
    recorded = folder / *name;
    AVIOContext* io = nullptr;
    // "file:", so nothing in the path is taken for another protocol.
    const int ret = avio_open2(&io, ("file:" + recorded.string()).c_str(), AVIO_FLAG_WRITE, nullptr,
                               nullptr);
    if (ret < 0) {
        why = "Could not write " + recorded.string() + ": " + audio::av_error_text(ret);
        util::remove_quietly(recorded);
        return nullptr;
    }
    return io;
}

std::string Streamer::Run::srt_url(AVDictionary** options) const
{
    const bool listener_mode = settings.mode == SrtMode::Listener;
    // Every SRT setting as an option rather than in the URL, so nothing in
    // it (a passphrase) needs escaping.
    av_dict_set(options, "mode", listener_mode ? "listener" : "caller", 0);
    av_dict_set(options, "transtype", "live", 0);
    // FFmpeg takes SRT's latency in microseconds.
    av_dict_set_int(options, "latency", std::int64_t{latency_ms(settings.preset)} * 1000, 0);
    av_dict_set(options, "pkt_size", k_srt_packet_size, 0);
    if (!listener_mode) {
        av_dict_set_int(options, "connect_timeout", timing.connect_timeout_ms, 0);
    }
    if (!settings.passphrase.empty()) {
        av_dict_set(options, "passphrase", settings.passphrase.c_str(), 0);
    }
    // A listener waits on every IPv4 address this computer has.
    return listener_mode ? "srt://0.0.0.0:" + std::to_string(settings.port)
                         : address_text(settings);
}

std::string Streamer::Run::rtmp_url(AVDictionary** options) const
{
    // The application and the key as options, so FFmpeg does not guess where
    // in the address one ends and the other begins.
    const std::string& server = settings.server;
    if (const auto path = server.find('/', server.find("://") + 3); path != std::string::npos) {
        const auto last = server.find_last_not_of('/');
        if (last > path) {
            av_dict_set(options, "rtmp_app", server.substr(path + 1, last - path).c_str(), 0);
        }
    }
    av_dict_set(options, "rtmp_playpath", settings.stream_key.c_str(), 0);
    if (server.starts_with("rtmps://")) {
        // Not every FFmpeg checks unless told to.
        av_dict_set(options, "tls_verify", "1", 0);
        const std::string certificates = timing.certificates ? timing.certificates() : "";
        if (!certificates.empty()) {
            av_dict_set(options, "ca_file", certificates.c_str(), 0);
        }
    }
    return server;
}

std::string Streamer::Run::unopened_text(int code) const
{
    const std::string address = address_text(settings);
    if (settings.kind == StreamKind::Rtmp) {
        // FFmpeg says "Input/output error" of a refusal, a wrong name and a
        // failed certificate check alike.
        return address + " cannot be reached or refused the stream. "
                         "Check the server and the stream key.";
    }
    return (settings.mode == SrtMode::Listener
                ? "Could not wait for a receiver on port " + std::to_string(settings.port)
                : "Could not reach " + address)
           + ": " + audio::av_error_text(code);
}

std::string Streamer::Run::lost_text(int code, Clock::duration after) const
{
    if (settings.kind == StreamKind::Recording) {
        return "The recording stopped: " + audio::av_error_text(code) + ".";
    }
    if (settings.kind == StreamKind::Srt && settings.mode == SrtMode::Listener) {
        return "The receiver disconnected.";
    }
    const std::string address = address_text(settings);
    return settings.kind == StreamKind::Rtmp && after < k_refused_within
               ? address + " ended the stream as it began. Check the stream key."
               : "Lost the connection to " + address + ".";
}

bool Streamer::Run::open_encoders(VideoEncoder& video, AudioEncoder& sound_encoder,
                                  EncoderInfo& chosen, int bitrate)
{
    VideoEncoder::Config config;
    config.width = width;
    config.height = height;
    config.frame_rate = frame_rate;
    config.bitrate_kbps = bitrate;
    config.keyframe_interval = static_cast<int>(
        std::lround(keyframe_seconds(settings.preset) * frame_rate.rate()));
    config.low_delay = settings.preset == StreamPreset::LowDelay;
    std::string error;
    const auto opened = std::ranges::find_if(encoders, [&](const EncoderInfo& candidate) {
        return video.open(candidate.name, config, error);
    });
    if (opened != encoders.end() && sound_encoder.open(error)) {
        chosen = *opened;
        return true;
    }
    fail(error);
    return false;
}

bool Streamer::Run::send(VideoEncoder& video, AudioEncoder& sound_encoder,
                         const VideoEncoder::PacketSink& video_out,
                         const AudioEncoder::PacketSink& sound_out)
{
    if (picture_now.bytes.empty()) {
        picture_now = {std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4),
                       width, height, width * 4};
    }
    std::vector<float> sound_now;

    const auto period = std::chrono::nanoseconds(1'000'000'000LL * frame_rate.den / frame_rate.num);
    const Clock::time_point start = Clock::now();
    SoundTaken taken;
    std::atomic<bool> over{false};
    std::thread sound_clock([&] { take_sound(start, taken, over); });
    std::int64_t frame = 0;
    bool lost = false;
    while (!stopping) {
        const Clock::time_point due = start + frame * period;
        if (sleep_until(due)) {
            break;
        }
        const Clock::time_point now = Clock::now();
        if (now - due > k_resync_after) {
            frame = (now - start) / period;
        }
        bool changed = false;
        {
            std::lock_guard lock(picture_mu);
            changed = picture_serial != seen;
            if (changed) {
                std::swap(picture_now, picture);
                seen = picture_serial;
            }
        }
        if (!video.encode(picture_now.bytes.data(), picture_now.stride, picture_now.width,
                          picture_now.height, changed, frame, video_out)) {
            lost = true;
            break;
        }
        ++pictures_sent;

        // The sound taken since the last picture.
        {
            std::lock_guard lock(taken.mu);
            sound_now.swap(taken.frames);
        }
        if (!sound_now.empty()) {
            if (!sound_encoder.add(sound_now.data(), sound_now.size() / audio::k_channels,
                                   sound_out)) {
                lost = true;
                break;
            }
            sound_now.clear();
        }
        ++frame;
    }
    {
        std::lock_guard lock(wake_mu);
        over = true;
    }
    wake.notify_all();
    sound_clock.join();
    return !lost;
}

void Streamer::Run::take_sound(Clock::time_point start, SoundTaken& taken,
                               const std::atomic<bool>& over)
{
    std::vector<float> block;
    std::int64_t pulled = 0;
    std::int64_t tick = 0;
    for (;;) {
        ++tick;
        const Clock::time_point due = start + tick * k_sound_period;
        if (sleep_until(due, &over)) {
            return;
        }
        const Clock::time_point now = Clock::now();
        if (now - due > k_resync_after) {
            tick = (now - start) / k_sound_period;
        }
        // The sound the time since the start holds: picture and sound keep
        // to one clock.
        const std::int64_t due_frames =
            std::chrono::duration_cast<std::chrono::microseconds>(now - start).count()
            * audio::k_sample_rate / 1'000'000;
        const std::int64_t count = std::min(due_frames - pulled, k_max_audio_step);
        if (count <= 0) {
            continue;
        }
        block.resize(static_cast<std::size_t>(count) * audio::k_channels);
        sound.pull(block.data(), static_cast<std::size_t>(count));
        pulled += count;
        // Builds up only while a write holds the sending loop up.
        std::lock_guard lock(taken.mu);
        taken.frames.insert(taken.frames.end(), block.begin(), block.end());
    }
}

struct Streamer::Impl {
    Options timing;
    StatusListener listener;
    std::thread thread;
    /// Guards ``run``: the thread handing in pictures and the mixer's clock
    /// use it while another starts and stops.
    mutable std::mutex mu;
    /// Null while stopped.
    std::shared_ptr<Run> run;

    [[nodiscard]] std::shared_ptr<Run> current() const
    {
        std::lock_guard lock(mu);
        return run;
    }
};

Streamer::Streamer(Options options)
    : impl_(std::make_unique<Impl>())
{
    impl_->timing = std::move(options);
}

Streamer::~Streamer()
{
    stop();
}

void Streamer::set_status_listener(StatusListener listener)
{
    impl_->listener = std::move(listener);
}

bool Streamer::start(const StreamSettings& settings, int width, int height, std::string& error,
                     double frame_rate)
{
    error = validate(settings);
    if (error.empty()) {
        error = missing_to_send(settings);
    }
    if (!error.empty()) {
        return false;
    }
    if (settings.kind == StreamKind::Srt && !srt_supported()) {
        error = "This build of FFmpeg cannot send SRT.";
        return false;
    }
    if (settings.kind == StreamKind::Rtmp && !rtmp_supported()) {
        error = "This build of FFmpeg cannot send RTMP.";
        return false;
    }
    if (width < 2 || height < 2) {
        error = "Nothing to stream: the picture has no size.";
        return false;
    }
    stop();
    auto run = std::make_shared<Run>();
    run->timing = impl_->timing;
    run->settings = settings;
    run->width = width & ~1;
    run->height = height & ~1;
    run->frame_rate = util::frame_ratio(std::max(frame_rate, 1.0));
    // With none known, they are tried on the stream's thread (Run::run).
    run->encoders = known_encoders(settings.codec).value_or(std::vector<EncoderInfo>{});
    run->listener = impl_->listener;
    {
        std::lock_guard lock(impl_->mu);
        impl_->run = run;
    }
    impl_->thread = std::thread([run] {
        run->run();
        run->ended.set_value();
    });
    return true;
}

void Streamer::stop()
{
    std::shared_ptr<Run> run;
    {
        std::lock_guard lock(impl_->mu);
        run.swap(impl_->run);
    }
    if (!run) {
        return;
    }
    {
        std::lock_guard lock(run->wake_mu);
        run->stopping = true;
    }
    run->wake.notify_all();
    {
        std::lock_guard lock(run->listener_mu);
        run->listener = nullptr;
    }
    std::shared_future<void> ended = run->ended.get_future().share();
    const bool srt = run->settings.kind == StreamKind::Srt;
    if (ended.wait_for(srt ? k_stop_wait : std::chrono::milliseconds(0))
        == std::future_status::ready) {
        impl_->thread.join();
        return;
    }
    impl_->thread.detach();
    std::lock_guard lock(let_go().mu);
    std::erase_if(let_go().ends, [](const auto& end) {
        return end.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    let_go().ends.push_back(std::move(ended));
}

bool Streamer::finish_stopped(std::chrono::milliseconds limit)
{
    const auto until = Clock::now() + limit;
    std::vector<std::shared_future<void>> ends;
    {
        std::lock_guard lock(let_go().mu);
        ends = let_go().ends;
    }
    const bool ended = std::ranges::all_of(ends, [&](const auto& end) {
        return end.wait_until(until) == std::future_status::ready;
    });
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now());
    return prober().finish(std::max(left, std::chrono::milliseconds(0))) && ended;
}

bool Streamer::running() const noexcept
{
    return impl_->current() != nullptr;
}

void Streamer::submit_picture(const std::uint8_t* pixels, int width, int height, int stride)
{
    const auto run = impl_->current();
    if (!run || pixels == nullptr || width <= 0 || height <= 0 || stride < width * 4) {
        return;
    }
    const auto bytes = static_cast<std::size_t>(stride) * static_cast<std::size_t>(height);
    std::lock_guard lock(run->picture_mu);
    // The buffer the streaming thread last gave back is reused.
    run->picture.bytes.resize(bytes);
    std::memcpy(run->picture.bytes.data(), pixels, bytes);
    run->picture.width = width;
    run->picture.height = height;
    run->picture.stride = stride;
    ++run->picture_serial;
}

void Streamer::push_audio(const float* frames, std::size_t count)
{
    if (const auto run = impl_->current()) {
        run->sound.push(frames, count);
    }
}

StreamStatus Streamer::status() const
{
    const auto run = impl_->current();
    if (!run) {
        return {};
    }
    std::lock_guard lock(run->status_mu);
    return run->status;
}

std::int64_t Streamer::pictures_sent() const noexcept
{
    const auto run = impl_->current();
    return run ? run->pictures_sent.load() : 0;
}

}  // namespace seventhslide::stream
