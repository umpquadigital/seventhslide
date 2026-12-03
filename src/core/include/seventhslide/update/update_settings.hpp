#pragma once

// How a signage machine's updates are set, by an editor, and kept on the
// machine: whether it installs them by itself, and when.
//
// Seam: plain C++20 + nlohmann/json (no Qt).

#include "seventhslide/update/update_hours.hpp"

#include <nlohmann/json_fwd.hpp>

#include <optional>

namespace seventhslide::update {

struct UpdateSettings {
    /// Off, an update is found and waits for an editor to say to install it.
    bool automatic = true;
    /// When it may install one by itself; none: at any time.
    std::optional<UpdateHours> hours;

    /// ``{"automatic": true, "hours": {"from": "02:00", "to": "05:00"}}``, or
    /// null hours.
    [[nodiscard]] nlohmann::json to_json() const;
    /// None for what is no such settings.
    [[nodiscard]] static std::optional<UpdateSettings> from_json(const nlohmann::json& j);

    [[nodiscard]] bool operator==(const UpdateSettings&) const = default;
};

}  // namespace seventhslide::update
