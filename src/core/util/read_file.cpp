#include "seventhslide/util/read_file.hpp"

#include <utility>

#if defined(_WIN32)
#include "patiently.hpp"

#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace seventhslide::util {

#if defined(_WIN32)

std::optional<std::string> read_file(const std::filesystem::path& path, std::uintmax_t max_bytes, Links links)
{
    // Not tried again for what is not a file: a folder refuses to open as
    // one, as a file held a moment does, and would hold up every read of it
    // for as long as the tries take.
    const DWORD refused = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE
                          | (links == Links::Refuse ? FILE_ATTRIBUTE_REPARSE_POINT : 0);
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & refused) != 0) {
        return std::nullopt;
    }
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
    // Only a file on a disk: a pipe or a device opens too.
    LARGE_INTEGER size{};
    if (GetFileType(file) == FILE_TYPE_DISK && GetFileSizeEx(file, &size) != 0 && size.QuadPart >= 0
        && static_cast<std::uintmax_t>(size.QuadPart) <= max_bytes) {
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

std::optional<std::string> read_file(const std::filesystem::path& path, std::uintmax_t max_bytes, Links links)
{
    // Not held up by what is not a file: a pipe opens at once, and is let be.
    const int fd = ::open(path.c_str(),
                          O_RDONLY | O_CLOEXEC | O_NONBLOCK | (links == Links::Refuse ? O_NOFOLLOW : 0));
    if (fd < 0) {
        return std::nullopt;
    }
    std::optional<std::string> out;
    // Only a file: a folder or a pipe opens too, and says no size worth
    // reading.
    struct stat st {};
    if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 0
        && static_cast<std::uintmax_t>(st.st_size) <= max_bytes) {
        std::string bytes(static_cast<std::size_t>(st.st_size), '\0');
        std::size_t got = 0;
        bool ok = true;
        while (ok && got < bytes.size()) {
            const auto n = ::read(fd, bytes.data() + got, bytes.size() - got);
            if (n > 0) {
                got += static_cast<std::size_t>(n);
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                ok = false;  // an error, or the file shorter than it said
            }
        }
        if (ok) {
            out = std::move(bytes);
        }
    }
    ::close(fd);
    return out;
}

#endif

}  // namespace seventhslide::util
