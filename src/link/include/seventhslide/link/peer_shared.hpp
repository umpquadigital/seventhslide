#pragma once

// What a link's connections (``Peer``) share, and the sizes things go over
// a connection in.
//
// Seam: Qt Core (QThreadPool).

#include "seventhslide/link/fetch_table.hpp"
#include "seventhslide/link/routes.hpp"

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <QHostAddress>
#include <QObject>
#include <QThreadPool>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace seventhslide::link {

struct Joining;
class Peer;

/// Media goes in frames of this size, between other messages: a part of a
/// piece (``sync::k_media_piece_bytes``), which it divides.
inline constexpr std::int64_t k_media_piece = 256 * 1024;
/// The most parts of a snapshot one connection asks for at once: from the one
/// that sent its index.
inline constexpr std::size_t k_parts_at_once = 4;
/// How long a connection whose other end speaks another protocol stays open
/// after its hello, for an ``update_now`` that may follow it
/// (``PeerShared::opening_grace_ms``); and how long one closing has to finish
/// sending what it said last (``~Peer``).
inline constexpr int k_opening_grace_ms = 2000;
/// The most parts a snapshot's index may name: 16 GiB of records in parts of
/// about 4 MiB (``sync::k_snapshot_part_bytes``). Ten Bibles and 2,000 songs
/// make some 13, and a hundred Bibles some 250. An index naming more is
/// refused: what waits here for its parts stays small.
inline constexpr std::size_t k_most_parts = 4096;

