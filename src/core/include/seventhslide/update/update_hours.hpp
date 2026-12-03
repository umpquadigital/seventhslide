#pragma once

// When a signage machine may install an update by itself: between two times
// of day, on its own clock. Hours that end before they begin run past
// midnight. A machine with none installs an update as soon as it has it.
//
// Seam: plain C++20 + nlohmann/json (no Qt).

#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::update {

struct UpdateHours {
    /// Minutes after midnight, 0 to 1439; never the same.
    int from = 0;
    int to = 0;

    /// Whether ``minute`` (after midnight) is within them: at ``from`` it is,
    /// at ``to`` no longer.
    [[nodiscard]] bool contain(int minute) const noexcept;

    /// ``{"from": "02:00", "to": "05:00"}``.
    [[nodiscard]] nlohmann::json to_json() const;
    /// None for what is no such hours, or hours with no time in them.
    [[nodiscard]] static std::optional<UpdateHours> from_json(const nlohmann::json& j);

    [[nodiscard]] bool operator==(const UpdateHours&) const = default;
};

/// ``HH:MM`` for ``minute`` after midnight.
[[nodiscard]] std::string clock_text(int minute);
/// The minute after midnight ``HH:MM`` is; none for what is not one.
[[nodiscard]] std::optional<int> clock_minute(std::string_view text);

}  // namespace seventhslide::update
