#pragma once

// What the peer_*.cpp files share: reading a message's fields, the names of
// what is fetched, and the peer's own records of what is on its way. Not part
// of the public API.
// Seam: Qt Network.

#include "seventhslide/link/peer.hpp"

#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/snapshot_file.hpp"

#include <QLoggingCategory>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::link {

// Defined in peer.cpp.
Q_DECLARE_LOGGING_CATEGORY(lc_link)

using nlohmann::json;

/// The most snapshots, and the most admin keys, a ``have`` lists: far more than
/// any library has. The computers it names have no such bound: whoever has a
/// code can make thousands, and refusing it would stop every computer.
inline constexpr std::size_t k_have_most = 4096;
/// The most files a ``wrote`` names: it stays below what is read of a computer that no
/// library is shared with (``k_max_json_frame_unadmitted``), as one just removed may be.
inline constexpr std::size_t k_most_wrote = 200;
/// The most files of a library refused over one connection: each was asked
/// for, and is not again but for what a change of who may write could let
/// in, so a computer that sends more is not worth keeping.
inline constexpr std::size_t k_most_refused = 10000;

[[noreturn]] inline void malformed(const std::string& why)
{
    throw std::runtime_error("The other computer sent something that is not a sync message ("
                             + why + ")");
}

inline std::string text_of(const json& j, const char* name)
{
    const auto it = j.find(name);
    if (it == j.end() || !it->is_string()) {
        malformed(std::string("no ") + name);
    }
    return it->get<std::string>();
}

inline std::int64_t number_of(const json& j, const char* name)
{
    const auto it = j.find(name);
    if (it == j.end() || !it->is_number_integer() || it->get<std::int64_t>() < 0) {
        malformed(std::string("no ") + name);
    }
    return it->get<std::int64_t>();
}

inline std::string part_name_of(const json& j)
{
    auto sha256 = text_of(j, "sha256");
    if (!sync::is_part_name(sha256)) {
        malformed("a snapshot's part named by something not a SHA-256");
    }
    return sha256;
}

inline std::string media_path_of(const json& j)
{
    const auto path = text_of(j, "path");
    if (!db::is_sync_media_path(path)) {
        malformed("a media path that is not one");
    }
    return path;
}

inline const json& list_of(const json& j, const char* name)
{
    static const json k_none = json::array();
    const auto it = j.find(name);
    if (it == j.end()) {
        return k_none;
    }
    if (!it->is_array()) {
        malformed(std::string(name) + " is not a list");
    }
    return *it;
}

/// What a member list was worked out from: the last entries (``Members::ends``), and
/// how many entries it refused, those damaged among them.
using ListSaid = std::pair<std::vector<std::string>, std::size_t>;

inline ListSaid list_said(const sync::Members& list)
{
    return {list.ends, list.refused.size()};
}

/// What the gate lets shared log entries, snapshots and admin keys in by:
/// the computers ``list`` lets write, and its admin key now.
inline std::set<std::string> lets_in(const sync::Members& list)
{
    std::set<std::string> out;
    for (const auto& [machine, member] : list.members) {
        if (list.may_write(machine)) {
            out.insert(machine);
        }
    }
    if (list.admin) {
        out.insert("admin " + list.admin->fingerprint());
    }
    return out;
}

inline std::string item(const char* kind, const std::string& machine, std::int64_t n)
{
    return std::string(kind) + "/" + machine + "/" + std::to_string(n);
}

inline std::string item(const char* kind, const std::string& name)
{
    return std::string(kind) + "/" + name;
}

/// What names change file or index ``n`` of ``machine`` in a fetch.
inline std::string item(StoreFile kind, const std::string& machine, std::int64_t n)
{
    return item(store_file_name(kind), machine, n);
}

/// What names part ``sha256`` in a fetch.
inline std::string part_item(const std::string& sha256)
{
    return item(store_file_name(StoreFile::Part), sha256);
}

/// Whether ``name`` names a part in a fetch.
inline bool is_part_item(const std::string& name)
{
    return name.starts_with(part_item(""));
}

/// The most member list entries one message names: some hundreds of kilobytes.
inline constexpr std::size_t k_most_listed = 10000;

/// The last of ``digests``, entries that one message is to name. There are more only
/// where somebody makes there be, and until the next entry written here has them all under
/// it: whoever is told as many as this asks for the others (``Peer::ask_entries``).
inline std::vector<std::string> last_said(std::vector<std::string> digests)
{
    if (digests.size() > k_most_listed) {
        digests.erase(digests.begin(), digests.end() - k_most_listed);
    }
    return digests;
}

/// What the items of member list entries are named by, before their digest.
inline constexpr const char* k_member = "member";

inline bool is_member(const std::string& name)
{
    return name.starts_with(item(k_member, ""));
}

/// What names the question which member list entries the other end has that are not here
/// (``Peer::ask_entries``), among what is asked for.
inline const std::string k_entries_item = "entries";

/// Whether ``name`` names a member list entry, shared log entry, admin key,
/// change file or snapshot's index in a fetch: what the fetch table follows
/// from asked to stored (``PeerShared::fetches``). Media, parts and an
/// edition's files are each followed by their own.
inline bool is_entry_or_file(const std::string& name)
{
    return is_member(name) || name.starts_with("log/") || name.starts_with("admin_key/")
           || name.starts_with(item(store_file_name(StoreFile::Change), ""))
           || name.starts_with(item(store_file_name(StoreFile::Snapshot), ""));
}