/// What a link's peers share: which connection fetches what, the threads
/// files are read through on, and how often a quiet connection is asked
/// whether it is still there.
struct PeerShared {
    /// What is fetched of each library, from which connection and how far it
    /// has got, what each connection said of it, and what could not be kept
    /// here.
    FetchTable fetches;
    /// Media files are worked out in pieces here, to be sent, and put in
    /// place once arrived, a file at a time: a disk read through is the
    /// cost.
    QThreadPool checks;
    /// The pieces of media arriving are checked and written here, a piece at
    /// a time: never behind a read through.
    QThreadPool pieces;
    /// Change files and snapshots' indexes are checked here, and parts read,
    /// checked and written, a file at a time: never behind a video's check,
    /// and never two large files in memory at once. The files checked are
    /// written on their library's worker (``LibraryStore::put``).
    QThreadPool files;
    /// Member list entries, shared log entries and locked admin keys asked
    /// for are read here, to be sent: small, and never behind a large file.
    QThreadPool entries;
    /// Asked after this long without a word sent.
    int ping_ms = 30000;
    /// Closed after this long without a word heard.
    int silent_ms = 120000;
    /// Closed after this long without having said hello: a connection that
    /// never says who it is holds nothing open for long.
    int hello_ms = 15000;
    /// A change file is kept from the store for the media it names this long
    /// at most, then stored without what has not come: that is fetched as
    /// any missing file is. Edits made after a big file, and every
    /// later edit of a computer switched off mid-upload, are not held behind
    /// it; pictures and songs, which come in moments, are never seen missing.
    int hold_for_media_ms = 60000;
    /// A connection that has things asked of it and sends nothing about any
    /// library for this long is taken not to have them: everything asked of
    /// it is let go of, as if it had said it has not got it, for another
    /// connection to fetch, and nothing more is asked of it until it next
    /// says what it has (``Peer::let_go_of_unanswered``). A part of 16 MiB
    /// comes in pieces of 1 MiB, so it is one piece in two minutes, about 70
    /// kbit/s. What this computer could not keep (``not_kept``) is tried again
    /// ``try_again_ms`` after, and from then on after as long as this.
    int unanswered_ms = 120000;
    int try_again_ms = 3000;
    /// A library taken back from a computer no longer on its list
    /// (``Peer::keep_sharing``) passes it its member list entries this long
    /// at most, for it to learn it is off the list; then a connection left
    /// sharing nothing closes, whatever the other end says or does not.
    int taken_back_ms = 60000;
    /// Closed after this long, come from elsewhere, without TLS finished: all a
    /// real computer needs for that is a moment, and it holds a place meanwhile
    /// (``k_max_unadmitted``).
    int handshake_ms = 5000;
    /// How long one that speaks another protocol stays open after its hello
    /// (``k_opening_grace_ms``; tests shorten it).
    int opening_grace_ms = k_opening_grace_ms;
    /// The libraries this computer joins through the computer with this key
    /// (``Reach``): a connection that computer makes offers them in its hello,
    /// as one this computer makes does. Empty for none.
    std::function<std::vector<Joining>(const crypto::PublicKey&)> joining_with;
    /// This computer has paused syncing: nothing but the shared log and
    /// a signage machine's editions moves over any connection
    /// (``Link::set_paused``).
    bool paused = false;
    /// What goes out of media to computers not on this network, over every
    /// connection: held to the upload speed cap (``Link::set_upload_cap``).
    UploadCap upload;
    /// Whether ``peer``'s computer is on this network: heard there, at the
    /// address it is connected at (``Reach``). Without it, none is.
    std::function<bool(const Peer& peer)> close_by;
    /// Ask the computers connected to tell the others of each library where
    /// this one is, and this one where they are (``Link::set_share_address``).
    bool share_address = true;
    /// The port this computer takes connections on, said when it asks; 0 while
    /// it takes none, and asks nothing.
    std::uint16_t listening_port = 0;
    /// Whether an address is one of a place's own networks, never passed on to
    /// another (``is_local_address`` unless given: tests treat loopback as
    /// far).
    std::function<bool(const QHostAddress&)> is_local;
    /// The parts of media files being worked on off this thread, by library
    /// and path: the connection that began it may have gone since, and a
    /// part has one writer (``MediaIn::free_to_begin``).
    std::set<std::pair<std::string, std::string>> parts_at_work;
    /// The parts written in this run alone, every piece checked as it came,
    /// by library and path: how much of each. Another connection going on from
    /// one need not read it through, as it must a part from before.
    std::map<std::pair<std::string, std::string>, std::int64_t> parts_written;
    /// A part of ``library`` was let go of with no connection on it now:
    /// another may begin on it.
    std::function<void(const std::string& library)> part_free;
    /// Something went into the store of ``library`` for a connection gone
    /// since (what it held, stored as it closed, or what it was writing then)
    /// or no longer sharing it: as ``Peer::stored``.
    std::function<void(const std::string& library)> stored;
    /// A shared log entry of ``library`` went into its store, so: as
    /// ``Peer::logged``.
    std::function<void(const std::string& library)> logged;
    /// Part ``sha256`` of a snapshot of ``library`` was written to the store
    /// by connection ``by`` (null once it is gone): no other needs it.
    std::function<void(const Peer* by, const std::string& library, const std::string& sha256)> part_stored;
    /// How many change files, indexes and parts are being written to the
    /// store, their connection there or gone: the link is busy meanwhile.
    int storing = 0;
    /// The media change files were stored without (held long enough, or as
    /// their connection closed), by library and path: any connection fetches
    /// it until it is here, as it would a file the library says is missing,
    /// without waiting for the library to have taken the file in.
    std::map<std::string, std::map<std::string, db::MediaDigest>> owed_media;
    /// What each computer heard from since this one started waits for of a library
    /// (``Have::waits``), by library and the computer's key fingerprint, connected
    /// still or gone; and who hears that some of it changed.
    std::map<std::string, std::map<std::string, sync::FileCounts>> heard_waits;
    std::function<void(const std::string& library)> waits_heard;
    /// By library, ``sync::Heard::given_twice``.
    std::map<std::string, std::set<std::string>> given_twice;
    /// Told each time something could not be kept here (``not_kept``): of
    /// which library, and why (``Link::troubled``).
    std::function<void(const std::string& library, const std::string& why)> troubled;
    /// ``name`` of ``library`` could not be kept here (``Put::Ours``: a full
    /// disk, a folder it may not write), for ``why``: asked of no connection
    /// until ``try_again_ms`` after, as no store change mends it
    /// (``FetchTable::not_kept``, ``Peer::let_go_of_unanswered``), and told
    /// (``troubled``). Through ``Peer::not_taken``, or for a connection gone
    /// by the time a write ended.
    void not_kept(const std::string& library, const std::string& name, const std::string& why)
    {
        fetches.not_kept(library, name, why, now());
        if (troubled) {
            troubled(library, why);
        }
    }
    /// ``name`` of ``library`` was written here; told when nothing could be before
    /// (``FetchTable::failing``, ``Link::keeps_again``).
    void kept(const std::string& library, const std::string& name)
    {
        if (fetches.kept(library, name) && keeps_again) {
            keeps_again(library);
        }
    }
    std::function<void(const std::string& library)> keeps_again;
    /// Something of ``library`` that was not asked for may be now (``not_kept``
    /// let go of): every connection asks for what is missing.
    std::function<void(const std::string& library)> fetch_again;
    /// The time, by which ``unanswered_ms``, ``hold_for_media_ms`` and
    /// ``not_kept`` are counted, a media file's stretch (``k_media_stretch``)
    /// and how fast media comes: the steady clock unless given (tests move
    /// one on by hand). Read on the main thread only.
    std::function<std::chrono::steady_clock::time_point()> clock;
    [[nodiscard]] std::chrono::steady_clock::time_point now() const
    {
        return clock ? clock() : std::chrono::steady_clock::now();
    }
    /// The bytes free on the disk at ``path``, asked off the window's thread
    /// before a snapshot's parts are fetched; -1 when it cannot be told.
    /// ``std::filesystem::space`` unless given (tests fake a full disk).
    std::function<std::int64_t(const std::filesystem::path& path)> free_space;
    /// While this says so, no connection reads what has come: it waits
    /// unread, as at a computer slow to answer, though what was read before
    /// goes on. None when not given (tests hold one back).
    std::function<bool()> hold_reading;
    /// The version to tell the computer at the other end of ``peer`` to update
    /// to, said right after the hello (``update_now``); none for none, and
    /// when not given.
    std::function<std::optional<std::string>(const Peer& peer)> update_now;
    /// This computer is a signage machine waiting to be paired: it lets in a
    /// pairing connection (``Peer::set_pairing``). None: it lets in none.
    std::function<bool()> pairs;
    /// This computer is a signage machine: what it says of itself to the
    /// members of ``library`` connected (``signage_status``), sealed and
    /// numbered (``SignageStatus``); none for a library it is not one of, and
    /// when not given.
    std::function<std::optional<std::string>(const std::string& library)> signage_status;
    /// The files too large to pass between computers that were logged: by
    /// the computer that sent one (empty for this one), library and name.
    /// Each is asked for again at every sync, and said once. A library let go
    /// of here forgets its own (``Link::remove_library``), and past 1,000 all
    /// are forgotten.
    std::set<std::tuple<std::string, std::string, std::string>> said_too_large;
    /// Whether ``file`` (as ``said_too_large``) is to be logged: not said yet.
    bool said_once(std::tuple<std::string, std::string, std::string> file)
    {
        if (said_too_large.size() >= 1000) {
            said_too_large.clear();
        }
        return said_too_large.insert(std::move(file)).second;
    }
    /// What that work reports back to, whichever connections are left: gone
    /// first, so nothing reports to what is half gone.
    QObject context;
};

}  // namespace seventhslide::link
