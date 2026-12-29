#pragma once

// Audio levels as the mixer shows and applies them: decibels and linear gain,
// and the fader's taper. A fader runs from silence to 0 dB, with no boost; the
// taper, which a meter is drawn on too, is OBS Studio's logarithmic one.

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::media {

/// The fader's travel: anything below this is the bottom of the fader, silence.
inline constexpr double k_fader_floor_db = -96.0;

/// ``db`` as a level the mixer accepts: at most 0 dB, -infinity (silence) at
/// or below ``k_fader_floor_db``, and 0 dB for NaN.
[[nodiscard]] double normalize_gain_db(double db) noexcept;

/// Linear amplitude for ``db``; 0 for -infinity, and 1 (0 dB) for NaN, as
/// ``normalize_gain_db`` reads it.
[[nodiscard]] double db_to_gain(double db) noexcept;
/// Decibels for linear amplitude ``gain``; -infinity for 0 or less.
[[nodiscard]] double gain_to_db(double gain) noexcept;

/// The level at fader position ``position`` (0 at the bottom, 1 at the top).
[[nodiscard]] double fader_db(double position) noexcept;
/// The fader position (0 to 1) that gives level ``db``, which is also how far
/// up its meter ``db`` dBFS reaches.
[[nodiscard]] double fader_position(double db) noexcept;

/// A strip's readout: "0.0 dB", "−12.5 dB", "−∞ dB" (UTF-8).
[[nodiscard]] std::string format_gain_db(double db);
/// The level typed as ``text``, to the tenth the readout has: "-12", "−12.5 dB"
/// or "-inf", with ``k_fader_floor_db`` for silence. None for anything else, a
/// level above 0 dB among them.
[[nodiscard]] std::optional<double> parse_gain_db(std::string_view text);

} // namespace seventhslide::media
