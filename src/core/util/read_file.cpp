#include "seventhslide/util/read_file.hpp"

#include <utility>

#if defined(_WIN32)
#include "patiently.hpp"

#include <windows.h>
#else
#include <fstream>
#endif

namespace seventhslide::util {

#if defined(_WIN32)

std::optional<std::string> read_file(const std::filesystem::path& path)
{
    // Open sharing everything, so this read refuses no writer that replaces
    // or removes the file meanwhile; and try again while another program
    // holds the file in a way that refuses reading (a virus scanner, a move
    // of it still finishing).
    HANDLE file = INVALID_HANDLE_VALUE;
    if (!detail::patiently([&] {
            file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            return file != INVALID_HANDLE_VALUE;
        })) {
        return std::nullopt;
    }
    std::optional<std::string> out;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) != 0 && size.QuadPart >= 0) {
        std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
        char* at = bytes.data();
        auto left = bytes.size();
        bool ok = true;
        while (ok && left > 0) {
            const DWORD chunk = left > 0x40000000 ? 0x40000000 : static_cast<DWORD>(left);
            DWORD got = 0;
            ok = ReadFile(file, at, chunk, &got, nullptr) != 0 && got > 0;
            at += got;
            left -= got;
        }
        if (ok) {
            out = std::move(bytes);
        }
    }
    CloseHandle(file);
    return out;
}

#else

std::optional<std::string> read_file(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return std::nullopt;
    }
    const auto size = static_cast<std::streamoff>(in.tellg());
    if (size < 0 || !in.seekg(0)) {
        return std::nullopt;
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    if (!in.read(out.data(), size)) {
        return std::nullopt;
    }
    return out;
}

#endif

}  // namespace seventhslide::util
