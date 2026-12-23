#pragma once

// A clock nobody sets, which counts on while the computer sleeps. The
// standard's steady_clock does not say whether it does, and on Linux it stops.

#include <cstdint>

namespace seventhslide::platform {

/// Milliseconds since the computer started, or since some moment before.
[[nodiscard]] std::int64_t since_boot_ms();

}  // namespace seventhslide::platform
