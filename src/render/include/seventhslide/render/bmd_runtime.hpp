#pragma once

// Runtime discovery of the Blackmagic DeckLink driver (Desktop Video).
//
// SeventhSlide never ships, links, or redistributes any Blackmagic binary. The
// operator installs Desktop Video themselves; the vendored SDK dispatch
// (third_party/decklink) dlopen's it at run time, and we light up the
// Blackmagic destination type only when it is actually there. Everything here
// is safe to call on a machine that has never heard of DeckLink.
//
// NOTE: no SDK header is included here, deliberately - the SDK include path is
// PRIVATE to seventhslide_render. Video modes cross this boundary as opaque
// string keys, not as BMDDisplayMode.

#include <QString>

#include <chrono>
#include <vector>

namespace seventhslide::render {

/// One DeckLink sub-device (output-capable ones for the destinations,
/// capture-capable ones for the Live tab).
struct BmdDeviceInfo {
    /// Stable key persisted on the destination. Device handle where the driver
    /// offers one, else persistent ID, else the display name.
    QString id;
    QString name;   ///< GetDisplayName - distinguishes sub-devices ("... (1)")
    QString model;  ///< GetModelName
    QString label;  ///< Operator-facing, "name - model"
    bool can_output = false;
    bool can_capture = false;
    bool supports_internal_key = false;
    bool supports_external_key = false;
};

/// One video mode an output-capable device can be set to.
struct BmdDisplayModeInfo {
    QString key;   ///< Opaque persisted key (the mode's four-character code)
    QString name;  ///< "1080i59.94" as the driver names it
    int width = 0;
    int height = 0;
    long long frame_duration = 0;  ///< e.g. 1001
    long long time_scale = 0;      ///< e.g. 30000
    bool interlaced = false;
    /// The device can key in this mode (its keyer takes BGRA in it).
    bool can_key = false;

    /// Frames per second, 0 when the driver reported no usable rate.
    [[nodiscard]] double fps() const noexcept;
    /// How long one frame lasts (``frame_period``), clamped to something
    /// sane: the cadence an output in this mode is fed at. As 30 a second
    /// when the driver reported no usable rate.
    [[nodiscard]] std::chrono::nanoseconds tick_interval() const noexcept;
};

/// The DeckLink SDK release whose headers this build was made with ("16.6"),
/// empty where no SDK is built in.
[[nodiscard]] QString bmd_sdk_version();

/// What the probe found of the DeckLink driver, Desktop Video.
enum class BmdDriverState {
    Missing,      ///< not installed
    Outdated,     ///< older than the oldest that has the interfaces this build calls
    Unanswering,  ///< installed, but it gave no way to list its devices
    Ready,
};

/// Whether a driver that reports ``api_version`` (BMDDeckLinkAPIVersion: the
/// major, minor and sub-version in its top three bytes) has every interface
/// this build calls: Desktop Video 16.0 or later.
[[nodiscard]] bool bmd_driver_supported(long long api_version) noexcept;

/// The state for what a probe saw: whether the driver's library answered at
/// all, the version it reported (0 when it reported none), and whether it
/// gave a device iterator. A version known to be too old decides on its own.
[[nodiscard]] BmdDriverState bmd_driver_state(bool answered, long long api_version,
                                              bool iterates) noexcept;

/// ``api_version`` as text, "16.4.0".
[[nodiscard]] QString bmd_api_version_text(long long api_version);

/// Operator-facing reason Blackmagic is greyed out in ``state``, naming the
/// driver's ``version`` where it is known. Empty for ``Ready``.
[[nodiscard]] QString bmd_unavailable_message(BmdDriverState state, const QString& version);

/// The driver as the last probe found it. Probes on first use; call
/// ``bmd_runtime_refresh()`` to look again.
[[nodiscard]] BmdDriverState bmd_runtime_state();

/// True when the driver is ``Ready``: found, new enough, and listing devices.
/// NOTE: this says the DRIVER is usable, not that a card is attached - see
/// ``bmd_list_devices()``. The two states are surfaced differently in the UI.
[[nodiscard]] bool bmd_runtime_available();

/// Driver API version ("16.4.0") of a driver that answered, usable or not;
/// empty when none did.
[[nodiscard]] QString bmd_runtime_version();

/// Absolute path of the loaded driver library, empty when none was loaded or
/// the platform cannot report it. Support logs only.
[[nodiscard]] QString bmd_runtime_path();

/// Operator-facing explanation of why Blackmagic is greyed out: the driver is
/// missing, too old or not answering. Never empty.
[[nodiscard]] QString bmd_missing_message();

/// Operator-facing explanation for "driver installed, but no card". Never empty.
[[nodiscard]] QString bmd_no_device_message();

/// Probe again. A driver that is already usable is kept as it is. The SDK's
/// dispatch loads the driver library once per process, so a Desktop Video
/// installed or updated after the first probe is found only after a restart.
void bmd_runtime_refresh();

/// Output-capable devices, freshly enumerated (never cached - cards are
/// hot-pluggable and profiles reshuffle sub-devices). Empty when the driver is
/// absent or no card is attached.
[[nodiscard]] std::vector<BmdDeviceInfo> bmd_list_devices();

/// Video modes ``device_id`` can output. Empty when the device is gone.
[[nodiscard]] std::vector<BmdDisplayModeInfo> bmd_list_display_modes(const QString& device_id);

}  // namespace seventhslide::render
