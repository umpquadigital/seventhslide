#include "seventhslide/audio/audio_engine.hpp"

#include "ma_devices.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace seventhslide::audio {
namespace {

using Clock = std::chrono::steady_clock;

} // namespace

struct AudioEngine::Impl {
    Impl(Mixer& m, Backend b)
        : mixer(m)
        , context(b)
    {
    }

    ~Impl() { stop(); }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    /// One block of every show's mixer into ``listen``. On the clock's
    /// thread, or a caller's with no clock running.
    void mix(float* listen, std::size_t frames)
    {
        std::lock_guard lock(others_mu);
        if (others.empty()) {
            mixer.process(listen, frames);
            return;
        }
        const std::size_t samples = frames * k_channels;
        std::fill_n(listen, samples, 0.0f);
        mixer.process_adding(listen, frames);
        for (auto* other : others) {
            other->process_adding(listen, frames);
        }
        for (std::size_t i = 0; i < samples; ++i) {
            listen[i] = std::clamp(listen[i], -1.0f, 1.0f);
        }
    }

    /// Swap in ``next`` as the other shows' mixers. The list is made and
    /// freed off the block's lock, so a block never waits on an allocation.
    /// The app's thread only.
    void replace_others(std::vector<Mixer*> next)
    {
        std::unique_lock lock(others_mu);
        std::swap(others, next);
        lock.unlock();
    }

    /// The device asks for ``frames``; the mixer makes whole blocks. Silence
    /// while the gate is shut: the timer mixes then.
    void pull(float* out, std::size_t frames)
    {
        if (!device_live.load()) {
            std::fill_n(out, frames * k_channels, 0.0f);
            return;
        }
        // Back from a stall the timer covered: the block part played then is
        // old, and the timer has moved on past it.
        const auto now = ma::now_ns();
        if (now - last_device_pull_ns.load() > stall_ns.load()) {
            block_left = 0;
        }
        last_device_pull_ns = now;
        while (frames > 0) {
            if (block_left == 0) {
                mix(block.data(), k_block_frames);
                block_left = k_block_frames;
            }
            const std::size_t n = std::min(frames, block_left);
            const std::size_t from = (k_block_frames - block_left) * k_channels;
            std::copy_n(block.data() + from, n * k_channels, out);
            out += n * k_channels;
            frames -= n;
            block_left -= n;
        }
    }

    static void on_device_data(ma_device* device, void* output, const void* /*input*/,
                               ma_uint32 frames)
    {
        static_cast<Impl*>(device->pUserData)->pull(static_cast<float*>(output), frames);
    }

    /// Open and start ``listen``'s device, and hand it the time. The gate
    /// stays shut until it has started, so the timer mixes meanwhile, and
    /// what a device asks for as it starts (PulseAudio fills its buffer) is
    /// silence rather than blocks the timer makes too.
    bool open_device(const ListenDevice& listen)
    {
        if (listen.off) {
            return false;
        }
        ma_device_id chosen{};
        if (!listen.key.empty() && !context.find(listen.key, chosen)) {
            return false;
        }
        ma_context* ctx = context.get();
        if (ctx == nullptr) {
            return false;
        }
        ma_device_config config = ma::playback_config(*ctx);
        if (!listen.key.empty()) {
            config.playback.pDeviceID = &chosen;
        }
        config.dataCallback = &Impl::on_device_data;
        config.pUserData = this;
        block_left = 0;
        if (ma_device_init(ctx, &config, &device) != MA_SUCCESS) {
            return false;
        }
        if (ma_device_start(&device) != MA_SUCCESS) {
            ma_device_uninit(&device);
            return false;
        }
        device_ok = true;
        name = device.playback.name;
        stall_ns = ma::stall_ns(device);
        // Counted as live from now, so the timer does not step in before the
        // device first asks. Set before the gate opens: the timer reads the
        // gate first, so once it sees it open it sees this too.
        last_device_pull_ns = ma::now_ns();
        device_live = true;
        return true;
    }

    /// Shut the gate, so the timer takes the time at its next tick, then
    /// close the device.
    void close_device()
    {
        device_live = false;
        if (device_ok) {
            ma_device_uninit(&device);
            device_ok = false;
        }
        name.clear();
    }

    [[nodiscard]] bool device_playing() const
    {
        return device_ok && device_live.load()
            && ma::now_ns() - last_device_pull_ns.load() <= stall_ns.load();
    }

