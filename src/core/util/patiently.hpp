#pragma once

// Trying a Windows file call again while another program holds the file a
// moment. Windows only: atomic_file.cpp's moves and removes, and
// read_file.cpp's reads.

#if defined(_WIN32)

#include <windows.h>

#include <algorithm>

namespace seventhslide::util::detail {

/// ``step`` (a call that sets the last error when it fails) until it works,
/// trying again for about a second, waiting longer each time, while it is
/// refused for access or sharing. A file open without the sharing a call
/// needs - a reader, a virus scanner or a sync client looking at it, another
/// thread's move of it still finishing - refuses to be read, replaced or
/// removed on Windows, which on POSIX would not stop any of them. Those let
/// go soon.
template <typename Step>
[[nodiscard]] bool patiently(Step step)
{
    constexpr int k_tries = 12;
    for (int attempt = 0;; ++attempt) {
        if (step()) {
            return true;
        }
        const DWORD error = GetLastError();
        if ((error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) || attempt + 1 == k_tries) {
            return false;
        }
        Sleep(attempt == 0 ? 0 : std::min<DWORD>(DWORD{1} << (attempt - 1), 250));
    }
}

}  // namespace seventhslide::util::detail

#endif
