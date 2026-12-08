#pragma once

// Logging a failure that the remote's event-loop paths catch, so that one
// request, delivery or picture fails instead of the process. Internal to
// src/remote.

#include <QtLogging>

#include <exception>

namespace seventhslide::remote {

/// Log the exception being handled as "``what`` failed", with its message
/// when it has one. Call only from inside a catch handler.
inline void log_failure(const char* what) noexcept
{
    try {
        throw;
    } catch (const std::exception& ex) {
        qWarning("SeventhSlide remote: %s failed: %s", what, ex.what());
    } catch (...) {
        qWarning("SeventhSlide remote: %s failed", what);
    }
}

} // namespace seventhslide::remote