    /// The timer runs whenever the engine does. With no device it is the
    /// clock; beside a device it is a watchdog that keeps time only while
    /// the device's callback has stalled, so the outputs' sound never stops
    /// with the headphones.
    void start_timer()
    {
        timer_stop = false;
        timer = std::thread([this] {
            constexpr auto period = std::chrono::microseconds(
                static_cast<long long>(k_block_frames) * 1'000'000 / k_sample_rate);
            std::array<float, k_block_frames * k_channels> discard{};
            auto next = Clock::now();
            while (!timer_stop) {
                // The gate before the time: once it reads open, the time
                // the device opened at is seen too.
                const bool live = device_live.load();
                const auto quiet = ma::now_ns() - last_device_pull_ns.load();
                if (!live || quiet > stall_ns.load()) {
                    mix(discard.data(), k_block_frames);
                }
                next += period;
                // Asleep too long (a suspended laptop): carry on from now
                // rather than racing to catch up.
                if (Clock::now() - next > std::chrono::milliseconds(100)) {
                    next = Clock::now();
                }
                std::this_thread::sleep_until(next);
            }
        });
    }

    void stop()
    {
        close_device();
        if (timer.joinable()) {
            timer_stop = true;
            timer.join();
        }
    }

    Mixer& mixer;
    /// The other shows' mixers. Changed only from the app's thread, under the
    /// lock; a block holds it while it mixes them.
    std::mutex others_mu;
    std::vector<Mixer*> others;
    /// The sound system, opened the first time a device is wanted.
    ma::Context context;
    /// Where Listen is wanted. The app's thread only, as is the device.
    ListenDevice wanted{.off = true};
    bool device_ok = false;
    ma_device device{};
    std::string name;
    /// The gate: the device mixes while it is open, the timer while it is
    /// shut. Set on the app's thread, read on the device's and the timer's.
    std::atomic<bool> device_live{false};
    std::atomic<std::int64_t> last_device_pull_ns{0};
    std::atomic<std::int64_t> stall_ns{0};
    std::thread timer;
    std::atomic<bool> timer_stop{false};
    /// The block the device is part way through. The clock's thread only.
    std::array<float, k_block_frames * k_channels> block{};
    std::size_t block_left = 0;
};

AudioEngine::AudioEngine(Backend backend)
    : impl_(std::make_unique<Impl>(mixer_, backend))
{
}

AudioEngine::~AudioEngine()
{
    impl_->stop();
}

bool AudioEngine::start(const ListenDevice& listen)
{
    impl_->stop();
    impl_->wanted = listen;
    const bool on_device = impl_->open_device(listen);
    impl_->start_timer();
    return on_device;
}

void AudioEngine::start_timer()
{
    impl_->stop();
    impl_->wanted = ListenDevice{.off = true};
    impl_->start_timer();
}

void AudioEngine::stop()
{
    impl_->stop();
}

bool AudioEngine::running() const noexcept
{
    return impl_->timer.joinable();
}

void AudioEngine::set_listen_device(const ListenDevice& listen)
{
    if (!running()) {
        return;
    }
    impl_->wanted = listen;
    impl_->close_device();
    (void)impl_->open_device(listen);
}

bool AudioEngine::listen_playing() const
{
    return impl_->device_playing();
}

bool AudioEngine::retry_listen_device()
{
    if (!running() || impl_->wanted.off || impl_->device_playing()) {
        return impl_->device_playing();
    }
    impl_->close_device();
    return impl_->open_device(impl_->wanted);
}

void AudioEngine::stop_device_for_tests()
{
    if (impl_->device_ok) {
        ma_device_stop(&impl_->device);
    }
}

void AudioEngine::add_mixer(Mixer& mixer)
{
    // Only this thread changes the list, so it reads it without the lock.
    auto next = impl_->others;
    if (&mixer == &mixer_ || std::ranges::find(next, &mixer) != next.end()) {
        return;
    }
    next.push_back(&mixer);
    impl_->replace_others(std::move(next));
}

void AudioEngine::remove_mixer(Mixer& mixer)
{
    auto next = impl_->others;
    std::erase(next, &mixer);
    impl_->replace_others(std::move(next));
}

std::string AudioEngine::device_name() const
{
    return impl_->name;
}

void AudioEngine::render(float* listen, std::size_t frames)
{
    while (frames > 0) {
        const std::size_t n = std::min(frames, k_block_frames);
        impl_->mix(listen, n);
        listen += n * k_channels;
        frames -= n;
    }
}

} // namespace seventhslide::audio
