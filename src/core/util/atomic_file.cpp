#include "seventhslide/util/atomic_file.hpp"

#include "seventhslide/util/strings.hpp"

#include <chrono>
#include <exception>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include "patiently.hpp"

#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace seventhslide::util {
namespace {

/// How far a file written is flushed: not at all; so far that nothing written
/// after it is on the disk before it; or onto the disk.
enum class Flush { None, InOrder, Full };

#if defined(_WIN32)

/// Flush the file at ``path``, always onto the disk.
[[nodiscard]] bool sync_path(const std::filesystem::path& path, Flush /*flush*/ = Flush::Full)
{
    HANDLE file = INVALID_HANDLE_VALUE;
    const bool open = detail::patiently([&] {
        file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        return file != INVALID_HANDLE_VALUE;
    });
    if (!open) {
        return false;
    }
    const bool ok = FlushFileBuffers(file) != 0;
    return CloseHandle(file) != 0 && ok;
}

/// Write ``contents`` to a file made new at ``path``. ``access`` changes
/// nothing on Windows: the file takes its folder's rules.
[[nodiscard]] NewFile write_contents(const std::filesystem::path& path,
                                     std::string_view contents,
                                     Flush flush,
                                     FileAccess /*access*/)
{
    // CREATE_NEW: whatever is at the name already, a link included, is not
    // opened.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS ? NewFile::There : NewFile::Failed;
    }
    bool ok = true;
    const char* data = contents.data();
    std::size_t left = contents.size();
    while (ok && left > 0) {
        const DWORD chunk = left > 0x40000000 ? 0x40000000 : static_cast<DWORD>(left);
        DWORD written = 0;
        ok = WriteFile(file, data, chunk, &written, nullptr) != 0 && written > 0;
        data += written;
        left -= written;
    }
    ok = ok && (flush == Flush::None || FlushFileBuffers(file) != 0);
    return CloseHandle(file) != 0 && ok ? NewFile::Written : NewFile::Failed;
}

using detail::patiently;

/// Put ``from`` in place of ``to`` in one step, so a crash leaves either the
/// old file or the new one - never neither. With ``sync``, return once the
/// move is on the disk.
[[nodiscard]] bool replace_file(const std::filesystem::path& from,
                                const std::filesystem::path& to,
                                bool sync)
{
    // Not every std::filesystem::rename on Windows replaces an existing file
    // (MinGW's does not); this is the documented atomic replace.
    const DWORD flags = MOVEFILE_REPLACE_EXISTING | (sync ? MOVEFILE_WRITE_THROUGH : 0);
    return patiently([&] { return MoveFileExW(from.c_str(), to.c_str(), flags) != 0; });
}

/// Put ``from`` at ``to`` in one step, unless ``to`` is there. Windows has
/// one way.
[[nodiscard]] NewFile place_file(const std::filesystem::path& from,
                                 const std::filesystem::path& to,
                                 detail::Placement /*how*/)
{
    if (patiently([&] { return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != 0; })) {
        return NewFile::Written;
    }
    const DWORD error = GetLastError();
    return error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS ? NewFile::There : NewFile::Failed;
}

/// Windows begins by itself.
void begin_to_write(const std::filesystem::path& /*path*/) {}

[[nodiscard]] bool remove_regular_file(const std::filesystem::path& path)
{
    return patiently([&] {
        return DeleteFileW(path.c_str()) != 0 || GetLastError() == ERROR_FILE_NOT_FOUND
               || GetLastError() == ERROR_PATH_NOT_FOUND;
    });
}

#else

/// Flush ``fd`` to the disk. macOS's fsync stops at the drive's cache;
/// F_FULLFSYNC goes through it where the filesystem supports it.
[[nodiscard]] bool sync_fd(int fd)
{
#if defined(F_FULLFSYNC)
    if (::fcntl(fd, F_FULLFSYNC) == 0) {
        return true;
    }
#endif
    return ::fsync(fd) == 0;
}

