#pragma once

// How a signage machine's updates are set, by an editor, and kept on the
// machine: whether it installs them by itself, when, and from which release
// channel.
//
// Seam: plain C++20 + nlohmann/json (no Qt).

#include "seventhslide/update/releases.hpp"
#include "seventhslide/update/update_hours.hpp"

#include <nlohmann/json_fwd.hpp>

#include <optional>

namespace seventhslide::update {

struct UpdateSettings {
    /// Off, an update is found and waits for an editor to say to install it.
    bool automatic = true;
    /// When it may install one by itself; none: at any time.
    std::optional<UpdateHours> hours;
    /// Which releases it takes; none until an editor sets it, which a
    /// machine takes as stable.
    std::optional<Channel> channel;

    /// ``{"automatic": true, "channel": "beta", "hours": {"from": "02:00",
    /// "to": "05:00"}}``, or null hours; no ``channel`` while none is set.
    [[nodiscard]] nlohmann::json to_json() const;
    /// None for what is no such settings.
    [[nodiscard]] static std::optional<UpdateSettings> from_json(const nlohmann::json& j);

    [[nodiscard]] bool operator==(const UpdateSettings&) const = default;
};

}  // namespace seventhslide::update
