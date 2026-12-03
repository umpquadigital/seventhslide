#pragma once

// One running copy of SeventhSlide has a data folder (main.cpp takes the
// folder's lock, util::FileLock): what a second one does while the first has
// it. It waits, says so after a moment in a window of its own
// (AlreadyRunning.qml), and goes on by itself once the first has gone.
//
// A copy opened anyway runs beside the other with sync off
// (``opened_beside_another``, OpenLibrary::beside_another): it never becomes
// an ordinary run, even once the lock is free.

#include <seventhslide/util/file_lock.hpp>

#include <QObject>
#include <QString>

#include <chrono>
#include <functional>

namespace seventhslide::app {

/// One try at the data folder's lock.
using TakeLock = std::function<util::FileLock::Got()>;

enum class OtherCopy {
    /// Still there, and this one goes: its window was closed, or the app was
    /// told to quit.
    Leave,
    /// Gone, and this one has the lock.
    Gone,
    /// Still there, and this one is to open all the same.
    OpenAnyway,
};

/// Wait for the copy that has the lock, trying ``take`` every ``retry``, with
/// nothing shown until ``quiet`` has passed. Only a try that takes the lock
/// ends it: one that fails says nothing of a copy known to be there. Runs an
/// event loop of its own.
[[nodiscard]] OtherCopy wait_for_other_copy(const TakeLock& take,
                                            std::chrono::milliseconds quiet = std::chrono::seconds(5),
                                            std::chrono::milliseconds retry = std::chrono::milliseconds(250));

/// For a copy opened anyway: take the lock once the other copy lets go, so a
/// third finds this one. Nothing else here changes with it. It tries until
/// ``parent`` goes.
void keep_taking(TakeLock take, QObject* parent, std::chrono::milliseconds every = std::chrono::seconds(5));

/// For the operator: what a copy opened anyway does not do, and what to do.
[[nodiscard]] QString opened_beside_another();

}  // namespace seventhslide::app