/// Flush ``fd`` before all that is written after it. macOS's F_BARRIERFSYNC
/// does so without waiting for the drive's cache; elsewhere it takes a flush to
/// the disk.
[[nodiscard]] bool order_fd(int fd)
{
#if defined(F_BARRIERFSYNC)
    if (::fcntl(fd, F_BARRIERFSYNC) == 0) {
        return true;
    }
#endif
    return sync_fd(fd);
}

/// Flush the file at ``path``, as ``flush`` says.
[[nodiscard]] bool sync_path(const std::filesystem::path& path, Flush flush = Flush::Full)
{
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    const bool ok = flush == Flush::Full ? sync_fd(fd) : order_fd(fd);
    return ::close(fd) == 0 && ok;
}

/// Have the disk begin to write the file at ``path``, and not wait: the flush of
/// the first of many files then finds a place for them all, where each would else
/// be flushed after a place was found for it alone.
void begin_to_write([[maybe_unused]] const std::filesystem::path& path)
{
#if defined(__linux__)
    if (const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
        (void)::sync_file_range(fd, 0, 0, SYNC_FILE_RANGE_WRITE);  // the flush tells what fails
        ::close(fd);
    }
#endif
}

/// Flush the folder ``dir``, where a rename into it lives. False only when the
/// disk failed or is full: some filesystems have no flush for a folder.
[[nodiscard]] bool sync_folder(const std::filesystem::path& dir)
{
    const int dir_fd = ::open(dir.empty() ? "." : dir.c_str(), O_RDONLY | O_CLOEXEC);
    if (dir_fd < 0) {
        return true;
    }
    const bool ok =
        sync_fd(dir_fd) || (errno != EIO && errno != ENXIO && errno != ENOSPC && errno != EDQUOT);
    ::close(dir_fd);
    return ok;
}

/// Write ``contents`` to a file made new at ``path``. ``OwnerOnly`` is the
/// mode it is made with, so it holds before a byte is written.
[[nodiscard]] NewFile write_contents(const std::filesystem::path& path,
                                     std::string_view contents,
                                     Flush flush,
                                     FileAccess access)
{
    // O_EXCL: whatever is at the name already, a link included, is not
    // opened (O_NOFOLLOW says so for a link as well).
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                          access == FileAccess::OwnerOnly ? 0600 : 0666);
    if (fd < 0) {
        return errno == EEXIST || errno == ELOOP ? NewFile::There : NewFile::Failed;
    }
    bool ok = true;
    const char* data = contents.data();
    std::size_t left = contents.size();
    while (ok && left > 0) {
        const ssize_t n = ::write(fd, data, left);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        ok = n > 0;
        if (ok) {
            data += n;
            left -= static_cast<std::size_t>(n);
        }
    }
    ok = ok && (flush == Flush::None || (flush == Flush::InOrder ? order_fd(fd) : sync_fd(fd)));
    return ::close(fd) == 0 && ok ? NewFile::Written : NewFile::Failed;
}

[[nodiscard]] bool replace_file(const std::filesystem::path& from,
                                const std::filesystem::path& to,
                                bool sync)
{
    // POSIX rename() replaces the target atomically.
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec) {
        return false;
    }
    if (sync) {
        (void)sync_folder(to.parent_path());  // the file is in place either way
    }
    return true;
}

/// Whether ``a`` and ``b`` name one file.
[[nodiscard]] bool same_file(const std::filesystem::path& a, const std::filesystem::path& b)
{
    struct stat sa {};
    struct stat sb {};
    return ::stat(a.c_str(), &sa) == 0 && ::stat(b.c_str(), &sb) == 0
           && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

[[nodiscard]] NewFile place_file(const std::filesystem::path& from,
                                 const std::filesystem::path& to,
                                 detail::Placement how)
{
    using detail::Placement;
#if defined(__linux__) || defined(__APPLE__)
    if (how == Placement::Best) {
#if defined(__APPLE__)
        const int renamed = ::renamex_np(from.c_str(), to.c_str(), RENAME_EXCL);
#else
        const int renamed = ::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE);
#endif
        if (renamed == 0) {
            return NewFile::Written;
        }
        if (errno == EEXIST) {
            return NewFile::There;
        }
        if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP) {
            return NewFile::Failed;
        }
    }
    // A filesystem whose rename cannot refuse (NFS, some on macOS) has hard
    // links.
