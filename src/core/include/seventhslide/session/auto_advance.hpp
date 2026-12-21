#pragma once

// Per-stack auto-advance config. Seam: plain C++20.
//
// A stack's Auto steps through the item it shows, and stops at its end or
// starts it again; going on to other rows is a section's
// (``SectionPlay``). Living here lets the web remote both read and drive
// it, and keeps one stack's timer settings alive across a focus change.

#include <string>
#include <string_view>

namespace seventhslide::session {

/// One stack's timer settings. A stack with no entry reports these defaults.
struct AutoAdvanceState {
    /// Timer is running. Cleared by Session when the stack runs out of content.
    bool enabled = false;
    /// Tick period. Mirrors the operator UI's whole-second control.
    int interval_ms = 5000;
    /// At the end of the item, start it again instead of stopping.
    bool loop = false;

    [[nodiscard]] bool operator==(const AutoAdvanceState&) const noexcept = default;
};

/// Outcome of one ``Session::tick_auto_advance`` step.
struct AdvanceTick {
    /// Live content moved: a line or an image of the item.
    bool did_advance = false;
    /// Nothing left to advance to; the stack has been switched off.
    bool exhausted = false;

    [[nodiscard]] bool operator==(const AdvanceTick&) const noexcept = default;
};

} // namespace seventhslide::session
