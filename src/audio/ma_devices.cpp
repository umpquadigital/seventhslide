#include "ma_devices.hpp"

#include "devices_internal.hpp"

#include <algorithm>
#include <chrono>
#include <iterator>

namespace seventhslide::audio::ma {
namespace {

/// PulseAudio (and PipeWire's stand-in for it) takes miniaudio's period as
/// the stream's whole buffer and runs the sound server at about a quarter of
/// it. A 10 ms block there held the whole system at 128 frames (2.7 ms), and
/// the device dropped out, crackling, whenever this or any other program was
/// a little late. 2048 asks for a 32 ms buffer, which the server serves 512
/// frames (10.7 ms) at a time.
constexpr ma_uint32 k_pulse_period_frames = 2048;

constexpr auto k_device_stall = std::chrono::milliseconds(100);
constexpr int k_stall_periods = 3;

/// Open ``context`` for ``backend``: the system's sound, or the null device.
bool init_context(ma_context& context, AudioEngine::Backend backend)
{
    const ma_backend null_only[] = {ma_backend_null};
    const bool null = backend == AudioEngine::Backend::Null;
    return ma_context_init(null ? null_only : nullptr, null ? 1 : 0, nullptr, &context)
           == MA_SUCCESS;
}

/// The id a setting keeps for a device: the system's own id for it where the
/// backend has one (a PulseAudio sink, an ALSA device, a WASAPI endpoint),
/// else its name. A device is found by this id alone, never by its name.
std::string device_key(ma_backend backend, const ma_device_info& info)
{
    switch (backend) {
    case ma_backend_pulseaudio:
        return info.id.pulse;
    case ma_backend_alsa:
        return info.id.alsa;
    case ma_backend_coreaudio:
        return info.id.coreaudio;
    case ma_backend_wasapi:
        return utf8_of_utf16(info.id.wasapi, std::size(info.id.wasapi));
    default:
        return info.name;
    }
}

} // namespace

ma_device_config playback_config(const ma_context& context, ma_uint32 channels)
{
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = channels;
    config.sampleRate = k_sample_rate;
    if (context.backend == ma_backend_pulseaudio) {
        config.periodSizeInFrames = k_pulse_period_frames;
        // Called for what the server asks, not a whole period at a time: a
        // period's worth at once would reach the mixer's sinks as 43 ms
        // bursts.
        config.noFixedSizedCallback = MA_TRUE;
    } else {
        config.periodSizeInFrames = static_cast<ma_uint32>(k_block_frames);
    }
    return config;
}

Context::Context(AudioEngine::Backend backend)
    : backend_(backend)
{
}

Context::~Context()
{
    close();
}

ma_context* Context::get()
{
    if (!open_) {
        if (first_) {
            const ma_backend only[] = {*first_};
            open_ = ma_context_init(only, 1, nullptr, &context_) == MA_SUCCESS;
        } else {
            open_ = init_context(context_, backend_);
            if (open_) {
                first_ = context_.backend;
            }
        }
    }
    return open_ ? &context_ : nullptr;
}

void Context::close()
{
    if (open_) {
        ma_context_uninit(&context_);
        open_ = false;
    }
}

std::optional<std::vector<DeviceInfo>> Context::list()
{
    ma_context* context = get();
    ma_device_info* infos = nullptr;
    ma_uint32 count = 0;
    if (context == nullptr
        || ma_context_get_devices(context, &infos, &count, nullptr, nullptr) != MA_SUCCESS) {
        close();
        return std::nullopt;
    }
    std::vector<DeviceInfo> out;
    for (ma_uint32 i = 0; i < count; ++i) {
        out.push_back({device_key(context->backend, infos[i]), infos[i].name,
                       infos[i].isDefault != 0});
    }
    return out;
}

bool Context::list_ids(std::string_view key, ma_device_id& out, bool& listed)
{
    listed = false;
    ma_context* context = get();
    ma_device_info* infos = nullptr;
    ma_uint32 count = 0;
    if (context == nullptr
        || ma_context_get_devices(context, &infos, &count, nullptr, nullptr) != MA_SUCCESS) {
        return false;
    }
    listed = true;
    const auto* found = std::find_if(infos, infos + count, [&](const ma_device_info& info) {
        return device_key(context->backend, info) == key;
    });
    if (found == infos + count) {
        return false;
    }
    out = found->id;
    return true;
}

bool Context::find(std::string_view key, ma_device_id& out)
{
    if (key.empty()) {
        return false;
    }
    bool listed = false;
    if (list_ids(key, out, listed)) {
        return true;
    }
    if (listed) {
        return false;
    }
    close();
    return list_ids(key, out, listed);
}

std::int64_t now_ns()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::int64_t stall_ns(const ma_device& device)
{
    const auto period_ns = static_cast<std::int64_t>(device.playback.internalPeriodSizeInFrames)
                         * 1'000'000'000
                         / std::max<std::int64_t>(device.playback.internalSampleRate, 1);
    return std::max<std::int64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(k_device_stall).count(),
        k_stall_periods * period_ns);
}

} // namespace seventhslide::audio::ma