#endif
    if (how != Placement::LookThenRename) {
        if (::link(from.c_str(), to.c_str()) == 0) {
            ::unlink(from.c_str());
            return NewFile::Written;
        }
        if (errno == EEXIST) {
            // NFSv3 sends a request again when its answer is slow, and the
            // second finds the link the first made.
            if (same_file(from, to)) {
                ::unlink(from.c_str());
                return NewFile::Written;
            }
            return NewFile::There;
        }
        if (errno != EPERM && errno != ENOTSUP && errno != EOPNOTSUPP && errno != ENOSYS) {
            return NewFile::Failed;
        }
    }
    // No hard links here either: looked for, then renamed to.
    std::error_code ec;
    if (std::filesystem::exists(to, ec)) {
        return NewFile::There;
    }
    std::filesystem::rename(from, to, ec);
    return ec ? NewFile::Failed : NewFile::Written;
}

[[nodiscard]] bool remove_regular_file(const std::filesystem::path& path)
{
    // An open file goes as any other: what has it open keeps reading it.
    std::error_code ec;
    std::filesystem::remove(path, ec);
    return !ec;
}

#endif

/// A temp name beside ``path``: ``<path>.<number>-<number>.tmp``, the numbers
/// drawn from the system's random source, so nothing can know a name before it
/// is made. Nullopt when the system has no random source to draw from.
[[nodiscard]] std::optional<std::filesystem::path> temp_name_beside(const std::filesystem::path& path)
{
    auto temp_path = path;
    try {
        static thread_local std::random_device random;
        temp_path += "." + std::to_string(random()) + "-" + std::to_string(random()) + ".tmp";
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return temp_path;
}

/// Write ``contents`` to a temp file made new beside ``path``, and return its
/// name. A name that is taken (by a crash's temp or anything else) is never
/// opened: another is drawn. Nullopt when it cannot be written; nothing of it
/// is left then.
[[nodiscard]] std::optional<std::filesystem::path> write_own_temp(const std::filesystem::path& path,
                                                                  std::string_view contents,
                                                                  Flush flush,
                                                                  FileAccess access)
{
    constexpr int k_tries = 8;
    for (int attempt = 0; attempt < k_tries; ++attempt) {
        auto temp_path = temp_name_beside(path);
        if (!temp_path) {
            return std::nullopt;
        }
        switch (write_contents(*temp_path, contents, flush, access)) {
        case NewFile::Written:
            return temp_path;
        case NewFile::There:
            continue;
        case NewFile::Failed:
            remove_quietly(*temp_path);
            return std::nullopt;
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool write_then_replace(const std::filesystem::path& path,
                                      std::string_view contents,
                                      bool sync,
                                      FileAccess access = FileAccess::Default)
{
    const auto temp_path = write_own_temp(path, contents, sync ? Flush::Full : Flush::None, access);
    if (!temp_path) {
        return false;
    }
    if (!replace_file(*temp_path, path, sync)) {
        remove_quietly(*temp_path);
        return false;
    }
    return true;
}

/// Write ``contents`` to a temp file and put it at ``path`` unless anything is
/// there. The move itself is not flushed (Windows always does).
[[nodiscard]] NewFile write_then_place(const std::filesystem::path& path,
                                       std::string_view contents,
                                       Flush flush,
                                       FileAccess access)
{
    const auto temp_path = write_own_temp(path, contents, flush, access);
    if (!temp_path) {
        return NewFile::Failed;
    }
    const auto placed = place_file(*temp_path, path, detail::Placement::Best);
    remove_quietly(*temp_path);  // gone already, unless it was not placed
    return placed;
}

/// Whether ``name`` is one ``temp_name_beside`` gives.
[[nodiscard]] bool is_temp_name(std::string_view name)
{
    constexpr std::string_view suffix = ".tmp";
    if (!name.ends_with(suffix)) {
        return false;
    }
    name.remove_suffix(suffix.size());
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        return false;
    }
    const auto tag = name.substr(dot + 1);
    const auto dash = tag.find('-');
    return dash != std::string_view::npos && all_digits(tag.substr(0, dash))
           && all_digits(tag.substr(dash + 1));
}

}  // namespace

bool write_file_atomically(const std::filesystem::path& path, std::string_view contents,
                           FileAccess access)
{
    return write_then_replace(path, contents, true, access);
}

bool move_file_durably(const std::filesystem::path& from, const std::filesystem::path& to)
{
    return sync_path(from) && replace_file(from, to, true);
}

bool remove_file(const std::filesystem::path& path)
{
    return remove_regular_file(path);
}

void remove_quietly(const std::filesystem::path& path)
{
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

NewFile write_new_file_atomically(const std::filesystem::path& path, std::string_view contents, FileAccess access)
{
    const auto placed = write_then_place(path, contents, Flush::Full, access);
    if (placed == NewFile::Written) {
        (void)flush_folder(path.parent_path());  // the file is in place either way
    }
    return placed;
}

NewFile write_one_of_many_files(const std::filesystem::path& path, std::string_view contents)
{
    return write_then_place(path, contents, Flush::InOrder, FileAccess::Default);
}

std::vector<NewFile> write_new_files_atomically(std::span<const NewFileText> files)
{
    std::vector<std::filesystem::path> temps;  // empty: could not be written
    temps.reserve(files.size());
    for (const auto& file : files) {
        temps.push_back(write_own_temp(file.path, file.contents, Flush::None, FileAccess::Default)
                            .value_or(std::filesystem::path()));
        if (!temps.back().empty()) {
            begin_to_write(temps.back());
        }
    }
    std::vector<NewFile> out;
    std::set<std::filesystem::path> folders;
    for (std::size_t i = 0; i < files.size(); ++i) {
        out.push_back(NewFile::Failed);
        if (temps[i].empty()) {
            continue;
        }
        if (sync_path(temps[i], Flush::InOrder)) {
            out.back() = place_file(temps[i], files[i].path, detail::Placement::Best);
        }
        remove_quietly(temps[i]);  // gone already, unless it was not placed
        if (out.back() == NewFile::Written) {
            folders.insert(files[i].path.parent_path());
        }
    }
    for (const auto& folder : folders) {
        (void)flush_folder(folder);  // the files are in place either way
    }
    return out;
}

bool flush_folder([[maybe_unused]] const std::filesystem::path& dir)
{
#if defined(_WIN32)
    return true;  // each move has been flushed by itself (see ``place_file``)
#else
    return sync_folder(dir);
#endif
}

bool write_cache_file(const std::filesystem::path& path, std::string_view contents)
{
    return write_then_replace(path, contents, false);
}

NewFile detail::write_fresh_file(const std::filesystem::path& path, std::string_view contents)
{
    return write_contents(path, contents, Flush::None, FileAccess::Default);
}

NewFile detail::place_new_file(const std::filesystem::path& from,
                               const std::filesystem::path& to,
                               Placement how)
{
    const auto placed = place_file(from, to, how);
    if (placed == NewFile::Written) {
        (void)flush_folder(to.parent_path());  // the file is in place either way
    }
    return placed;
}

void remove_old_temps(const std::filesystem::path& dir, std::chrono::seconds age, Sweep where)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) {
        return;
    }
    const auto before = fs::file_time_type::clock::now() - age;
    std::vector<fs::path> found;
    const auto look = [&](const fs::directory_entry& entry) {
        std::error_code entry_ec;
        if (!is_temp_name(entry.path().filename().string()) || !entry.is_regular_file(entry_ec)) {
            return;
        }
        const auto written = entry.last_write_time(entry_ec);
        if (!entry_ec && written < before) {
            found.push_back(entry.path());
        }
    };
    if (where == Sweep::Tree) {
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::end(it);
             it.increment(ec)) {
            look(*it);
        }
    } else {
        for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::end(it); it.increment(ec)) {
            look(*it);
        }
    }
    for (const auto& path : found) {
        fs::remove(path, ec);
    }
}

NewFile move_new_file_durably(const std::filesystem::path& from, const std::filesystem::path& to)
{
    return sync_path(from) ? detail::place_new_file(from, to) : NewFile::Failed;
}

}  // namespace seventhslide::util
