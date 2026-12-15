#include "seventhslide/util/file_lock.hpp"

#include <system_error>

#if defined(_WIN32)
#include "patiently.hpp"

#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace seventhslide::util {

#if defined(_WIN32)

FileLock::~FileLock()
{
    if (file_ != nullptr) {
        CloseHandle(file_);
    }
}

FileLock::Got FileLock::take(const std::filesystem::path& path)
{
    if (file_ != nullptr) {
        return Got::Taken;
    }
    // Shared to read and write, so it is the lock that says who holds it; not
    // to delete, so the file locked stays the one at its name; and not
    // inherited, so what this program starts does not keep the file, or its
    // folder, from being deleted or moved. The lock is this process's alone,
    // and goes as it closes its handle, whatever copies its children have.
    HANDLE file = INVALID_HANDLE_VALUE;
    if (!detail::patiently([&] {
            file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                               nullptr);
            return file != INVALID_HANDLE_VALUE;
        })) {
        error_ = std::system_category().message(static_cast<int>(GetLastError()));
        return Got::Failed;
    }
    OVERLAPPED at{};
    if (LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at) == 0) {
        const DWORD error = GetLastError();
        CloseHandle(file);
        if (error == ERROR_LOCK_VIOLATION) {
            return Got::Held;
        }
        error_ = std::system_category().message(static_cast<int>(error));
        return Got::Failed;
    }
    file_ = file;
    return Got::Taken;
}

#else

FileLock::~FileLock()
{
    if (file_ >= 0) {
        ::close(file_);
    }
}

FileLock::Got FileLock::take(const std::filesystem::path& path)
{
    if (file_ >= 0) {
        return Got::Taken;
    }
    // Closed on exec, so what this program starts does not hold it. A copy of
    // this process does until it execs or ends, and on macOS until the kernel
    // has let go of the image it exec'd from, a moment after.
    const int file = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (file < 0) {
        error_ = std::system_category().message(errno);
        return Got::Failed;
    }
    int locked = -1;
    do {
        locked = ::flock(file, LOCK_EX | LOCK_NB);
    } while (locked != 0 && errno == EINTR);
    if (locked != 0) {
        const int error = errno;
        ::close(file);
        if (error == EWOULDBLOCK) {
            return Got::Held;
        }
        error_ = std::system_category().message(error);
        return Got::Failed;
    }
    file_ = file;
    return Got::Taken;
}

#endif

}  // namespace seventhslide::util
