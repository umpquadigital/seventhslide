#include "seventhslide/platform/since_boot.hpp"

#if defined(_WIN32)
#include <windows.h>
#else
#include <ctime>
#endif

namespace seventhslide::platform {

std::int64_t since_boot_ms()
{
#if defined(_WIN32)
    return static_cast<std::int64_t>(GetTickCount64());
#else
    // Linux's monotonic clock stops while the computer sleeps; macOS's does not.
#if defined(__linux__)
    constexpr clockid_t clock = CLOCK_BOOTTIME;
#else
    constexpr clockid_t clock = CLOCK_MONOTONIC;
#endif
    timespec t{};
    (void)clock_gettime(clock, &t);
    return std::int64_t{t.tv_sec} * 1000 + t.tv_nsec / 1'000'000;
#endif
}

}  // namespace seventhslide::platform
