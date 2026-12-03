#include "seventhslide/machine/hardware.hpp"

#include "ffmpeg_live_input.hpp"

#include <seventhslide/audio/device_sink.hpp>
#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/device_catalog.hpp>
#include <seventhslide/render/ndi_receive.hpp>

#include <algorithm>

namespace seventhslide::machine {

HardwareWatch::HardwareWatch()
{
    if (render::ndi_receive_available()) {
        ndi_ = std::make_unique<render::NdiFinder>();
    }
}

HardwareWatch::~HardwareWatch() = default;

model::MachineHardware HardwareWatch::screens() const
{
    model::MachineHardware out;
    for (const auto& screen : render::DeviceCatalog::screens()) {
        out.displays.push_back({screen.key.toStdString(), screen.label.toStdString(), screen.native.width(),
                                screen.native.height()});
    }
    if (ndi_ && ndi_->available()) {
        out.ndi = ndi_->sources();
        std::ranges::sort(out.ndi);
    }
    return out;
}

model::MachineHardware HardwareWatch::devices()
{
    model::MachineHardware out;
    for (const auto& device : audio::playback_devices()) {
        out.sound.push_back({device.id, device.name});
    }
    // A capture device is known by its name, as a live source names it.
    for (const auto& device : app::capture_devices()) {
        out.capture.push_back({device.name, device.name});
    }
    for (const auto& device : render::bmd_list_devices()) {
        out.decklink.push_back({device.id.toStdString(), device.label.toStdString()});
    }
    return out;
}

}  // namespace seventhslide::machine
