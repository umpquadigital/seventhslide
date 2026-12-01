#pragma once

// Where Windows looks for a library the process loads by name.
//
// Plain C++20 (no Qt).

namespace seventhslide::platform {

/// Take the current folder out of the folders Windows searches for a
/// library loaded by name, for the rest of the process. The current folder
/// may be any folder (one a shortcut starts in, Downloads), and a library
/// planted there would run inside the app. Call first thing in ``main``.
/// Nothing elsewhere: Linux's and macOS's loaders search it only for a name
/// the app never loads.
void keep_current_folder_out_of_library_search() noexcept;

}  // namespace seventhslide::platform