/// Whether a message of ``type`` answers what was asked: an entry (or the names of
/// some), a file, a part (an edition's too) or media, a piece of one, or that it is
/// missing.
/// What the other end asks, offers, or says of itself is no answer
/// (``Peer::let_go_of_unanswered``).
inline bool is_answer(std::string_view type)
{
    static const std::set<std::string, std::less<>> kinds{"entries",
                                                          "member",
                                                          "log",
                                                          "admin_key",
                                                          store_file_name(StoreFile::Change),
                                                          store_file_name(StoreFile::Snapshot),
                                                          store_file_name(StoreFile::Part),
                                                          store_file_name(StoreFile::EditionPart),
                                                          "piece",
                                                          "pieces",
                                                          "media",
                                                          "missing"};
    return kinds.contains(type);
}

/// What names an edition's part in a fetch.
inline std::string edition_part_item(const std::string& sha256)
{
    return item(store_file_name(StoreFile::EditionPart), sha256);
}

/// Whether ``name`` names an edition's part in a fetch.
inline bool is_edition_part_item(const std::string& name)
{
    return name.starts_with(edition_part_item(""));
}

template <class Work>
void Peer::contained(Work&& work)
{
    try {
        std::forward<Work>(work)();
    } catch (const std::exception& ex) {
        fail(QString::fromUtf8(ex.what()));
    }
}

template <class Work>
void Peer::while_open(Work&& work)
{
    if (!closed_ && !failing_) {
        contained(std::forward<Work>(work));
    }
}

/// A change file waiting for the media it declares.
struct Peer::Pending {
    std::string machine;
    std::int64_t number = 0;
    std::shared_ptr<const std::string> text;
    std::set<std::string> needs;
    /// When it was let in, by the link's clock (``PeerShared::now``): stored
    /// without its media a while after.
    std::chrono::steady_clock::time_point held_since;
};

/// A snapshot's index let in, waiting for the parts it names that are not in
/// the store.
struct Peer::Waiting {
    std::string machine;
    std::int64_t files = 0;
    std::shared_ptr<const std::string> text;
    /// What it says of itself.
    std::shared_ptr<const sync::SnapshotLabel> label;
    /// The parts not here yet: their sizes, by SHA-256, as the index says.
    std::map<std::string, std::int64_t> needs;

    [[nodiscard]] std::string name() const { return item(StoreFile::Snapshot, machine, files); }
};

/// A change file or snapshot's index come, to be checked at the gate.
struct Peer::Arrived {
    std::string library;
    bool snapshot = false;
    std::string machine;
    std::int64_t number = 0;
    std::shared_ptr<const std::string> text;

    [[nodiscard]] std::string name() const
    {
        return item(snapshot ? StoreFile::Snapshot : StoreFile::Change, machine, number);
    }
};

/// What the gate said of an arrived file (``check_next``).
struct Peer::FileCheck {
    /// Let in (``Put::Stored``), or not and whose that is: ``Bad`` refused,
    /// ``NotYet`` for now, ``Ours`` no room on the disk for its parts.
    Taken taken;
    /// The list it was checked against (``list_said``), and what that let in
    /// (``lets_in``).
    ListSaid by;
    std::set<std::string> let_in;
    /// The media a change file declares that was not on the disk.
    std::vector<db::MediaDigest> absent;
    /// What a snapshot's index says of itself.
    std::shared_ptr<const sync::SnapshotLabel> label;
    /// The parts it names that are not in the store, and their sizes.
    std::map<std::string, std::int64_t> parts_absent;
};

/// What came of writing a change file or snapshot's index (``store_file``).
struct Peer::StoreOutcome {
    /// Written, there already, or why not (``put``).
    Taken taken;
    /// The parts an index names that the store let go of just before, and their
    /// sizes: it was not written.
    std::map<std::string, std::int64_t> gone;
};

/// What came of checking and writing a part (``part_came``).
struct Peer::PartCheck {
    /// Kept, or why not: ``Bad`` not the part named, ``Ours`` not written.
    Taken taken;
};

/// The bytes announced, which come next: of a media file at ``path``, its
/// pieces' hashes, or a piece of a change file, snapshot's index or part,
/// ``path`` its item.
struct Peer::Incoming {
    enum class Kind { Media, Hashes, StoreFile };
    Kind kind = Kind::Media;
    std::string library;
    std::string path;
    std::int64_t offset = 0;
    /// Of a media piece, its bytes; of a store file, the whole file's.
    std::int64_t size = 0;
    /// A media piece is the file's last.
    bool last = false;
    bool accept = true;
    /// Of a store file, which kind it is and what names it: a change file's
    /// or index's machine, or a part's SHA-256.
    StoreFile file = StoreFile::Change;
    std::string name;
    /// A change file's sequence, or how many files an index's snapshot
    /// holds; none for a part.
    std::int64_t number = 0;
    /// Of an edition's part, the edition's hash.
    std::string edition;
};

}  // namespace seventhslide::link
