#pragma once

// The Bibles SeventhSlide ships, which a library takes a copy of once
// (BibleLibraryController::take_shipped_bibles), as it does the shipped fonts;
// and a Bible the operator imports. Both are written off the window's
// thread, through a connection of the worker's own.

#include <seventhslide/parse/bible.hpp>

#include <QString>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::db {
class Transaction;
}

namespace seventhslide::app {

/// Where the program has them (third_party/bibles): an OSIS file each, named
/// for the abbreviation a library gives it ("KJV.xml"). Only the program itself
/// has them, not the library its tests link, so a test's library takes none.
inline constexpr auto k_shipped_bibles_dir = ":/bundled_bibles";

struct ShippedBible {
    std::string abbreviation;
    parse::ParsedBible bible;
};

/// The abbreviations of the Bibles in ``dir``, by name.
[[nodiscard]] std::vector<std::string> shipped_bible_abbreviations(const QString& dir);

/// Read the Bibles in ``dir``, by name. One that does not read, or has no verse,
/// is left out with a warning. From any thread.
[[nodiscard]] std::vector<ShippedBible> read_shipped_bibles(const QString& dir);

/// One worker's write of Bibles into a library (the shipped Bibles' copy,
/// or a Bible imported), as the window's thread and the worker share it. The
/// window's thread stops it once the library may no longer take them
/// (closed; view only here; for the shipped Bibles, joined here); the worker
/// commits nothing after that, and soon lets go of the library.
class BibleWrite {
public:
    /// No commit begins once this returns, and one under way has finished.
    /// From any thread, the worker's included.
    void close();
    /// ``close``, then wait until the worker has closed its connection to the
    /// library. It asks every thousand verses, and every tenth of a second
    /// while another writer holds the library; what it cannot stop part way
    /// (a commit, a checkpoint) takes a moment. Not from the worker.
    void stop();
    /// Closed: by ``close``, or as the worker lets go.
    [[nodiscard]] bool closed() const noexcept { return closed_.load(); }
    /// The worker has the library open, to write the Bibles or wait to.
    [[nodiscard]] bool holding() const;

    // --- The worker's side ---

    /// Whether the worker may open its connection: no once closed. It then
    /// holds it until ``let_go``.
    [[nodiscard]] bool hold();
    /// The worker is done and its connection closed, so the write is closed too.
    void let_go();
    /// Commit ``tx`` unless closed: whether it did. Otherwise ``tx`` rolls
    /// back when it goes.
    [[nodiscard]] bool commit(db::Transaction& tx);

private:
    mutable std::mutex mutex_;
    std::condition_variable let_go_;
    std::atomic<bool> closed_{false};
    bool holding_ = false;
};

/// Copy ``bibles`` into the library at ``database`` through a connection of
/// this thread's own, one Bible to a transaction, unless the library has
/// had its copy (a sync may bring the note at any time). One the library has
/// a Bible of that name for keeps its own. The note goes with the last
/// Bible, so the library is noted as having them only once all are in.
/// ``took_one`` follows each Bible committed. Each commit goes through
/// ``take``: once it is closed, nothing more is written. Closes ``take`` when
/// done. Whether every Bible was taken, or the library had them already;
/// a failure is logged, and the Bibles taken before it stay.
bool take_shipped_bibles_into(const std::filesystem::path& database,
                              const std::vector<ShippedBible>& bibles,
                              BibleWrite& take,
                              const std::function<void()>& took_one = {});

/// Write ``bible`` into the library at ``database`` through a connection of
/// this thread's own, in one transaction that goes through ``take``. Closes
/// ``take`` when done. Its id; none when ``take`` was closed before it was
/// in. Throws what the write throws, having added nothing.
[[nodiscard]] std::optional<std::int64_t> import_bible_into(const std::filesystem::path& database,
                                                            const parse::ParsedBible& bible,
                                                            BibleWrite& take);

}  // namespace seventhslide::app
