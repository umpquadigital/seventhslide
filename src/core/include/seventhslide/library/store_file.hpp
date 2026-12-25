#pragma once

// A file this computer keeps for itself in the app data dir (the library
// list, the destinations, its sync key, its settings), read and written so
// that what is there is never lost.
//
// A file that is not there is a first run: it reads as nothing kept, and the
// first write makes it. A file that is there but cannot be read (its
// permissions, a folder in its place), or does not hold what the file holds
// (it is damaged), also reads as nothing kept, but is never written over:
// every write is refused until a later read finds it put right or moved aside.
// The operator is told of it once (``take_problem_to_tell``). Every write is
// whole (a temp file renamed over it) and the computer user's alone.
//
// ``StoreFile`` reads bytes, for a file whose own reader says whether they are
// damaged (``found_damaged``); ``JsonStoreFile`` holds one JSON object.
//
// Not thread-safe: each owner reads and writes it from one thread.
//
// Seam: plain C++20 + std::filesystem + nlohmann/json (no Qt).

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::library {

/// What a read of a ``StoreFile`` found.
struct StoreFileRead {
    enum class State {
        /// Not there: nothing kept yet.
        Missing,
        /// There, but not readable (its permissions, not a file).
        Unreadable,
        /// Read, but not what the file holds.
        Damaged,
        /// Read.
        Read,
    };

    State state = State::Missing;
    /// ``read``: the file's bytes, as found (``Read``, ``Damaged``).
    std::string bytes;
    /// ``JsonStoreFile``: the file's object when ``Read``; an empty object
    /// otherwise.
    nlohmann::json doc = nlohmann::json::object();
    /// Why it is ``Unreadable`` or ``Damaged``, in the file system's or the
    /// reader's words: for the log, not the operator.
    std::string error;

    /// Missing or read: nothing in the way of a write.
    [[nodiscard]] bool usable() const noexcept
    {
        return state == State::Missing || state == State::Read;
    }
};

/// For the operator, in this computer's app or on a server: ``what`` ("The file
/// that keeps this computer's sync key"), ``file``, which ``got`` could not use,
/// is refused, and what to do. ``moved_aside`` says what moving a damaged one
/// aside costs; ``found`` is what is wrong with it, where its owner can say.
[[nodiscard]] std::string store_file_refusal(std::string_view what,
                                             const std::filesystem::path& file,
                                             const StoreFileRead& got,
                                             std::string_view moved_aside,
                                             std::string_view found = {});
/// The same of one whose ``version`` is newer than this build reads.
[[nodiscard]] std::string store_file_refusal(std::string_view what,
                                             const std::filesystem::path& file,
                                             const nlohmann::json& version);

class StoreFile {
public:
    explicit StoreFile(std::filesystem::path file);

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return file_; }

    /// Read the file: ``Missing``, ``Unreadable`` or ``Read`` with its bytes.
    /// What it found, but for the bytes, is kept until the next read:
    /// ``write`` and ``refusing`` follow it.
    [[nodiscard]] StoreFileRead read() const;
    /// The bytes the last read found are not what the file holds: it is
    /// ``Damaged``, for ``why`` (for the log), until a later read.
    void found_damaged(std::string why) const;

    /// Write ``contents`` in place of the file, whole, readable by this
    /// computer's user alone, making its folder first. Refused (false, nothing
    /// touched) unless the last read found the file missing or read: never
    /// over a file not yet read, nor one found unreadable or damaged, nor one
    /// found missing that another program has made since. False on I/O failure
    /// too.
    [[nodiscard]] bool write(std::string_view contents) const;

    /// Whether the last read found the file unreadable or damaged, so every
    /// write is refused.
    [[nodiscard]] bool refusing() const noexcept;

    /// Whether the file has been read.
    [[nodiscard]] bool has_read() const noexcept { return last_.has_value(); }

    /// What is wrong with the file, for telling the operator once: what the
    /// last read found when that was unreadable or damaged, the first time
    /// it is asked for; nothing after that, nor while the file is fine or not
    /// yet read. Once a read finds the file fine, a problem found later is
    /// told again. Its bytes are not in it.
    [[nodiscard]] std::optional<StoreFileRead> take_problem_to_tell() const;

private:
    std::filesystem::path file_;
    /// What the last read found, but for its bytes; none before the first.
    mutable std::optional<StoreFileRead> last_;
    /// Whether ``take_problem_to_tell`` gave out the problem found since the
    /// file was last found fine.
    mutable bool told_ = false;
    /// ``told_`` as it was before the last read, for ``found_damaged``.
    mutable bool told_before_read_ = false;
};

/// A ``StoreFile`` holding one JSON object.
class JsonStoreFile {
public:
    explicit JsonStoreFile(std::filesystem::path file);

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return file_.path(); }

    /// ``StoreFile::read``, its bytes taken as JSON: ``Read`` with ``doc``
    /// the object, or ``Damaged`` when they are not a JSON object.
    [[nodiscard]] StoreFileRead read() const;
    /// The object the last read found is not what the file holds (a field
    /// of the wrong kind, a version this build does not read): ``Damaged``,
    /// as ``StoreFile::found_damaged``.
    void found_damaged(std::string why) const { file_.found_damaged(std::move(why)); }
    /// ``doc``, indented, by ``StoreFile::write``.
    [[nodiscard]] bool write(const nlohmann::json& doc) const;

    [[nodiscard]] bool refusing() const noexcept { return file_.refusing(); }
    /// ``StoreFile::take_problem_to_tell``; a file not yet read is read
    /// first.
    [[nodiscard]] std::optional<StoreFileRead> take_problem_to_tell() const;

private:
    StoreFile file_;
};

}  // namespace seventhslide::library
