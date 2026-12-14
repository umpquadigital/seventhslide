#pragma once

// How far a library joined here has come, for the bar: the bytes of it here
// over the size the computers it comes from say it is
// (``link::Link::library_size``), both as far as joining goes
// (``link::LibrarySync::Report::size``): the newest snapshot's parts, and the
// media files. Change files and the member list, small beside those, are left
// out on both ends.
//
// Seam: the sync store, std::filesystem.

#include <seventhslide/sync/sync_store.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>

namespace seventhslide::app {

/// The bytes of a library being joined here: the snapshot parts in ``store``,
/// and the media files in ``media``, each still coming as far as it has come.
/// Reads the disk: not for the window's thread.
[[nodiscard]] std::int64_t joining_bytes_here(sync::SyncStore& store, const std::filesystem::path& media);

/// How far a join has come, 0 to 1: ``here`` bytes of ``size``, less the
/// ``not_coming`` bytes of files no connected computer has, which will not
/// come. None while how much is to come is not known: no size said, or none
/// left once those are taken off. At most 1: the two ends measure alike, but
/// not to the byte (here, an older snapshot's parts not let go of yet, or a
/// file left half come).
[[nodiscard]] std::optional<double> join_progress(std::int64_t here, std::int64_t size, std::int64_t not_coming);

}  // namespace seventhslide::app
