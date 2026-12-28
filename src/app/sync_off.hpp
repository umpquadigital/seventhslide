#pragma once

// What holds for a synced library sync does not keep here: every one while
// sync is off (main() made no SyncController), and one the controller could
// not hold (``link::SyncNode::not_held``). It is still the others' library, so
// it takes no shipped fonts or Bibles; one this computer only views opens
// read-only, and one still arriving is not opened.
//
// What it goes by are marks in the library's sync folder, which no other
// computer reads and which go with the folder when the library stops syncing
// (``SyncController`` keeps them): its member list may be what cannot be read,
// and the files that say who this computer is on it. A library without the
// viewing mark is not locked: an editor is never locked out because a file
// cannot be read.
//
// Seam: the session facade, std::filesystem.

#include <QString>

#include <exception>
#include <filesystem>
#include <string>

namespace seventhslide::app {

class SessionFacade;

/// The mark of a library joined here that has not all arrived: it is not
/// opened until it has (``SyncController::why_not_open``), after a restart
/// too.
[[nodiscard]] std::filesystem::path arriving_mark(const std::filesystem::path& root);
/// The mark of a library this computer only views, by its member list as last
/// read: made when the list makes it a viewer, and removed when it makes it an
/// editor or takes it off.
[[nodiscard]] std::filesystem::path viewing_mark(const std::filesystem::path& root);
/// The mark of a library an earlier version shared that the window has said so
/// of (``SyncController::told``).
[[nodiscard]] std::filesystem::path told_mark(const std::filesystem::path& root);
/// The mark of a library an earlier version shared that was joined again here:
/// the id of the library that came of it (``mark_says``).
[[nodiscard]] std::filesystem::path joined_again_mark(const std::filesystem::path& root);
/// Make ``mark``, saying ``what`` to whoever looks, or remove it (empty). Whether
/// it is as asked.
bool set_mark(const std::filesystem::path& mark, const char* what);
[[nodiscard]] bool has_mark(const std::filesystem::path& mark);
/// The first word of ``mark``; empty when it is not there.
[[nodiscard]] std::string mark_says(const std::filesystem::path& mark);
/// Whether library ``root`` syncs, or did with a sync folder still there, as
/// far as can be told.
[[nodiscard]] bool has_sync_folder(const std::filesystem::path& root);

/// Sync could not start, for ``why``: the window is told once and on the Sync
/// page (``SessionFacade::syncOff``), and the libraries open as they may
/// without it. Before the first library opens, with the libraries listed.
/// Returns what the operator is told.
QString sync_is_off(SessionFacade& facade, const std::exception& why);

}  // namespace seventhslide::app
