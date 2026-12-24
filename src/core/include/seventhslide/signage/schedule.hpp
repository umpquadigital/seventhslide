#pragma once

// How a schedule entry plays: what its speed means for its content, the
// speeds and times it may have, and the data its row plays with.
//
// A step is what one auto-advance tick moves through: a cue of a song or a
// Bible passage, a build step of a Freeform slide, a picture of an image
// folder. Content with steps shows each for its speed and ends after its
// last. An image, a web page or a live source shows for its speed, or Until
// it ends (0), which keeps it up until its end time. A video or audio file
// plays To the end (0), or for its speed, looping if the file is shorter.
//
// Starts and Ends are wall-clock times in the program's time zone, local
// ``yyyy-MM-ddTHH:mm:ss``; empty is Now and Forever. The caller turns them
// into instants (plan.hpp): this reads no clock and no time zone.
//
// An entry's copy holds what it plays and nothing of how: its row plays with
// ``autoplay`` and ``loop`` set from its speed (``play_data``), and they are
// never stored (``content_data``).
//
// Seam: Qt Core (a time read as one) and nlohmann/json.

#include "seventhslide/model/signage_program.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::signage {

/// What an entry's speed is, by its content.
enum class Pace {
    /// Song, Bible, Freeform: the time each step shows.
    Steps,
    /// Image, web page, live source: how long it shows; 0 is Until it ends.
    Hold,
    /// Video, audio: how long it plays, looping if the file is shorter; 0 is
    /// To the end.
    Media,
};

/// ``item_type``'s pace; none for what is not an entry (a divider).
[[nodiscard]] std::optional<Pace> pace_of(std::string_view item_type);

/// The shortest step: one second.
inline constexpr std::int64_t k_min_speed_ms = 1000;
/// The longest speed of any kind: a day.
inline constexpr std::int64_t k_max_speed_ms = 24LL * 60 * 60 * 1000;

/// What an entry of ``item_type`` starts with: 8 seconds a step, 10 seconds
/// held, and To the end.
[[nodiscard]] std::int64_t default_speed_ms(std::string_view item_type);

/// Why ``speed_ms`` cannot be the speed of an entry of ``item_type``; empty
/// when it can.
[[nodiscard]] std::string speed_refusal(std::string_view item_type, std::int64_t speed_ms);

/// ``text`` is a local ``yyyy-MM-ddTHH:mm:ss`` time of a real date.
[[nodiscard]] bool is_local_time(std::string_view text);

/// Why ``starts_at`` and ``ends_at`` cannot be an entry's times; empty when
/// they can. Each is empty or a local time, and an end at or before the
/// start is refused.
[[nodiscard]] std::string times_refusal(std::string_view starts_at, std::string_view ends_at);

/// An entry of ``item_type`` at ``speed_ms``, with an end or none, is Until
/// it ends and Forever: once it plays, its stack plays nothing else
/// (``never_reached``).
[[nodiscard]] bool holds_forever(std::string_view item_type, std::int64_t speed_ms, bool has_end);

/// The data ``entry``'s row plays with: its copy, and for video or audio,
/// ``autoplay`` on and ``loop`` on when it plays for a set time.
[[nodiscard]] nlohmann::json play_data(const model::SignageEntry& entry);

/// ``data`` as an entry keeps it: without how it plays (``play_data``).
[[nodiscard]] nlohmann::json content_data(nlohmann::json data);

}  // namespace seventhslide::signage
