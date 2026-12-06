#pragma once

// What the tests of this computer's own files share: a file's bytes as they
// are, and a file made unreadable for the length of a test.

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>

namespace seventhslide::test {

inline void write_file_bytes(const std::filesystem::path& file, const std::string& bytes)
{
    std::ofstream(file, std::ios::binary) << bytes;
}

inline std::string file_bytes(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// ``file``, there, with every permission taken off it until this goes. A
/// POSIX test: on Windows, and for root, whom no permission stops, the file
/// stays readable and ``unreadable`` is false, so the test can skip.
class UnreadableFile {
public:
    explicit UnreadableFile(std::filesystem::path file)
        : file_(std::move(file))
    {
#if !defined(_WIN32)
        std::error_code ec;
        std::filesystem::permissions(file_, std::filesystem::perms::none, ec);
        unreadable_ = !ec && !std::ifstream(file_).is_open();
#endif
    }
    UnreadableFile(const UnreadableFile&) = delete;
    UnreadableFile& operator=(const UnreadableFile&) = delete;
    ~UnreadableFile() { restore(); }

    [[nodiscard]] bool unreadable() const noexcept { return unreadable_; }

    /// Its permissions back (owner read and write), so it can be read and
    /// removed.
    void restore()
    {
        std::error_code ec;
        std::filesystem::permissions(file_,
                                     std::filesystem::perms::owner_read
                                         | std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::add, ec);
    }

private:
    std::filesystem::path file_;
    bool unreadable_ = false;
};

/// ``folder``, there, with every permission taken off it until this goes:
/// it cannot be listed, nor anything in it read. A POSIX test: on Windows,
/// and for root, whom no permission stops, it stays listable and
/// ``unlistable`` is false, so the test can skip.
class UnlistableFolder {
public:
    explicit UnlistableFolder(std::filesystem::path folder)
        : folder_(std::move(folder))
    {
#if !defined(_WIN32)
        std::error_code ec;
        std::filesystem::permissions(folder_, std::filesystem::perms::none, ec);
        if (!ec) {
            std::error_code listed;
            (void)std::filesystem::directory_iterator(folder_, listed);
            unlistable_ = static_cast<bool>(listed);
        }
#endif
    }
    UnlistableFolder(const UnlistableFolder&) = delete;
    UnlistableFolder& operator=(const UnlistableFolder&) = delete;
    ~UnlistableFolder() { restore(); }

    [[nodiscard]] bool unlistable() const noexcept { return unlistable_; }

    /// Its permissions back (all its owner's), so it can be listed, written
    /// in and removed.
    void restore()
    {
        std::error_code ec;
        std::filesystem::permissions(folder_, std::filesystem::perms::owner_all, std::filesystem::perm_options::add,
                                     ec);
    }

private:
    std::filesystem::path folder_;
    bool unlistable_ = false;
};

}  // namespace seventhslide::test
