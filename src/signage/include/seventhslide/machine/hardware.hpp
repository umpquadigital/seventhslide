#pragma once

// What this computer has to show a program on and from, for a signage
// machine's status (``model::MachineHardware``): its screens, as a display
// destination is pointed at them (``render::DeviceCatalog``), its sound
// outputs, its capture and DeckLink devices, and the NDI sources it sees.
//
// Its screens and the NDI sources it sees are asked on the GUI thread, where
// they are at hand; its devices, which may take a while to list, anywhere
// (``hardware_devices``), so a machine playing is not held up by the listing.
//
// Seam: Qt Gui (the screens), the render and audio modules.

#include "seventhslide/model/signage_machine.hpp"

namespace seventhslide::render {
class NdiFinder;
}

namespace seventhslide::machine {

/// Its screens and the NDI sources ``ndi`` sees, now. Call on the GUI thread.
[[nodiscard]] model::MachineHardware hardware_screens(const render::NdiFinder& ndi);
/// Its sound outputs, capture and DeckLink devices, now: from any thread.
[[nodiscard]] model::MachineHardware hardware_devices();

}  // namespace seventhslide::machine
