#pragma once

// Which connection each media file is asked of (``plan_media``): worked out
// from the connections there are, how good a way each is (``routes.hpp``) and
// the fetch table, changing nothing. The link carries it out over all its
// connections and libraries at once (``Link::share_media``).
//
// A file is a connection's for a stretch (``k_media_stretch``). After it, the
// same rule may give the file to one clearly better: the one fetching it lets
// go of it, as it would for any other reason, and the other goes on from the
// pieces here.
//
// Seam: plain C++20.

#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/link/fetch_table.hpp"
#include "seventhslide/link/routes.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::link {

/// The most media files one connection asks for at once, and of those how many
/// large ones (``k_large_media`` and over): the other connections share the
/// work, and a faster one takes more of it. Enough that small files are not
/// asked for a round trip at a time, and that they go on coming beside a video.
inline constexpr std::size_t k_media_at_once = 16;
inline constexpr std::size_t k_large_at_once = 2;
inline constexpr std::int64_t k_large_media = 16 * 1024 * 1024;

/// How long a file asked of a connection is that connection's, whatever others
/// there are: as long as it takes to have a measure of it (``Throughput``).
inline constexpr std::chrono::seconds k_media_stretch{
    static_cast<std::chrono::seconds::rep>(Throughput::k_measured_seconds)};
/// The most of a file that came and is not written yet that may be thrown away
/// by letting go of it, in seconds of what its connection brings. A slow
/// connection ends its piece first, so each file it fetches gets on.
inline constexpr double k_media_lost_seconds = 2;

/// A connection media may be asked of now.
struct MediaSource {
    FetchTable::Owner by = nullptr;
    /// The libraries whose media it may be asked for.
    std::set<std::string> libraries;
    Route route;
    /// The files on their way over it, of any library; how many of them are
    /// large, and the bytes of them still to come.
    std::size_t files = 0;
    std::size_t large = 0;
    std::int64_t left = 0;
};

/// Files missing here, in the order to ask for them.
struct MediaWanted {
    std::string library;
    std::vector<db::MediaDigest> files;
    /// The one connection they are to come over; null for any.
    FetchTable::Owner only = nullptr;
};

/// A file on its way that any connection may fetch.
struct MediaOnWay {
    std::string library;
    db::MediaDigest file;
    /// The bytes of it that came and are not written yet.
    std::int64_t unwritten = 0;
};

/// What ``plan_media`` is worked out from.
struct MediaPlanAsk {
    const FetchTable& table;
    /// The parts being worked on (``PeerShared::parts_at_work``), by library and
    /// path: those files are fetched by no one meanwhile.
    const std::set<std::pair<std::string, std::string>>& at_work;
    std::vector<MediaSource> sources;
    /// In the order to ask for them.
    std::vector<MediaWanted> wanted;
    std::vector<MediaOnWay> on_way;
    FetchTable::Time now;
};

/// ``file`` of ``library`` is to be asked of ``of``, once ``from``, which is
/// fetching it, has let go of it; null when no one is.
struct MediaAsk {
    FetchTable::Owner of = nullptr;
    std::string library;
    db::MediaDigest file;
    FetchTable::Owner from = nullptr;
};

/// Whether media is to go over ``a`` and not ``b`` while ``a`` has room: ``a`` is
/// clearly the better way, or was never measured and has nothing to fetch,
/// where ``b`` was measured and is not clearly better. Never true in a circle, so
/// of any connections there is one no other goes before.
[[nodiscard]] bool goes_before(const MediaSource& a, const MediaSource& b);

/// Which file to ask of which connection now. Each wanted file no one is
/// fetching goes, in turn, to one that has room for it and may have it
/// (``FetchTable::blocked``): one no other such ``goes_before``, and of these the
/// one with the fewest files on their way, the first of ``sources`` among
/// equals. Then each file on its way goes to one that ``goes_before`` the one
/// fetching it, chosen the same way, once its stretch there is over, if the
/// files there take another stretch and little enough is lost.
[[nodiscard]] std::vector<MediaAsk> plan_media(MediaPlanAsk ask);

}  // namespace seventhslide::link
