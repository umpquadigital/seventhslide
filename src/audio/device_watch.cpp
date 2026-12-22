#include "seventhslide/audio/device_watch.hpp"

#include "ma_devices.hpp"

#include <algorithm>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace seventhslide::audio {
namespace {

/// How often the system's devices are listed: soon enough that a projector
/// plugged in plays within a moment, seldom enough to cost nothing.
constexpr std::chrono::milliseconds k_interval{2000};

DeviceWatch::Lister system_lister(AudioEngine::Backend backend)
{
    // Kept between listings, and opened afresh after one fails (a sound
    // server restarting). Only the watch's thread uses it.
    auto context = std::make_shared<ma::Context>(backend);
    return [context] { return context->list(); };
}

} // namespace

struct DeviceWatch::Impl {
    Impl(Lister l, std::chrono::milliseconds i)
        : lister(std::move(l))
        , interval(i)
    {
        thread = std::thread([this] { run(); });
    }

    ~Impl()
    {
        {
            std::lock_guard lock(mu);
            stopping = true;
        }
        wake.notify_all();
        thread.join();
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    void run()
    {
        std::unique_lock lock(mu);
        while (!stopping) {
            lock.unlock();
            if (take(lister())) {
                std::lock_guard call(call_mu);
                if (on_change) {
                    on_change();
                }
            }
            lock.lock();
            wake.wait_for(lock, interval, [this] { return stopping; });
        }
    }

    /// Keep what a listing found: whether the devices' ids, or which is the
    /// default, changed.
    bool take(std::optional<std::vector<DeviceInfo>> found)
    {
        auto list = std::move(found).value_or(std::vector<DeviceInfo>{});
        std::vector<std::string> ids;
        ids.reserve(list.size());
        std::string default_id;
        for (const auto& device : list) {
            ids.push_back(device.id);
            if (device.is_default) {
                default_id = device.id;
            }
        }
        std::ranges::sort(ids);
        std::lock_guard lock(mu);
        const bool changed = generation == 0 || ids != keys || default_id != default_key;
        devices = std::move(list);
        keys = std::move(ids);
        default_key = std::move(default_id);
        if (changed) {
            ++generation;
        }
        return changed;
    }

    const Lister lister;
    const std::chrono::milliseconds interval;
    mutable std::mutex mu;
    std::condition_variable wake;
    bool stopping = false;
    std::vector<DeviceInfo> devices;
    /// The devices' ids, sorted, and the default's.
    std::vector<std::string> keys;
    std::string default_key;
    std::uint64_t generation = 0;
    /// Held while ``on_change`` is called or replaced; never with ``mu``.
    std::mutex call_mu;
    std::function<void()> on_change;
    std::thread thread;
};

DeviceWatch::DeviceWatch(AudioEngine::Backend backend)
    : DeviceWatch(system_lister(backend), k_interval)
{
}

DeviceWatch::DeviceWatch(Lister lister, std::chrono::milliseconds interval)
    : impl_(std::make_unique<Impl>(std::move(lister), interval))
{
}

DeviceWatch::~DeviceWatch() = default;

std::vector<DeviceInfo> DeviceWatch::devices() const
{
    std::lock_guard lock(impl_->mu);
    return impl_->devices;
}

std::optional<DeviceInfo> DeviceWatch::find(std::string_view key) const
{
    std::lock_guard lock(impl_->mu);
    const auto it = std::ranges::find(impl_->devices, key, &DeviceInfo::id);
    if (it == impl_->devices.end()) {
        return std::nullopt;
    }
    return *it;
}

std::uint64_t DeviceWatch::generation() const
{
    std::lock_guard lock(impl_->mu);
    return impl_->generation;
}

void DeviceWatch::set_on_change(std::function<void()> on_change)
{
    std::lock_guard lock(impl_->call_mu);
    impl_->on_change = std::move(on_change);
}

} // namespace seventhslide::audio
