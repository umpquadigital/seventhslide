#pragma once

// A large file that takes no room on disk, for what must not be read whole.

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>

#if defined(_WIN32)
#include <windows.h>
#include <winioctl.h>
#endif

namespace seventhslide::test {

/// Make ``path``, a file that is there, ``size`` bytes long, zeros after what
/// it holds and none of them stored. Skips the test on a file system that
/// would store them.
inline void lengthen_unstored(const std::filesystem::path& path, std::uint64_t size)
{
#if defined(_WIN32)
    // The zeros would be written out on Windows: NTFS stores a file's length
    // unless it is sparse, and the C runtime's resize (under
    // std::filesystem::resize_file) writes the zeros itself. Marked sparse
    // and lengthened by its end, the file stores nothing. (Linux and macOS
    // file systems leave the hole unwritten as it is.)
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    DWORD unused = 0;
    const bool sparse =
        DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &unused, nullptr) != 0;
    LARGE_INTEGER end{};
    end.QuadPart = static_cast<LONGLONG>(size);
    const bool sized =
        sparse && SetFilePointerEx(file, end, nullptr, FILE_BEGIN) != 0 && SetEndOfFile(file) != 0;
    CloseHandle(file);
    if (!sparse) {
        SKIP("this file system has no sparse files, and the test would write the whole size");
    }
    REQUIRE(sized);
#else
    std::filesystem::resize_file(path, size);
#endif
    REQUIRE(std::filesystem::file_size(path) == size);
}

}  // namespace seventhslide::test
