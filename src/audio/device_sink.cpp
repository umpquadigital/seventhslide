#include "seventhslide/audio/device_sink.hpp"

#include "devices_internal.hpp"
#include "ma_devices.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <utility>

namespace seventhslide::audio {
namespace {

/// The most a device callback takes from the DriftBuffer at once: 170 ms,
/// more than any device asks for (PulseAudio's whole buffer here is 2048
/// frames). The buffer judges each pull by its size, so a device's pull is
/// passed on whole.
constexpr std::size_t k_most_pull_frames = 8192;

} // namespace

std::vector<DeviceInfo> playback_devices(AudioEngine::Backend backend)
{
    ma::Context context(backend);
    return context.list().value_or(std::vector<DeviceInfo>{});
}

void write_layout(const float* stereo, std::size_t frames, float* out, int out_channels,
                  const SoundLayout& layout)
{
    const auto width = static_cast<std::size_t>(std::max(out_channels, 0));
    std::fill_n(out, frames * width, 0.0f);
    if (layout.first_channel + layout.channels > out_channels) {
        return;
    }
    const auto first = static_cast<std::size_t>(layout.first_channel);
    for (std::size_t f = 0; f < frames; ++f) {
        const float left = stereo[f * k_channels];
        const float right = stereo[f * k_channels + 1];
        float* to = out + f * width + first;
        if (layout.channels == 1) {
            to[0] = 0.5f * (left + right);
        } else if (layout.mono) {
            to[0] = to[1] = 0.5f * (left + right);
        } else {
            to[0] = left;
            to[1] = right;
        }
    }
}

void DelayLine::reset(std::size_t frames)
{
    ring_.assign(frames * k_channels, 0.0f);
    at_ = 0;
}

void DelayLine::process(float* stereo, std::size_t frames) noexcept
{
    if (ring_.empty()) {
        return;
    }
    // A sample in, the one held longest out: the ring holds the delay's
    // worth, left and right in turn, so each side stays on its own.
    for (std::size_t i = 0; i < frames * k_channels; ++i) {
        std::swap(stereo[i], ring_[at_]);
        at_ = at_ + 1 == ring_.size() ? 0 : at_ + 1;
    }
}

struct DeviceSink::Impl {
    explicit Impl(AudioEngine::Backend b)
        : context(b)
    {
    }

    ~Impl() { close(); }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    static void on_device_data(ma_device* device, void* output, const void* /*input*/,
                               ma_uint32 frames)
    {
        auto* self = static_cast<DeviceSink*>(device->pUserData);
        self->impl_->play(self->drift_, static_cast<float*>(output), frames);
    }

    /// The device's callback: what it asks for, through the delay to the
    /// layout's channels. It allocates nothing, and waits only on the
    /// DriftBuffer's short lock.
    void play(DriftBuffer& drift, float* out, std::size_t frames)
    {
        last_pull_ns = ma::now_ns();
        played += frames;
        const auto width = static_cast<int>(device.playback.channels);
        while (frames > 0) {
            const std::size_t n = std::min(frames, k_most_pull_frames);
            drift.pull(scratch.data(), n);
            delay.process(scratch.data(), n);
            write_layout(scratch.data(), n, out, width, layout);
            out += n * static_cast<std::size_t>(width);
            frames -= n;
        }
    }

    bool open(DeviceSink& owner, std::string_view device_id, const SoundLayout& wanted)
    {
        close();
        ma_device_id chosen{};
        if (!context.find(device_id, chosen)) {
            return false;
        }
        layout = wanted.normalized();
        // The first pair as stereo, so the system maps it as it would any
        // program's; other channels need the device's own count.
        const bool stereo = layout.first_channel == 0 && layout.channels == k_channels;
        ma_device_config config =
            ma::playback_config(*context.get(), stereo ? static_cast<ma_uint32>(k_channels) : 0);
        config.playback.pDeviceID = &chosen;
        config.dataCallback = &Impl::on_device_data;
        config.pUserData = &owner;
        delay.reset(static_cast<std::size_t>(layout.delay_ms) * k_sample_rate / 1000);
        played = 0;
        if (ma_device_init(context.get(), &config, &device) != MA_SUCCESS) {
            return false;
        }
        stall = ma::stall_ns(device);
        // Counted as asking from now, so it is running while it starts.
        last_pull_ns = ma::now_ns();
        if (ma_device_start(&device) != MA_SUCCESS) {
            ma_device_uninit(&device);
            return false;
        }
        device_ok = true;
        name = device.playback.name;
        return true;
    }

    void close()
    {
        if (device_ok) {
            ma_device_uninit(&device);
            device_ok = false;
        }
        name.clear();
    }

    ma::Context context;
    ma_device device{};
    bool device_ok = false;
    std::string name;
    std::atomic<std::uint64_t> played{0};
    std::atomic<std::int64_t> last_pull_ns{0};
    std::int64_t stall = 0;
    /// Set before the device starts and read by its callback only while it
    /// runs.
    SoundLayout layout;
    DelayLine delay;
    std::array<float, k_most_pull_frames * k_channels> scratch{};
};

DeviceSink::DeviceSink(AudioEngine::Backend backend)
    : impl_(std::make_unique<Impl>(backend))
{
}

DeviceSink::~DeviceSink()
{
    stop();
}

bool DeviceSink::start(Mixer& mixer, std::string output_id, std::string_view device_id,
                       SoundLayout layout)
{
    stop();
    if (!impl_->open(*this, device_id, layout)) {
        return false;
    }
    link_.set(&mixer, std::move(output_id), true);
    link_.join();
    return true;
}

void DeviceSink::stop()
{
    // Nothing pushes once the link has left; then the device stops pulling.
    link_.leave();
    impl_->close();
    drift_.reset();
}

bool DeviceSink::running() const noexcept
{
    return impl_->device_ok && ma::now_ns() - impl_->last_pull_ns.load() <= impl_->stall;
}

std::string DeviceSink::device_name() const
{
    return impl_->name;
}

int DeviceSink::device_channels() const noexcept
{
    return impl_->device_ok ? static_cast<int>(impl_->device.playback.internalChannels) : 0;
}

bool DeviceSink::layout_fits() const noexcept
{
    return !impl_->device_ok
        || impl_->layout.first_channel + impl_->layout.channels
               <= static_cast<int>(impl_->device.playback.channels);
}

void DeviceSink::push(const float* frames, std::size_t count)
{
    drift_.push(frames, count);
}

std::uint64_t DeviceSink::frames_played() const noexcept
{
    return impl_->played.load();
}

void DeviceSink::stop_device_for_tests()
{
    if (impl_->device_ok) {
        ma_device_stop(&impl_->device);
    }
}

} // namespace seventhslide::audio
