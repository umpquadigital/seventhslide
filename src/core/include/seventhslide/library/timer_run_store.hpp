#pragma once

// How far this computer's timers have got, for each library, so a timer
// running when SeventhSlide or the computer went down is still right when it
// is back.
//
// A run is this computer's, not the library's: it lives beside the console's
// setup and the Audio Mixer's levels in the app data dir, and is never synced.
// It is written when a run changes (its timer started, paused, reset, deleted
// or made to count another way, or the computer's clock set), never as it
// counts: a running timer is kept as when it was last worked, and the rest is
// the clock's.
//
// Not thread-safe: one thread at a time uses a store.
//
// The file is a ``JsonStoreFile``: one there that cannot be read or is damaged
// reads as nothing kept, and every change is refused (false) rather than
// written over it.
//
// Seam: plain C++20 + std::filesystem + nlohmann/json (no Qt).

#include "seventhslide/library/store_file.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::library {

/// ``timers.json`` inside the app data dir.
inline constexpr std::string_view k_timer_runs_filename = "timers.json";

/// One timer's run, as it was when last worked.
struct TimerRun {
    bool running = false;
    /// Its timer counted up (``model::TimerKind::Elapsed``), not down.
    bool counts_up = false;
    /// When it was last worked, in milliseconds since the epoch (UTC).
    std::int64_t at_ms = 0;
    /// What it had counted by then.
    std::int64_t elapsed_ms = 0;

    [[nodiscard]] bool operator==(const TimerRun&) const noexcept = default;
};

/// Each timer's run, by the timer's uid. One never started has none.
using TimerRuns = std::map<std::string, TimerRun, std::less<>>;

class TimerRunStore {
public:
    explicit TimerRunStore(const std::filesystem::path& data_dir);

    [[nodiscard]] std::filesystem::path file() const;
    [[nodiscard]] const JsonStoreFile& store_file() const noexcept { return file_; }

    /// ``library_id``'s runs here. A missing, unreadable or damaged file reads
    /// as none, and a run that makes no sense is left out.
    [[nodiscard]] TimerRuns load(std::string_view library_id) const;
    /// Replace ``library_id``'s runs. Other libraries keep theirs. False on
    /// I/O failure, and while the file is refused.
    bool save(std::string_view library_id, const TimerRuns& runs) const;
    /// Forget a library removed from the registry, so a later library given the
    /// same id starts clean. False as ``save``.
    bool remove_library(std::string_view library_id) const;

private:
    /// The file's ``libraries``: library id -> timer uid -> run; none when the
    /// file is refused.
    [[nodiscard]] std::optional<nlohmann::json> read() const;
    [[nodiscard]] bool write(nlohmann::json libraries) const;

    JsonStoreFile file_;
};

}  // namespace seventhslide::library
