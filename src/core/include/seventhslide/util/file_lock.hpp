#pragma once

// A file only one running program holds at a time: the app's data folder's
// (src/app/main.cpp), a server's (server/data_folder.hpp) and a signage
// machine's (machine/machine.hpp). The system
// holds the lock, not what is in the file or its being there: it ends with
// the program however that ends, and the file stays. What the program starts
// does not hold it.
//
// Seam: the system's file locks (no Qt). Not thread-safe.

#include <filesystem>
#include <string>

namespace seventhslide::util {

class FileLock {
public:
    enum class Got {
        /// Held here, from now until this goes.
        Taken,
        /// Another program (or another ``FileLock``) holds it.
        Held,
        /// Whether one does cannot be told (``error``): the file cannot be
        /// opened, or its filesystem has no locks.
        Failed,
    };

    FileLock() = default;
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    FileLock(FileLock&&) = delete;
    FileLock& operator=(FileLock&&) = delete;

    /// Take the lock at ``path``, making the file; never waits for it.
    /// ``Taken`` once this holds one.
    [[nodiscard]] Got take(const std::filesystem::path& path);
    /// Why the last ``take`` ``Failed``, in the system's words: for the log.
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

private:
    std::string error_;
#if defined(_WIN32)
    void* file_ = nullptr;
#else
    int file_ = -1;
#endif
};

}  // namespace seventhslide::util
