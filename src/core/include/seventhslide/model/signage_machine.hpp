#pragma once

// A signage machine as a library knows it: what it last said of its hardware
// (``MachineHardware``), for a program's destinations and sources to be set
// for it from any computer, whether or not it is reachable then. A machine
// says so in its status (``signage_status``); an editor that hears it writes
// it here when it differs. Its member list entry says who it is and that it
// is a signage machine; this says what it has.

#include <nlohmann/json.hpp>

#include <string>
#include <utility>
#include <vector>

namespace seventhslide::model {

/// What a signage machine has to show a program on, and to show it from.
struct MachineHardware {
    /// A screen, as a display destination is pointed at it
    /// (``render::DeviceCatalog::screen_key``).
    struct Display {
        std::string key;
        /// "Screen 1 · DELL U2720Q · 3840×2160".
        std::string label;
        /// In device pixels.
        int width = 0;
        int height = 0;

        [[nodiscard]] bool operator==(const Display&) const = default;
    };
    /// A device, by the id that picks it and the name people know it by.
    struct Device {
        std::string id;
        std::string label;

        [[nodiscard]] bool operator==(const Device&) const = default;
    };

    std::vector<Display> displays;
    /// Sound outputs (``audio::playback_devices``).
    std::vector<Device> sound;
    /// Video capture devices: webcams, capture cards.
    std::vector<Device> capture;
    /// DeckLink devices.
    std::vector<Device> decklink;
    /// The NDI sources it could see, as each names itself.
    std::vector<std::string> ndi;

    /// Its sound outputs, capture and DeckLink devices are those of
    /// ``listed``.
    void take_devices(MachineHardware listed)
    {
        sound = std::move(listed.sound);
        capture = std::move(listed.capture);
        decklink = std::move(listed.decklink);
    }

    [[nodiscard]] bool operator==(const MachineHardware&) const = default;

    [[nodiscard]] nlohmann::json to_json() const;
    /// ``j`` as hardware: what is not of the shape is left out, never
    /// refused (a later SeventhSlide's report may say more). A screen or
    /// device with no label goes by its key or id.
    [[nodiscard]] static MachineHardware from_json(const nlohmann::json& j);
};

/// A signage machine of the library, as its row keeps it.
struct SignageMachine {
    /// Its machine id, as the member list has it.
    std::string machine_id;
    /// What it called itself when it last reported.
    std::string name;
    MachineHardware hardware;
    /// When it last reported something new: ISO 8601, UTC.
    std::string reported_at;

    [[nodiscard]] bool operator==(const SignageMachine&) const = default;

    /// Machine ``machine_id`` as its ``status`` (``signage_status``) says it
    /// is, at ``reported_at``: what is not of the shape is left out, as
    /// ``MachineHardware::from_json`` leaves it, and a name too long to be
    /// one is none.
    [[nodiscard]] static SignageMachine from_status(std::string machine_id, const nlohmann::json& status,
                                                    std::string reported_at);
};

}  // namespace seventhslide::model
