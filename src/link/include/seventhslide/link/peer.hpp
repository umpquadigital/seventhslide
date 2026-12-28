#pragma once

// One connection to another SeventhSlide. Both ends are alike: once TLS has
// proved which key is on the other end, each says hello with the libraries it
// offers; for each library both have and may share, each tells what its store
// holds (``have``), asks for what it lacks (``want``), and sends what is asked
// for: member list entries first, then the locked admin key (not to a viewer),
// change files and snapshots (an index and its parts), each checked at the
// ``Gate`` before it is kept, and media between them. A change file is kept
// only once the media it declares is on the disk (or no one has it). A store
// that changes, here or by what arrived, is announced with a fresh ``have``.
//
// A snapshot is kept only once all its parts are. Of each library those are
// fetched that hold a file no snapshot here holds (``sync::of_use``), the newest
// first, one at a time. The index, let in at the gate, waits here while the
// parts it names that are not in the store are asked of the connection that sent
// it, at once (not behind media) and ``k_parts_at_once`` at a time, each checked
// by its size and hash (``Gate::snapshot_part``) and written as it comes. A part
// written through any connection is waited for by none. Each part is kept once
// more just before the index is stored, and one gone meanwhile fetched again. There
// must be room on the disk for the parts first, or the index is refused for
// now. It never waits for media (that follows the join), nor is it stored on
// a timeout or as the connection closes. It is let go of, for another
// connection to fetch with only the parts still missing, when the other end
// says it has not got a part, sends a bad one, or sends nothing for
// ``PeerShared::unanswered_ms`` while things are asked of it; and once what is
// stored here leaves it of no use. A part that is not what its index names is
// blamed on the computer that sent it, as a media piece is; one this computer
// could not write is its own trouble.
//
// Messages are JSON frames (``frames.hpp``): ``hello``, ``offer`` (a library
// synced here once connected), ``have``, ``have_media`` (a media file come
// here since), ``want``, ``want_entries`` and ``entries`` (the names of member list
// entries), ``member``, ``log``, ``admin_key``, ``change``, ``snapshot``,
// ``part``, ``piece``, ``pieces`` and ``media`` (each of the last three
// followed by a bytes frame), ``cancel``, ``missing``, ``coming``, ``introduce``, ``met``,
// ``pause`` and ``ping``. Those about a
// library are handled by a table, by type (``handlers``); one this version
// does not know is let alone. A connection that says nothing is asked
// ``ping`` now and then, and one silent for long is closed: a laptop that
// went to sleep is not taken for connected.
//
// The peer decides what is asked for, of whom, and whether what came is
// kept; two parts of it move the bytes. ``Outbox`` is what goes out: the
// messages, then the change files, snapshots' indexes and their parts asked
// for (in pieces when large), then media, each file's pieces' hashes ahead of its bytes, held to
// what the network takes. ``MediaIn`` is the media coming in, each piece
// checked against its hash before it is written, off this thread, so a part
// on the disk holds only checked pieces: a cut-off transfer goes on from
// where it ends,
// from any computer, and a piece that does not match is blamed on the
// computer that sent it, which is not asked for the file again over that
// connection and is told to stop sending it (``cancel``).
//
// Nothing that reads a file through holds up the window (or the server's
// other connections): a change file, snapshot's index or part that arrives
// is checked at the gate on a thread of the link's (it may be 16 MiB,
// ``sync::k_largest_store_file``), one at a time, in the order they came, and
// written to the store there; only
// whether a change file counts on another's word is asked here, of the list
// as it is by then.
//
// A computer not on a library's list yet offers the library with its own join
// entry (``Joining::entry``), which proves it holds the invite: the entry says
// which computer it adds, and TLS says which computer this is
// (``sync::proved_invite``). The entry gets no other computer in, so it may be
// offered to any computer. A hello tells who this computer is, by name, only
// where it offers a library: anyone can connect.
//
// A connection made because a better way to the computer was found says so in
// its hello (``replaces``): both ends then keep it and close the one there was,
// unless a plain one crosses it just then (``Link::keep_one``).
//
// **The opening** is fixed for good, in every protocol version from 11: the
// ``hello`` says ``app``, the SeventhSlide version ("1.4.0", "1.4.0-beta.2"),
// and one ``update_now`` may follow it, naming a version to update to
// (``PeerShared::update_now``). Each end reads them before it compares
// protocol versions: one that speaks another still closes the connection,
// but only once it knows what the other end runs (``app``), and has read an
// ``update_now`` sent with the hello. TLS proved the other end's key first,
// so what it says is its own. Acting on ``update_now`` is for whoever holds
// the peer (``update_asked``). One may come later too, over a connection let
// in (``send_update_now``).
//
// **A signage machine** (``sync::Role::Signage``) holds nothing of a
// library: over a connection where either end is one, only the member list
// moves, every entry of it, either way (``list_only``). Its other files
// (the locked admin key, change files, snapshots, the shared log, media) are
// never said to be had, asked for or sent. Two signage machines never
// connect. A signage machine tells the other end, a computer of its library
// on any network, its status there (``signage_status``: what it is, has and
// plays, as ``PeerShared::signage_status`` gives it, sealed with its key and
// numbered), when the connection is ready and whenever it changes
// (``share_signage_status``). A computer of the library passes a status on
// to the others connected to it that hold the library (``pass_on_status``,
// marked ``relayed``), so a computer anywhere hears a machine any of them
// reaches. A status is taken only sealed by the key the library's list has
// for the machine it names, and, from the machine itself, by the key of the
// other end.
//
// Over the machine's own connection, an editor of the library says what it is
// to be called (``machine_name``), how its updates are set
// (``update_settings``), and to check for one (``check_updates``); each is
// taken from an editor alone (``name_set``, ``update_settings_set``,
// ``update_check_asked``).
//
// **Sends.** A computer of a library hands its machine the newest Send the
// library has for it (``signage/send.hpp``, ``SentSend``): ``signage_send``
// with the sealed Send, and its edition's index (``offer_send``). The machine
// takes it only sealed by a member of the library, on its own list, whose
// role may send, under the machine id the Send names as its sender, and only
// one for itself (``stands``), or once its list names a sender it did not
// yet; whichever computer hands it on is
// trusted with nothing. Whoever holds the machine's peer decides whether it
// is the newest (``send_offered``) and says what it lacks of its edition
// (``fetch_edition``); the machine asks for it (``signage_want``): the parts,
// sent as a snapshot's are (``edition_part``, in ``piece`` frames when
// large), and the files, as media is, each checked against its digest. A
// computer serves a Send's parts and the files it has of it only to the
// machine it is for, and only while it is the one it offers there: asked
// for another, it says ``signage_gone``; for a file it has not got as the
// edition names it, ``missing``. None of this is held by a pause: over a
// connection with a signage machine, what either end pauses is the member
// list alone.
//
// **Pairing.** A connection made to pair a signage machine (``set_pairing``,
// ``hello`` with ``pair``) shares no library: the machine lets it in only
// while it pairs (``PeerShared::pairs``), and over it only the ``pair_*``
// messages go, handed to whoever holds the peer (``pairing_message``,
// ``send_pairing``; ``link/pairing.hpp``).
//
// A computer that shares its address (``PeerShared::share_address``) asks each
// connection, per library, to introduce it (``introduce``, with the port it
// takes connections on: what a router shows of a connection is not that one).
// The link introduces two members that both asked to each other (``met``: the
// other's key and the address it is seen at), and a computer told so may reach
// out there (``Reach``), the key checked as anywhere.
//
// A message about a library the two do not share is let go by: the other
// end may see the member list differently for a while, and that stops
// nothing else.
//
// Whatever the other end sends is checked where it is read: a message that
// is not one closes the connection there, and only what passed is kept
// (``Have``), so nothing worked out from it later can throw. Should
// anything throw all the same, out of work done off this thread, a timer or
// a call from the link, it closes this connection and no other
// (``contained``). Member list entries, log entries and admin keys, like
// every file, are taken only when asked for, and what was refused, said
// missing or held back is of what was asked for.
//
// Nothing the other end sends makes this computer queue without bound:
// reading stops while what waits to go out to it is over ``k_most_queued``
// (``Outbox::has_room``) or a file it sent waits to be checked behind
// another, as it does while media waits to be written; a ``want`` asks for no
// more than any computer asks at once, and a file or part come again while one
// is checked or written is let by.
// The thread files are checked on is every connection's
// (``PeerShared::files``), so large files from one hold up reading another
// for as long as they take: meanwhile a file checked counts as more on its
// way (``files_coming``), and parts are not taken for quiet.
//
// Seam: Qt Network.

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/link/fetch_plan.hpp"
#include "seventhslide/link/frames.hpp"
#include "seventhslide/link/media_in.hpp"
#include "seventhslide/link/media_plan.hpp"
#include "seventhslide/link/outbox.hpp"
#include "seventhslide/link/peer_shared.hpp"
#include "seventhslide/link/put.hpp"
#include "seventhslide/link/synced_library.hpp"
#include "seventhslide/link/sent_send.hpp"
#include "seventhslide/signage/edition.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/sync_store.hpp"
#include "seventhslide/update/update_settings.hpp"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QObject>
#include <QSslSocket>
#include <QString>
#include <QTimer>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::sync {
struct Heard;
}

namespace seventhslide::link {

/// The protocol both ends speak: a hello that says another is refused, but its
/// opening (``hello`` with ``app``, then perhaps ``update_now``) is read first
/// and never changes.
inline constexpr int k_protocol_version = 16;
/// The longest SeventhSlide version a hello or ``update_now`` may say.
inline constexpr std::size_t k_longest_version = 64;
/// A signage machine's status (``signage_status``), as it sealed it with its
/// key: the body ``{library, machine, n, at, status}``, numbered so the newest
/// is known, and its sealed text, which is passed on as it is.
struct SignageStatus {
    /// Its machine id in the library.
    std::string machine;
    std::int64_t n = 0;
    /// When it said it, by its clock: ms since the epoch.
    std::int64_t at = 0;
    nlohmann::json status;
    std::string sealed;
};

/// A library this computer joins through the peer, by an invite: its own join
/// entry, which it offers.
struct Joining {
    std::string library;
    std::string entry;
};

class Peer final : public QObject {
    Q_OBJECT
public:
    /// ``socket`` is this side's connection, made (connecting) or accepted
    /// (encrypted already); the peer takes it over. ``expected`` is the key
    /// the other end must show, when known.
    /// ``shared`` says what other connections are fetching, among others. It and
    /// ``libraries`` are the link's, and outlive the peer. ``outgoing``: this
    /// side made the connection.
    Peer(QSslSocket* socket, const sync::Identity& me, const std::vector<SyncedLibrary>& libraries,
         PeerShared& shared, std::optional<crypto::PublicKey> expected,
         std::vector<Joining> joining, bool outgoing, QObject* parent = nullptr);
    ~Peer() override;

    /// The other end's key, once TLS has shown it.
    [[nodiscard]] const std::optional<crypto::PublicKey>& key() const noexcept { return key_; }
    /// The machine id its hello gave.
    [[nodiscard]] const std::string& machine() const noexcept { return machine_; }
    /// The other end's machine id in library ``uid``, as the library's list
    /// has its key: its latest entry there. Empty when it is not on it.
    [[nodiscard]] std::string machine_in(const std::string& uid) const;
    /// The SeventhSlide version the other end runs, as its hello said it;
    /// empty until then, or when it did not say (an earlier one's).
    [[nodiscard]] const std::string& app() const noexcept { return app_; }
    /// The version the other end said to update to (``update_now``); empty
    /// for none.
    [[nodiscard]] const std::string& update_now() const noexcept { return update_now_; }
    /// The other end speaks another protocol: it closes once its opening is
    /// read.
    [[nodiscard]] bool other_protocol() const noexcept { return !other_protocol_.isEmpty(); }
    /// What to call the other end: its name on a library's list, once its key
    /// is found there; until then the name its hello gave, as text may be
    /// shown (``util::printable``); else its key's fingerprint, in short.
    [[nodiscard]] std::string name() const;
    [[nodiscard]] bool ready() const noexcept { return ready_; }
    /// How many times it looked for what went unanswered
    /// (``let_go_of_unanswered``): tests wait for it to have looked.
    [[nodiscard]] std::uint64_t sweeps() const noexcept { return sweeps_; }
    /// It said hello and shares a library with this computer: let in.
    [[nodiscard]] bool admitted() const noexcept { return ready_ && !allowed_.empty(); }
    [[nodiscard]] bool is_closed() const noexcept { return closed_; }
    /// Whether this side made the connection.
    [[nodiscard]] bool outgoing() const noexcept { return outgoing_; }
    /// The other end's network address.
    [[nodiscard]] QHostAddress address() const { return socket_->peerAddress(); }
    /// The key this side expects at the other end, when it made the
    /// connection to a known computer.
    [[nodiscard]] const std::optional<crypto::PublicKey>& expected() const noexcept
    {
        return expected_;
    }
    /// This connection takes the place of the one there is to that computer:
    /// said in the hello, so before that.
    void set_replaces() noexcept { replaces_ = true; }
    /// Made to pair a signage machine: its hello says so, and asks for no
    /// library. Before it is connected.
    void set_pairing() noexcept { pairing_ = true; }
    /// It is a pairing connection, either end.
    [[nodiscard]] bool pairing() const noexcept { return pairing_; }
    /// Send ``message``, a ``pair_*`` message, over a pairing connection.
    void send_pairing(const nlohmann::json& message);
    /// Whether it does, as this end made it or the other said.
    [[nodiscard]] bool replaces() const noexcept { return replaces_; }
    /// The libraries this computer joins through this connection.
    [[nodiscard]] const std::vector<Joining>& joining() const noexcept { return joining_; }
    /// The libraries both share over this connection.
    [[nodiscard]] const std::set<std::string>& libraries() const noexcept { return allowed_; }
    /// Whether anything is still on its way, either way.
    [[nodiscard]] bool busy() const;
    /// The last of ``machine``'s numbered files of ``library`` the other end
    /// said it has (0 for none, or not heard yet): what has come through.
    [[nodiscard]] std::int64_t their_last(const std::string& library, sync::Numbered kind,
                                          const std::string& machine) const;
    /// Whether it said that it has ``ours``, the last member list entries of ``library``
    /// that this computer wrote (``sync::MemberList::last_of``).
    [[nodiscard]] bool has_all(const std::string& library, const std::vector<std::string>& ours) const;
    /// Whether it said that it has one that this computer wrote as it is known in
    /// ``library`` now (its machine id there): its join, then, as each rests on that.
    [[nodiscard]] bool has_own(const std::string& library) const;
    /// Whether it has one this computer wrote that is not here: from before this
    /// computer's copy of the library was deleted, or taken from an old disk.
    [[nodiscard]] bool has_more_of_ours(const std::string& library) const;
    /// Whether the other end shares ``library`` and has said what it has of it.
    [[nodiscard]] bool told(const std::string& library) const;
    /// Whether this computer went on after a pause (``pause_changed``) and the
    /// other end, which had said what it has of ``library``, has not said it
    /// since. One that let go of the library there never does, so it is
    /// waited for only so long.
    [[nodiscard]] bool yet_to_say(const std::string& library) const;
    /// Whether the other end is about to say what it has of ``library``: it shares it,
    /// and has said neither that nor that it says nothing of it; or it has, and which
    /// computer it is may come with the member list. A sync waits for it
    /// (``Link::heard``), but not for good: a connection that never says is closed
    /// (``keep_alive``), and which computer it is is waited for only so long.
    [[nodiscard]] bool awaited(const std::string& library);
    /// What the other end said it has of ``library``, into ``heard``: ``has`` and
    /// ``let_go``.
    void hear(const std::string& library, sync::Heard& heard) const;
    /// Whether ``library`` moves whole over this connection: both ends share
    /// it and hold it (neither is a signage machine).
    [[nodiscard]] bool holds_both(const std::string& library) const;
    /// Whether anything of ``library`` the other end has is still to come
    /// here: asked for (media too), held back for its media, a snapshot
    /// waiting for its parts, or a change file or snapshot
    /// this connection would ask for next (``want_more``); while either end
    /// has paused, any member list entry, change file or snapshot they have past
    /// those here. What was refused, what they said they have not got, and
    /// what waits for more to be known here are not coming; nor is the shared
    /// log, which changes nothing in the library. ``records_only``: but for media
    /// and admin keys too.
    [[nodiscard]] bool coming(const std::string& library, bool records_only = false);
    /// Whether the other end has yet to say it holds a change file or member
    /// list entry of ``library`` that this computer made: it shares the
    /// library, has said what it has, and has not paused. Its ``have`` says so
    /// once it has stored one (``Link::stored``), or applied one and let it go
    /// as old. A change file it would not ask for, as this computer's list
    /// would not count it (written as a viewer), is not waited for, nor is a
    /// computer this one's list has removed. What only the other end knows it
    /// will not take (a file its gate refused, a writer its list does not
    /// count yet) is lacking until it is taken.
    [[nodiscard]] bool lacks_own(const std::string& library);
    /// Whether anything of ``library`` is going over this connection now,
    /// either way: asked for and not come yet, held back for its media or
    /// parts, arriving, or being sent.
    [[nodiscard]] bool moving(const std::string& library) const;
    /// The media files of ``library`` on their way in over this connection: asked
    /// for, or waited on by a change file held for them.
    [[nodiscard]] std::set<std::string> media_coming(const std::string& library) const;
    /// Of those, the ones being written here now, and how far each is.
    [[nodiscard]] std::map<std::string, Arriving> media_arriving(const std::string& library) const;
    /// The media files of ``library`` going out over this connection.
    [[nodiscard]] std::set<std::string> media_going(const std::string& library) const;
    /// The id of the invite the other end got into ``library`` by on this
    /// connection, not as a computer already on its list; empty for none.
    [[nodiscard]] std::string invited_by(const std::string& library) const
    {
        const auto it = invited_.find(library);
        return it == invited_.end() ? std::string() : it->second.invite;
    }
    /// Whether media file ``path`` of ``library`` is not to come from the
    /// other end: it said it has not got it (until it next says what it has),
    /// or what it sent of it was refused (``drop_media``).
    [[nodiscard]] bool said_missing(const std::string& library, const std::string& path) const;
    /// The size the other end last said ``library`` is there
    /// (``SyncedLibrary::size``); 0 for none.
    [[nodiscard]] std::int64_t library_size(const std::string& library) const;
    /// Whether the other end said ``path`` of ``library`` is on its way to it.
    [[nodiscard]] bool says_coming(const std::string& library, const std::string& path) const;

    /// How good a way this connection is to fetch media through.
    [[nodiscard]] Route route() const;
    /// ``seconds`` have passed since this was last asked: what media came in
    /// them is measured (``route``).
    void measure(double seconds);
    /// This connection as media may be asked of it now: of the libraries it
    /// shares whole, whose other end said what it has and answers. None while
    /// there is no such library, or either end has paused.
    [[nodiscard]] std::optional<MediaSource> media_source() const;
    /// The media the change files held here wait for: this connection's to
    /// fetch, as the others do not know of it.
    [[nodiscard]] std::vector<MediaWanted> media_waited_for() const;
    /// The media files asked for over this connection and not all here that
    /// any connection may fetch, but one of which something is being written.
    [[nodiscard]] std::vector<MediaOnWay> media_on_way() const;
    /// Ask for media ``files`` of ``library``, each from where its part here
    /// ends, but one another connection is fetching or whose part is being
    /// worked on.
    void ask_media(const std::string& library, const std::vector<db::MediaDigest>& files);
    /// Fetch media file ``path`` of ``library`` no further: the pieces written
    /// stay, for any connection to go on from, and the other end is told to
    /// send no more of it.
    void let_go_of_media(const std::string& library, const std::string& path);
    /// The upload speed cap changed: what waited for it goes, if it may now.
    void upload_cap_changed();
    /// Offer the other end, a signage machine of ``library``, ``sent``: the
    /// newest Send this computer has for it. Its parts and files are served
    /// to it while it is the one offered. The same Send again says nothing,
    /// unless this computer has a file of it that it had not got.
    void offer_send(const std::string& library, std::shared_ptr<const SentSend> sent);
    /// Fetch, of edition ``hash`` of ``library`` that the other end offered
    /// (``send_offered``), ``parts`` (by SHA-256, with their sizes) and
    /// ``files``: what this machine lacks of it, in place of any edition of
    /// ``library`` being fetched over this connection. False when nothing is
    /// fetched over it now.
    [[nodiscard]] bool fetch_edition(const std::string& library, const std::string& hash,
                       const std::map<std::string, std::int64_t>& parts, const std::vector<db::MediaDigest>& files);
    /// Fetch no more of the edition of ``library`` being fetched, if any.
    void drop_edition(const std::string& library);
    /// This computer's status as a signage machine may have changed: the
    /// other end is told, for each library both share, when it differs from
    /// what it was told last (``signage_status``).
    void share_signage_status();
    /// Tell the other end to update to ``version`` now (``update_now``).
    void send_update_now(const std::string& version);
    /// Tell the other end, a signage machine of ``library``, to be called
    /// ``name`` (``sync::is_computer_name``).
    void send_machine_name(const std::string& library, const std::string& name);
    /// Tell it how its updates are set.
    void send_update_settings(const std::string& library, const update::UpdateSettings& settings);
    /// Tell it to check for an update now.
    void send_check_updates(const std::string& library);
    /// Pass ``status``, of a signage machine of ``library``, on to the other
    /// end, a computer that holds the library, unless it was told it or a
    /// newer one.
    void pass_on_status(const std::string& library, const SignageStatus& status);

    /// The port the other end takes connections on, when it asked to be
    /// introduced to the others of ``library``; nullopt when it has not.
    [[nodiscard]] std::optional<std::uint16_t> asks_introductions(const std::string& library) const;
    /// Tell the other end that the computer with ``key``, of ``library``, is at
    /// ``address`` ("host:port"), unless it was told so already.
    void introduce(const std::string& library, const crypto::PublicKey& key, const std::string& address);
    /// Forget what the other end was told of the computer with ``key``, which
    /// may be told it again.
    void forget_introduced(const crypto::PublicKey& key);
    /// This computer began or stopped sharing its address
    /// (``PeerShared::share_address``): the other end hears, for each library.
    void share_address_changed();

    /// Our store of ``library`` changed: tell the other end what we have now.
    void library_changed(const std::string& library);
    /// What is waited for of ``library``, here or by another computer
    /// (``PeerShared::heard_waits``), changed: the other end hears, if it was told
    /// otherwise. For that alone it is told once a second at most, the rest on a
    /// ``keep_alive`` tick: of three connected to each other, each hears its own word
    /// back by a third, and an old one and a new one can go round among them for as
    /// long as somebody waits.
    void waits_changed(const std::string& library);
    /// ``library`` is now synced here too: offer it to the other end.
    void library_added(const std::string& library);
    /// ``library`` is no longer synced here: nothing more about it, either way.
    void library_removed(const std::string& library);
    /// Join ``joining.library`` through this connection too: the library is
    /// offered with its join entry.
    void join(Joining joining);
    /// Another connection let go of something of ``library``: ask for what
    /// is still missing.
    void fetch_more(const std::string& library);
    /// Another connection put ``path`` of ``library`` on the disk: what
    /// waited here for it is kept, and the other end hears it is here.
    void media_arrived(const std::string& library, const std::string& path);
    /// Part ``sha256`` of a snapshot of ``library`` is in the store now: no
    /// snapshot waits here for it.
    void part_arrived(const std::string& library, const std::string& sha256);
    /// Tell the other end which media files of ``library`` are on their way
    /// here, if that has changed since it was last told. Then one it asked
    /// for, and heard is not here, is not taken for lost.
    void tell_coming(const std::string& library, const std::set<std::string>& paths);
    /// This computer paused syncing, or went on (``PeerShared::paused``):
    /// the other end hears (``pause``). Paused, nothing but the shared log and
    /// a signage machine's editions moves, either way. What else each end was
    /// fetching, and what it fetched that waits for its media, is let go of
    /// for another connection to fetch, and what is on its way is let by, so a
    /// part on the disk has one writer.
    /// Going on, each says again what it has.
    void pause_changed();
    /// Whether the other end has paused syncing.
    [[nodiscard]] bool paused_there() const noexcept { return their_pause_; }
    /// The bytes of what waits here to go out to the other end
    /// (``Outbox::queued``; tests watch it).
    [[nodiscard]] std::int64_t queued() const { return outbox_.queued(); }
    /// Close the connection, saying ``why`` in the log. ``said_first``: what
    /// was written to it goes out first (for a while at most), as the
    /// opening must reach a computer that speaks another protocol; otherwise
    /// what is still to go is let go of.
    void close(const QString& why, bool said_first = false);

signals:
    /// The other end said what it has of ``library``, or that it says nothing of it.
    void heard(const std::string& library);
    /// Something new went into our store of ``library`` from this peer.
    void stored(const std::string& library);
    /// Shared log entries went into our store of ``library`` from this peer.
    void logged(const std::string& library);
    /// The other end, member ``machine`` of ``library``, said what it has
    /// applied (``SyncedLibrary::applied``).
    void progress(const std::string& library, const std::string& machine,
                  const std::map<std::string, std::int64_t>& applied);
    /// A snapshot's part of ``library``, or a piece of a large file of its
    /// store, came, or a file that came was checked (reading waits on that):
    /// more of the library is on its way.
    void files_coming(const std::string& library);
    /// ``bytes`` of ``path`` have arrived so far.
    void media_progress(const std::string& library, const std::string& path, std::int64_t bytes);
    /// There may be media to ask for, of any library over any connection: room
    /// for more here, or something it may be asked for now.
    void media_wanted();
    void became_ready();
    /// The other end's hello was read, and its ``update_now`` if it sent one
    /// with it (``app``, ``update_now``): whether or not it speaks this
    /// protocol.
    void opening_read();
    /// The other end's hello did not name ``library``, which this end's did: it does not
    /// know this computer there, or knows it no more. A join offered may let it in yet.
    void left_out(const std::string& library);
    /// The other end said to update to ``version`` (``update_now``).
    void update_asked(const std::string& version);
    /// The other end, an editor of ``library``, said what this computer, a
    /// signage machine of it, is to be called.
    void name_set(const std::string& library, const std::string& name);
    /// The other end, an editor of ``library``, said how the updates of this
    /// computer, a signage machine of it, are set.
    void update_settings_set(const std::string& library, const seventhslide::update::UpdateSettings& settings);
    /// The other end, an editor of ``library``, said to check for an update.
    void update_check_asked(const std::string& library);
    /// A pairing connection is ready: both have said hello.
    void pairing_ready();
    /// A ``pair_*`` message came over a pairing connection.
    void pairing_message(const nlohmann::json& message);
    /// The status of a signage machine of ``library`` came, checked: from the
    /// machine itself (``direct``), or passed on by another computer of the
    /// library.
    void signage_status(const std::string& library, const seventhslide::link::SignageStatus& status, bool direct);
    /// The other end, a computer of ``library``, offered ``send`` for this
    /// machine, checked (``stands``), with its edition's ``index`` (none
    /// for a Stop): whoever holds the peer decides whether to take it, and
    /// ``fetch_edition`` what it lacks.
    void send_offered(const std::string& library, const seventhslide::signage::SealedSend& send,
                      const std::optional<seventhslide::signage::EditionIndex>& index);
    /// Part ``sha256`` of edition ``hash`` came, unchecked.
    void edition_part(const std::string& library, const std::string& hash, const std::string& sha256,
                      std::shared_ptr<const std::string> text);
    /// File ``path`` of edition ``hash`` came, checked, and is in the
    /// library's media folder. No hash: of an edition no longer fetched, to
    /// be let go of.
    void edition_file(const std::string& library, const std::string& hash, const std::string& path);
    /// All asked for of edition ``hash`` came over this connection
    /// (``edition_part``, ``edition_file``), but ``lacking``: the files the
    /// other end has not got as it names them.
    void edition_ended(const std::string& library, const std::string& hash, const std::set<std::string>& lacking);
    /// What is still to come of edition ``hash`` will not come over this
    /// connection: ``why``.
    void edition_lost(const std::string& library, const std::string& hash, const QString& why);
    /// ``send``, offered for this machine by an editor, sends a program this
    /// version cannot read.
    void send_unreadable(const std::string& library, const seventhslide::signage::Send& send);
    /// ``library`` is shared over this connection, though not since it was
    /// made, or again.
    void library_shared(const std::string& library);
    /// A file the gate refused, or one that arrived damaged: why.
    void refused(const QString& why);
    /// A file the gate here does not let in yet (``Put::NotYet``: by the list
    /// as it is now, its writer may not write it, or a computer it counts is
    /// not known): why. Asked for again once the store here changes.
    void not_yet(const QString& why);
    /// Something of ``library`` this connection was fetching was not had
    /// from it: another connection may have it.
    void let_go(const std::string& library);
    /// A media file of ``library`` came through this connection.
    void media_done(const std::string& library, const std::string& path);
    /// A media file of ``library`` is no longer going out over this
    /// connection (``media_going``): sent, missing, or not wanted.
    void media_gone(const std::string& library);
    /// The other end asked to be introduced to the others of ``library``, or
    /// stopped asking.
    void introductions_asked(const std::string& library);
    /// The other end said the computer with key ``fingerprint``, of
    /// ``library``, is at ``address`` ("host:port"), as yet unchecked.
    void introduced(const std::string& library, const std::string& fingerprint, const std::string& address);
    void closed(const QString& why);

private:
    struct Pending;
    struct Waiting;
    struct Incoming;
    struct Arrived;
    struct FileCheck;
    struct StoreOutcome;
    struct LibraryState;
    struct PartCheck;

    using Have = link::Have;
    /// ``message``, a ``have``, read whole: a list longer than any, or
    /// anything in it that is not what it says, is malformed.
    [[nodiscard]] static Have read_have(const nlohmann::json& message);
    /// Its member list entries, into ``have``.
    static void read_ends(const nlohmann::json& message, Have& have);

    /// ``work()``; an exception it throws closes this connection, in a
    /// moment (the link may be going through its connections), and no
    /// other (``fail``). What the other end sent is checked as it is read
    /// (``read_frames``), so this is for what is worked out from it later:
    /// off this thread, on a timer, or when the link calls.
    template <class Work>
    void contained(Work&& work);
    /// Something threw (``why``): this connection closes in a moment, and until
    /// then nothing more is read, nor done when the link calls.
    void fail(const QString& why);
    /// ``contained(work)``, for what the link calls: not once the connection
    /// is closed, or about to be for something that threw.
    template <class Work>
    void while_open(Work&& work);
    /// Read what has come again in a moment, once reading was held back
    /// for room (``may_read``).
    void read_soon();
    /// Whether to read another frame now: there is room for what it may
    /// bring (``MediaIn::has_room``, ``Outbox::has_room``), and no file
    /// that came waits to be checked behind the one being checked.
    [[nodiscard]] bool may_read() const;
    /// ``name`` of ``uid``, asked for, was refused: not asked for again over
    /// this connection, but for a log entry, snapshot or admin key once the
    /// member list lets others write, or names another admin key
    /// (``keep_sharing``).
    void refuse(const std::string& uid, const std::string& name);
    /// ``name`` of ``uid``, asked for, was not taken (``put``): how long it
    /// is not asked for again, by whose it is. ``Bad``: refused over this
    /// connection (``refuse``). ``Damaged``: for a while
    /// (``ask_damaged_again``). ``NotYet``: until the store here changes.
    /// ``Ours``: of no connection, for ``PeerShared::unanswered_ms``
    /// (``PeerShared::not_kept``).
    void not_taken(const std::string& uid, const std::string& name, const Taken& taken);
    /// Whether ``name`` of ``uid`` is asked of the other end and has not come:
    /// a file, an admin key or a log entry the fetch table holds for this
    /// connection at ``Asked``, anything else in ``requested``.
    [[nodiscard]] bool asked(const std::string& uid, const std::string& name) const;
    /// Whether an entry or a file asked of the other end for ``uid`` is not
    /// taken in yet: asked, come, or an entry being written; or an edition's
    /// part asked for. A file held for its media or parts, or being written,
    /// goes on by itself.
    [[nodiscard]] bool asking(const std::string& uid) const;
    /// Whether anything of ``uid`` whose name ``counts`` is being fetched over
    /// this connection, at any stage.
    [[nodiscard]] bool fetching(const std::string& uid, bool (*counts)(const std::string& name)) const;

    void on_encrypted();
    void on_read();
    /// Handle what has come, while there is room for it (``may_read``).
    void read_frames();
    /// A message: the hello, a pause, an offer, or (by the table of
    /// ``handlers``) one about a library shared.
    void handle(const nlohmann::json& message);
    void handle_bytes(const QByteArray& bytes);
    void send(const nlohmann::json& message);

    /// What a message about library ``lib`` is handled by, by its type.
    using Handler = void (Peer::*)(const SyncedLibrary& lib, const nlohmann::json& message);
    [[nodiscard]] static const std::map<std::string, Handler, std::less<>>& handlers();
    void take_hello(const nlohmann::json& message);
    /// The opening of another protocol's connection read (``hello``, and
    /// ``update_now`` if one came): it closes, saying why.
    void close_after_opening();
    void take_update_now(const nlohmann::json& message);
    void take_pause(const nlohmann::json& message);
    /// Tell the other end what is here of every library both share.
    void say_all();
    void take_offer(const std::string& uid, const nlohmann::json& message);
    void take_have(const SyncedLibrary& lib, const nlohmann::json& message);
    void take_have_media(const SyncedLibrary& lib, const nlohmann::json& message);
    void take_coming(const SyncedLibrary& lib, const nlohmann::json& message);
    void serve(const SyncedLibrary& lib, const nlohmann::json& want);
    /// Throws for a ``want`` that asks for more than any computer does at once.
    static void check_batch(const nlohmann::json& want);
    // --- the member list's entries (peer_members.cpp) ---
    /// Ask which member list entries the other end has that may not be here, when it has
    /// said the last of them are not. Nothing while those it named still come. ``list``
    /// is the one here.
    void ask_entries(const SyncedLibrary& lib, const sync::MemberList& list);
    void take_entries(const SyncedLibrary& lib, const nlohmann::json& m);
    /// Nothing more of the member list of ``uid`` is asked for over this connection: the
    /// other end sent what none could take, or named not all, and the rest rests on it.
    void entries_at_fault(const std::string& uid, const std::string& why);
    /// Whether the other end was asked for the entries of ``uid`` since the list here lost
    /// some, and none was stored since (``Said::NotYet`` of ``k_entries_item``).
    [[nodiscard]] bool asked_since_lost(const std::string& uid) const;
    /// Likewise until it next says what it has.
    void no_more_entries(const std::string& uid);
    /// An entry asked for holds up those after it, over every connection: after
    /// ``PeerShared::unanswered_ms``, whatever else came of the other end, another
    /// connection may ask for it. It is still taken from this one, and not asked again.
    void pass_on_overdue_entries();
    void serve_entries(const SyncedLibrary& lib, const nlohmann::json& m);
    /// Name to the other end the entries of ``list`` it may lack, as it asks in ``m``.
    void name_entries(const SyncedLibrary& lib, const sync::MemberList& list, const nlohmann::json& m);
    /// Send the entries of ``list`` that ``want`` names.
    void serve_members(const SyncedLibrary& lib, const sync::MemberList& list, const nlohmann::json& want);
    void take_member(const SyncedLibrary& lib, const nlohmann::json& m);
    struct EntryBatch;
    /// Entry ``name``, one of ``batch``, was not put in the store.
    void member_not_taken(const std::string& uid, const std::string& name, EntryBatch& batch, const Taken& taken);
    // ---
    void take_log(const SyncedLibrary& lib, const nlohmann::json& m);
    void take_admin_key(const SyncedLibrary& lib, const nlohmann::json& m);
    /// Whether entry ``name`` of ``lib``, which came, was asked for and is not
    /// being put already: it is from now on.
    bool begin_to_store(const SyncedLibrary& lib, const std::string& name);
    /// If so, put it on the library's worker by ``work`` (``LibraryStore::put``),
    /// for ``hear_of`` to hear.
    void put_entry(const SyncedLibrary& lib, const std::string& name, std::function<Taken(sync::SyncStore&)> work,
                   std::function<void(const Taken&)> not_kept);
    /// Who hears what came of putting entry ``name``: it is stored here (a shared
    /// log entry, when ``shared_log``), or ``not_kept`` is told why not; if this
    /// connection is gone or shares the library no more by then, what outlasts it
    /// hears.
    [[nodiscard]] std::function<void(const Taken&)> hear_of(const std::string& uid, const std::string& name,
                                                            bool shared_log,
                                                            std::function<void(const Taken&)> not_kept);
    /// Entry ``name`` of ``uid`` was not taken (``not_taken``), or not let in yet
    /// by the member list ``by``. Then it waits for the store here to change (``store_changed``) only
    /// while the list is still that one: the change it needs may have come
    /// since, and then it may be asked for with the next want.
    void entry_not_taken(const std::string& uid, const std::string& name, const Taken& taken,
                         const sync::MemberList& by);
    /// A change file or snapshot's index, whole.
    void take_store_file(const SyncedLibrary& lib, const nlohmann::json& m);
    /// A snapshot's part, whole.
    void take_part(const SyncedLibrary& lib, const nlohmann::json& m);
    /// A piece of a change file, snapshot's index or part announced: its
    /// bytes come next.
    void take_piece_announced(const SyncedLibrary& lib, const nlohmann::json& m);
    /// A media file's hashes, or bytes, announced: they come next.
    void take_media_announced(const SyncedLibrary& lib, const nlohmann::json& m);
    void take_cancel(const SyncedLibrary& lib, const nlohmann::json& m);
    void take_introduce(const SyncedLibrary& lib, const nlohmann::json& m);
    void take_met(const SyncedLibrary& lib, const nlohmann::json& m);
    void take_signage_status(const SyncedLibrary& lib, const nlohmann::json& m);
    /// The other end, an editor of ``lib``, may say what this computer, a
    /// signage machine of it, is called and does about its updates.
    [[nodiscard]] bool may_set_up(const SyncedLibrary& lib) const;
    void take_machine_name(const SyncedLibrary& lib, const nlohmann::json& m);
    void take_update_settings(const SyncedLibrary& lib, const nlohmann::json& m);
    void take_check_updates(const SyncedLibrary& lib, const nlohmann::json& m);
    /// Take the name, the update settings and the check held while the list
    /// could not be read (``Signage::held_name``), once it can.
    void read_held_setup(const std::string& library);
    /// Hold status message ``m`` (numbered ``n``) of ``machine``, which this
    /// computer's list of ``library`` does not name yet.
    void hold_unlisted_status(const std::string& library, const std::string& machine, std::int64_t n,
                              const nlohmann::json& m);
    /// Read again each status of ``library`` held so.
    void read_unlisted_statuses(const std::string& library);
    // --- editions (peer_editions.cpp) ---
    /// Whether ``send``, sealed, offered of ``lib``, is one this machine
    /// takes: for it, and from an editor; ``Unlisted``: from a computer its
    /// list does not name yet.
    enum class SendStands { Taken, Unlisted, Refused };
    [[nodiscard]] SendStands stands(const SyncedLibrary& lib, const signage::SealedSend& send) const;
    /// Whether the other end is a signage machine of ``lib``.
    [[nodiscard]] bool signage_there(const SyncedLibrary& lib) const;
    void take_signage_send(const SyncedLibrary& lib, const nlohmann::json& m);
    /// Read again the Send of ``library`` whose sender was not listed.
    void read_unlisted_send(const std::string& library);
    void take_signage_want(const SyncedLibrary& lib, const nlohmann::json& m);
    /// An edition's part, whole.
    void take_edition_part(const SyncedLibrary& lib, const nlohmann::json& m);
    void take_signage_gone(const SyncedLibrary& lib, const nlohmann::json& m);
    /// Part ``sha256`` of edition ``hash`` came, whole: passed on, if it was
    /// asked for.
    void edition_part_came(const SyncedLibrary& lib, const std::string& hash, const std::string& sha256,
                           std::string text);
    /// Ask for more of the files of the edition of ``uid`` being fetched, as
    /// many as ``k_media_at_once`` lets be on their way.
    void ask_edition_files(const std::string& uid);
    /// Whether ``path`` of ``uid`` is a file of an edition being fetched.
    [[nodiscard]] bool edition_file_asked(const std::string& uid, const std::string& path);
    /// A file of ``uid`` was put in place that no edition fetched here asks
    /// for any more: let go of where it lies (``edition_file``, no hash).
    void stray_edition_file(const std::string& uid, const std::string& path);
    /// File ``path`` of the edition of ``uid`` being fetched is in place.
    void edition_file_placed(const std::string& uid, const std::string& path);
    /// The other end has not got file ``path`` of the edition of ``uid``
    /// being fetched; the rest of it still comes.
    void edition_file_missing(const std::string& uid, const std::string& path);
    /// Nothing more of the edition of ``uid`` comes over this connection
    /// once each thing asked for came, or is not at the other end
    /// (``edition_ended``).
    void end_if_all_came(const std::string& uid);
    /// Let go of the edition of ``uid`` being fetched, if any: what was asked
    /// for of it is let by.
    void let_go_edition(const std::string& uid);
    /// The edition of ``uid`` being fetched will not come over this
    /// connection: ``why`` (``edition_lost``).
    void edition_failed(const std::string& uid, const QString& why);
    /// Each edition being fetched is lost: the connection ends.
    void editions_end(const QString& why);
    /// Nothing of an edition being fetched has come for
    /// ``PeerShared::unanswered_ms``: it is lost over this connection.
    void let_go_of_quiet_editions();
    /// Ask to be introduced to the others of ``uid``, or to be no more.
    void ask_introductions(const std::string& uid);
    void take_missing(const SyncedLibrary& lib, const nlohmann::json& m);
    /// The other end has not got part ``sha256`` of ``lib``, asked of it.
    void part_missing_there(const SyncedLibrary& lib, const std::string& sha256);

    [[nodiscard]] const SyncedLibrary* library(const std::string& uid) const;
    /// ``offered`` (in a hello or an offer) shared over this connection: the
    /// library is here and the other end may have it. False, sharing nothing,
    /// when not.
    bool admit(const std::string& uid, const nlohmann::json& offered);
    /// The member list of ``lib`` as its folder was last read (its
    /// ``LibraryStore``'s view: no file is read here), decided by only while
    /// it can be read (``now``).
    [[nodiscard]] sync::MemberList members(const SyncedLibrary& lib) const;
    /// The gate for ``lib`` by ``read``, a read of its list. Throws
    /// ``sync::NotYet`` while the list cannot be read: what came is let in or
    /// not once it can.
    [[nodiscard]] static sync::Gate gate_of(const SyncedLibrary& lib, const sync::MemberList& read);
    /// As above, for the library whose stored files vouch through ``vouches`` (null for
    /// none): on any thread.
    [[nodiscard]] static sync::Gate gate_of(sync::Vouches* vouches, const sync::MemberList& read);
    /// ``uid``, shared over this connection, waits for its member list to be
    /// read again (``undecided_``).
    void undecide(const std::string& uid);
    /// The list of ``uid``, which waited, was read again (``keep_alive``):
    /// what waited on it is decided if it can be read now, and the connection
    /// closes if nothing it shares is left.
    void list_read_again(const std::string& uid);
    /// ``uid``, waiting for its list (``undecided_``), can be read again: an
    /// offer taken meanwhile is taken now (``take_offer``), and true. False
    /// for a library shared already: it goes on as for any change, and asks
    /// for what is new.
    bool resume_undecided(const std::string& uid);
    /// Call the other end by its name on ``lib``'s list, when its key is on
    /// it (``name``): as a library is shared.
    void note_name(const SyncedLibrary& lib);
    /// Whether the other end may share ``lib``; its role when an invite let
    /// it in.
    [[nodiscard]] bool allowed(const SyncedLibrary& lib, const nlohmann::json& offered);
    /// Whether the other end is shared the member list alone, for what is lost of it here
    /// (``sync::MemberList::lost``) to come again: a member by the rest of it, or one that
    /// wrote an entry that rests on what is lost, not off the list by the rest.
    [[nodiscard]] bool may_have_lost(const sync::MemberList& read) const;
    /// Whether the join ``offered`` with ``lib`` lets the other end in, by ``read``, its
    /// member list: whole, or what is left of it where some is lost. Then the list alone
    /// is shared (``list_only``), and once it is whole it decides (``still_allowed``).
    [[nodiscard]] bool let_in_by_join(const SyncedLibrary& lib, const sync::MemberList& read,
                                  const nlohmann::json& offered);
    /// Whether the other end came on ``lib``'s list, as it can be read now, since this
    /// connection was made or the library was taken back from it: by another computer,
    /// or as it left and joined again. Offered once: where the list there does not have
    /// this computer yet, the other end offers it once it does.
    [[nodiscard]] bool newly_listed(const SyncedLibrary& lib) const;
    /// Whether this computer joins ``lib`` through this connection, by ``list``, its
    /// member list now: until its own join counts there, or is turned away. From then
    /// on the list says who may share it.
    [[nodiscard]] bool joins(const SyncedLibrary& lib, const sync::Members& list) const;
    /// Whether the other end may go on sharing ``lib``, shared already, by
    /// ``list``, its member list now: on it, as ``allowed`` asks, or the invite
    /// it came in by is signed by the admin key now, neither used nor
    /// withdrawn, and its join entry not turned away (whether it ran out is
    /// not asked again: a join under way is not cut off). Or this computer joins
    /// through it (``joins``).
    [[nodiscard]] bool still_allowed(const SyncedLibrary& lib, const sync::Members& list) const;
    /// Take ``lib`` back from the other end, when its member list (``read``,
    /// read now) changed since this was last asked and the other end may no
    /// longer share it (``still_allowed``): whether it still shares it. Taken
    /// back, only the member list entries here then go to the other end
    /// (``listed_only_``), for ``PeerShared::taken_back_ms`` at most: it is offered
    /// again, for it to ask for them whatever it asked for before. What was
    /// refused by who the list let write is forgotten when that changed.
    /// One removed while it was away is refused when it connects again, and
    /// learns nothing of it here.
    bool keep_sharing(const SyncedLibrary& lib, const sync::MemberList& read);
    /// A ``type`` message about ``lib``, taken back from the other end: of
    /// a ``want``, the member list entries it was taken back at are named and sent;
    /// once a ``have`` says it has those, nothing more goes.
    void take_listed_only(const SyncedLibrary& lib, const std::string& type, const nlohmann::json& message);
    /// Nothing more of ``uid`` goes to the other end, taken back from it; a
    /// connection left sharing nothing closes.
    void end_listed_only(const std::string& uid);
    /// Whether the other end may hold the locked admin key: an editor, a
    /// viewer given it, or joining as an editor.
    [[nodiscard]] bool may_hold_admin_key(const SyncedLibrary& lib);
    /// The other end's role in ``lib``: as a member, or as the invite it
    /// joins by says; none while not known.
    [[nodiscard]] std::optional<sync::Role> role_there(const SyncedLibrary& lib) const;
    /// This computer's role in ``lib``: as a member, or as the invite it joins
    /// by says; none while not known.
    [[nodiscard]] std::optional<sync::Role> role_here(const SyncedLibrary& lib) const;
    /// Whether only the member list of ``lib`` moves over this connection:
    /// either end is a signage machine, or part of the list is lost here, or was
    /// as the other end was let in (``for_the_list_``).
    [[nodiscard]] bool list_only(const SyncedLibrary& lib) const;
    /// Whether it is so for what is lost of the list: then nothing of signage goes
    /// either, no status and no Send.
    [[nodiscard]] bool for_what_is_lost(const SyncedLibrary& lib) const;
    /// Whether ``lib``'s files here are still being read: nothing is said of them
    /// before.
    [[nodiscard]] bool labels_to_come(const SyncedLibrary& lib) const;
    /// Whether either end is a signage machine of ``lib``.
    [[nodiscard]] bool with_signage(const SyncedLibrary& lib) const;
    void store_changed(const std::string& uid);
    [[nodiscard]] nlohmann::json have(const SyncedLibrary& lib) const;
    /// Send ``have(lib)``: whether it went. A folder of it that cannot be
    /// listed, or was not read yet, leaves it waiting (``undecided_``), not the
    /// connection closed.
    bool send_have(const SyncedLibrary& lib);
    /// Tell the other end that nothing is said of ``uid`` now: it waits to hear no
    /// longer. Said alike of a library that is not here, that it may not share, or
    /// whose list cannot be read now.
    void say_nothing(const std::string& uid);
    /// Whether the other end has said what it has of ``library``, and which computer it
    /// is may still come with the member list (``awaited``).
    [[nodiscard]] bool unnamed(const std::string& library);
    /// What the other end is to hear is waited for in ``lib``: by this computer, and by
    /// those it heard, but not what that end said itself, nor what a snapshot here holds.
    [[nodiscard]] sync::FileCounts waits_to_say(const SyncedLibrary& lib) const;
    /// Ask for what the other end has of ``uid`` and this computer lacks
    /// (``ask_more``). Nothing of a library waiting (``undecided_``); a folder
    /// of it that cannot be listed leaves it waiting, with what this asked
    /// for let go of, not the connection closed.
    void want_more(const std::string& uid);
    void ask_more(const std::string& uid);
    /// Ask for snapshots' parts, and have media asked for (``media_wanted``):
    /// what ``want_more`` asks for but member list entries and change files,
    /// which wait for those asked for already.
    void want_media(const std::string& uid);
    /// Put in ``want`` the parts the snapshots waiting here need, as many as
    /// ``k_parts_at_once`` lets be asked for.
    void ask_parts(const std::string& uid, nlohmann::json& want);
    /// A change file or snapshot's index came: checked once its turn comes
    /// (``check_next``).
    void take_file(const SyncedLibrary& lib, std::string machine, std::int64_t number,
                   std::string text, bool snapshot);
    /// Check the next file that came, unless one is being checked.
    void check_next();
    /// ``file`` was checked at the gate (``check_next``), against its
    /// library's member list as it was then.
    void file_checked(const Arrived& file, FileCheck checked);
    /// Write a change file to the store, its media here (or not to be
    /// waited for), or the index of ``snapshot``, when given, its parts here: each
    /// is kept once more first, and one gone is fetched again. What is written
    /// is told of though this connection closes first.
    void store_file(const SyncedLibrary& lib, const std::string& machine, std::int64_t number,
                    std::shared_ptr<const std::string> text, std::shared_ptr<const sync::SnapshotLabel> snapshot);
    /// Store each snapshot of ``uid`` that waits for no more parts, and let
    /// go of any that is of no use beside those in the store (``sync::of_use``).
    void settle_waiting(const std::string& uid);
    /// Part ``sha256`` of a snapshot came, whole: checked and written off
    /// this thread, and told of though this connection closes first.
    void part_came(const SyncedLibrary& lib, const std::string& sha256, std::string text);
    void part_checked(const std::string& uid, const std::string& sha256, const PartCheck& checked);
    /// Whether part ``sha256`` of ``uid``, ``size`` bytes, is of the size
    /// each snapshot waiting for it names. When not, it is blamed on the other
    /// end and not taken, as one not what its name says.
    bool size_as_named(const std::string& uid, const std::string& sha256, std::int64_t size);
    /// Let go of the snapshots of ``uid`` waiting for part ``sha256``: not
    /// asked of this connection again until it next says what it has
    /// (``FetchTable::Said::Missing``) or, ``ours`` (this computer could not
    /// keep the part), as ``not_taken`` says. Another connection may fetch them.
    void drop_waiting(const std::string& uid, const std::string& sha256, const Taken* ours = nullptr);
    /// Let go of the snapshots of ``uid`` waiting here ``which`` picks, and of
    /// the parts asked for only for them, each marked in ``mark`` when given:
    /// whether there were any.
    bool let_go_waiting(const std::string& uid, const std::function<bool(const Waiting&)>& which,
                        std::set<std::string>* mark);
    /// The parts asked for that no snapshot waiting here needs are let by,
    /// should they come.
    void forget_unneeded_parts(LibraryState& st);
    /// Nothing that answers what was asked, of any library, has come over
    /// this connection for ``PeerShared::unanswered_ms`` while things are
    /// asked of it: all of it, and what waits here for its media or parts, is
    /// let go of as if it had said it has not got it (media is cancelled
    /// there, and not taken as said missing), and nothing more is asked of
    /// those libraries until it next says what it has or answers late
    /// (``FetchTable::quiet``). An edition being fetched is not counted: it
    /// has a time of its own (``let_go_of_quiet_editions``). What this
    /// computer could not keep that long ago is asked for again
    /// (``FetchTable::lift_ours``). On every ``keep_alive`` tick.
    void let_go_of_unanswered();
    /// What came damaged is asked for once more: it may have been read wrong there
    /// once, and nothing says when that computer next says what it has.
    /// ``PeerShared::try_again_ms`` after, ``PeerShared::unanswered_ms`` after it came
    /// damaged again, and then twice as long each time, an hour at most: it may be a
    /// large file that is bad on that computer's disk. On every ``keep_alive`` tick.
    /// Once that computer says what it has, an entry is asked for at once, and a file
    /// ``PeerShared::unanswered_ms`` after it came damaged (``take_have``).
    void ask_damaged_again();
    /// ``name`` of ``uid`` came damaged: noted for ``ask_damaged_again``.
    void came_damaged(const std::string& uid, const std::string& name);
    /// An answer to what was asked came, or what came was checked or
    /// written: the other end is answering (``let_go_of_unanswered``).
    void heard_answer() { answered_ = shared_.now(); }
    /// Tell the link of the stores that changed since it was last told.
    void tell_stored();
    /// ``tell_stored`` once this turn of the event loop is over: what a read
    /// of the folder let be told at once is told once.
    void tell_stored_soon();
    /// Media file ``path`` is not had from this connection (``MediaIn``):
    /// ``why`` (with the path for %1) is told, it is refused (``refuse``):
    /// the other end is not asked for it again over this connection, nor
    /// sends more of it, and what waits for it is kept without it.
    void drop_media(const std::string& uid, const std::string& path, const QString& why);
    /// Media file ``path`` could not be taken, and this computer is why
    /// (``MediaIn``): ``why`` is told, and what waits for it goes on waiting.
    void media_failed(const std::string& uid, const std::string& path, const QString& why);
    /// A media file that arrived whole was put in place (``MediaIn``).
    void media_placed(const std::string& uid, const std::string& path);
    /// A piece of a change file, snapshot's index or part came.
    void take_piece(const SyncedLibrary& lib, const Incoming& in, const QByteArray& bytes);
    /// The bytes of change files, snapshots' indexes and parts arriving in
    /// pieces held here, but for ``path`` of ``uid``.
    [[nodiscard]] std::int64_t parts_held_besides(const std::string& uid, const std::string& path) const;
    /// The other end sent ``what`` of ``path`` of library ``uid``, too large
    /// to take: logged, once.
    void too_large(const std::string& uid, const std::string& path, const QString& what);
    /// Every now and then: ask a quiet connection, close a silent one, and
    /// store what has waited long enough for its media (``settle_held``).
    void keep_alive();
    /// Store what of ``uid`` waits for nothing more: its media is here, or it
    /// has waited ``PeerShared::hold_for_media_ms``.
    void settle_pending(const std::string& uid);
    /// Store what is held for its media and waits for nothing more
    /// (``settle_pending``), of every library: when the first of it has
    /// waited long enough (``hold_until_next``), and at each keep-alive tick,
    /// so a clock moved by hand (``PeerShared::clock``) is seen within one.
    void settle_held();
    /// Look again at what is held once the first of it has waited long enough.
    void hold_until_next();
    /// ``file`` is stored without what it still needs: that is owed
    /// (``PeerShared::owed_media``).
    void owe(const std::string& uid, const Pending& file);
    /// The connection is closing: store what it holds now, rather than leave it
    /// to be fetched again from a computer that may be gone for days.
    void store_held();
    /// Nothing moves over this connection: this computer or the other end
    /// paused.
    [[nodiscard]] bool halted() const noexcept { return shared_.paused || their_pause_; }
    /// The connection was halted: drop what was going out, let go of what
    /// was asked for and what waits for its media or parts, and let by what
    /// is already on its way.
    void halt();
    /// Let go of what was asked for of ``uid`` over this connection and what
    /// waits here for its media or parts, each marked in ``mark`` when given:
    /// whether there was any. What is being written is kept either way, as
    /// are a media file being put in place and an edition's part or file.
    /// ``halting``: the shared log goes on being asked for, and nothing else
    /// is kept. Else what came and is being checked is kept too.
    bool release_asked(const std::string& uid, bool halting, std::set<std::string>* mark);
    /// Let go of what was asked for of ``uid`` over this connection, and say so
    /// (``let_go``) in a moment.
    void let_go_of_asked(const std::string& uid);
    /// Whether ``name``, asked for of ``uid``, is of an edition being
    /// fetched: of a library only listed over this connection.
    [[nodiscard]] bool edition_ask(const std::string& uid, const std::string& name) const;
    /// Whether ``name`` of ``uid``, asked for, came and is being checked or
    /// written here, or put in place: it ends by itself.
    [[nodiscard]] bool in_hand(const std::string& uid, const std::string& name) const;
    /// Nothing more of ``uid`` moves over this connection, either way.
    void forget_library(const std::string& uid);
    /// The other end offered ``uid`` or has nothing of it, or this end offers it: whatever either
    /// asked of the other for it is let go of, and what was said of it
    /// there is forgotten. Asked for anew once the other end says what it has.
    /// An edition being fetched, or sent, goes on.
    void new_session(const std::string& uid);
    /// Not halted any more: ask for what is missing here.
    void go_on();
    /// How a fetch ended.
    enum class Got { Stored, Held, NotHere };
    void got(const std::string& uid, const std::string& item, Got how);
    /// Offer each library being joined here that the other end has not
    /// been offered yet.
    void offer_joining();
    [[nodiscard]] bool wants_admin_keys(const SyncedLibrary& lib);

    QSslSocket* socket_;
    const sync::Identity& me_;
    const std::vector<SyncedLibrary>& libraries_;
    PeerShared& shared_;
    FetchTable& fetches_;
    std::optional<crypto::PublicKey> expected_;
    std::vector<Joining> joining_;
    bool outgoing_ = false;
    FrameReader reader_;
    std::optional<crypto::PublicKey> key_;
    std::string machine_;
    std::string name_;
    /// Its name on the list of a library it shares (``note_name``), as it
    /// may be shown; empty until found there, and once it shares none.
    std::string listed_name_;
    QTimer keep_alive_;
    /// Fires when the first file held for its media has waited long enough.
    QTimer held_long_enough_;
    QElapsedTimer opened_;
    QElapsedTimer heard_;
    /// When something about a library last came, or what came was checked
    /// or written (``heard_answer``), by ``PeerShared::now``; kept at now
    /// while nothing is asked (``let_go_of_unanswered``).
    std::chrono::steady_clock::time_point answered_;
    /// Something was asked of the other end when last looked
    /// (``let_go_of_unanswered``): its time runs from when it was first seen.
    bool asked_ = false;
    std::uint64_t sweeps_ = 0;
    bool said_hello_ = false;
    /// The other end speaks another protocol, said why (``take_hello``): it
    /// closes once its opening is read.
    QString other_protocol_;
    std::string app_;
    std::string update_now_;
    /// How many machines' statuses are held for a list that does not name
    /// them yet, of each library.
    static constexpr std::size_t k_unlisted_statuses = 8;
    /// An edition this computer, a signage machine, is fetching: the parts
    /// still to come (with their sizes), the files still to ask for, those
    /// asked for, and those the other end has not got; and since when nothing
    /// of it came.
    struct EditionIn {
        std::string hash;
        std::map<std::string, std::int64_t> parts;
        std::vector<db::MediaDigest> files;
        std::set<std::string> asked;
        std::set<std::string> lacking;
        QElapsedTimer heard;
    };
    /// What of a library's signage goes over this connection.
    struct Signage {
        /// The Send this computer offers the other end, its signage machine:
        /// what of it is served.
        std::shared_ptr<const SentSend> offered;
        /// The edition fetched here.
        std::optional<EditionIn> in;
        /// A Send offered here before this computer's list named its sender:
        /// read again each time the library changes here
        /// (``library_changed``), as the list may name it then.
        std::optional<nlohmann::json> unlisted_send;
        /// Likewise the newest status (its number and its message) of each
        /// signage machine heard before the list named it
        /// (``k_unlisted_statuses`` at most).
        std::map<std::string, std::pair<std::int64_t, nlohmann::json>> unlisted_statuses;
        /// The newest name and update settings, and whether a check for
        /// updates was asked, that came while this machine's list could not
        /// be read: taken once it can (``read_held_setup``).
        std::optional<nlohmann::json> held_name;
        std::optional<nlohmann::json> held_settings;
        bool held_check = false;
        /// This computer's status as last told (``share_signage_status``),
        /// sealed.
        std::string told_status;
        /// The newest status passed on of each machine: its number.
        std::map<std::string, std::int64_t> passed_status;
    };
    std::map<std::string, Signage> signage_;
    /// The edition of ``uid`` being fetched; null for none.
    [[nodiscard]] EditionIn* edition_in(const std::string& uid);
    bool ready_ = false;
    bool closed_ = false;
    /// Something threw (``fail``): closed in a moment, and until then
    /// nothing more is read, nor done when the link calls.
    bool failing_ = false;
    /// Reading stopped for a file waiting to be checked: read again once it
    /// is taken up (``check_next``).
    bool waiting_for_check_ = false;
    /// Closed, with what was written still going out (``close``'s
    /// ``said_first``).
    bool flushing_ = false;
    bool their_pause_ = false;
    bool replaces_ = false;
    /// A pairing connection (``set_pairing``, or let in to pair).
    bool pairing_ = false;
    std::set<std::string> allowed_;
    /// The libraries we offered the other end (in the hello, or since).
    std::set<std::string> offered_;
    /// The invite the other end got in by, per library it let it into.
    struct Invited {
        std::string invite;
        sync::Role role = sync::Role::Viewer;
        /// The admin key that signed it.
        crypto::PublicKey admin;
        /// The machine id its join entry adds.
        std::string machine;
        /// It had run out: let in as its join was lost here, by nothing but a list that has it.
        bool ran_out = false;
    };
    std::map<std::string, Invited> invited_;
    /// The libraries taken back from the other end (``keep_sharing``) whose
    /// member list entries still go to it, for it to learn that it is off
    /// the list, or that its leave came: those here when it was taken back.
    struct ListedOnly {
        sync::MemberList list;
        /// Which take-back it is (``take_backs_``): the time it is given is
        /// its own.
        std::uint64_t taking = 0;
    };
    std::map<std::string, ListedOnly> listed_only_;
    /// The libraries shared over this connection, or offered on it (in the
    /// hello too), whose member list here could not be read when something
    /// was to be decided by it, or one of whose folders would not list for a
    /// ``have``: nothing of them is asked for or taken back meanwhile. Each
    /// with what the other end offered, or an empty object; one in
    /// ``allowed_`` is shared already and waits, any other waits to be let in.
    /// Asked again on every ``keep_alive`` tick and store change
    /// (``library_changed``). At the hello they keep no connection open
    /// (``take_hello``): a computer that shares nothing yet is not waited on.
    std::map<std::string, nlohmann::json> undecided_;
    /// Those shared while part of the list was lost here, until the whole list has
    /// been asked (``keep_sharing``): the view may hold it a moment before.
    std::set<std::string> for_the_list_;
    std::uint64_t take_backs_ = 0;
    /// Entries asked for together. What is being put holds it, whatever is asked next.
    struct EntryBatch {
        /// What they are let in by, one after the other: made as the first of them is put,
        /// on the library's worker.
        std::unique_ptr<sync::EntryGate> gate;
        /// It could not be made: the list here could not be read.
        std::atomic<bool> unread = false;
        /// One was not taken, or was missing there: those after it may rest on it.
        bool cut_off = false;
    };
    /// What is asked of the other end of a library's member list (``ask_entries``).
    struct Entries {
        /// ``entries_at_fault``.
        bool at_fault = false;
        /// Its last entries that were not here when it was asked what it has.
        std::vector<std::string> ends;
        /// Of those it named, each after all it rests on, the ones not here when last
        /// looked; the last it named; and whether it has more after that.
        std::vector<std::string> listed;
        std::string last;
        bool more = false;
        /// How many it named since it was first asked.
        std::size_t named = 0;
        /// Those asked for last.
        std::shared_ptr<EntryBatch> batch;
    };
    /// Per library: the other end's last ``have``, the media, parts and an
    /// edition's files asked for and not got, what we hold back for its media
    /// or parts, and the digests of media we expect. Entries and files asked
    /// for, and what the other end said of them and of media, are the fetch
    /// table's (``PeerShared::fetches``).
    struct LibraryState {
        std::optional<Have> their_have;
        /// It said that it says nothing of the library now.
        bool says_nothing = false;
        /// Since when it has said neither (``keep_alive``).
        std::optional<std::chrono::steady_clock::time_point> awaited_since;
        /// Since when its ``have`` is here and which computer it is is not
        /// (``unnamed``).
        std::optional<std::chrono::steady_clock::time_point> unnamed_since;
        /// What it was last told is waited for (``waits_to_say``).
        sync::FileCounts said_waits;
        /// When it was last told for that alone (``waits_changed``).
        std::optional<std::chrono::steady_clock::time_point> waits_passed_on;
        /// ``yet_to_say``.
        bool yet_to_say = false;
        /// Media, snapshots' parts, an edition's files and member list entries asked
        /// for. Whose turn an entry is, the fetch table says: another connection may have
        /// it (``pass_on_overdue_entries``).
        std::set<std::string> requested;
        /// The media files the other end says are on their way to it.
        std::set<std::string> coming_there;
        /// What it was last told is on its way here (``tell_coming``).
        std::set<std::string> told_coming;
        /// The port it takes connections on, while it asks to be introduced.
        std::optional<std::uint16_t> asks_port;
        /// Who it was told is where (``introduce``): "fingerprint address".
        std::set<std::string> told_met;
        /// Change files held for their media, at ``FetchTable::Stage::Held``.
        std::vector<Pending> pending;
        /// Snapshots let in, waiting for their parts, at
        /// ``FetchTable::Stage::Held``.
        std::vector<Waiting> waiting;
        /// The parts being checked and written (``part_came``).
        std::set<std::string> storing;
        std::map<std::string, db::MediaDigest> media_expected;
        /// Change files, snapshots' indexes and parts arriving in pieces, by
        /// item.
        std::map<std::string, std::string> in_pieces;
        /// What the member list was worked out from (``list_said``) when whether the
        /// other end may share the library was last asked (``keep_sharing``).
        std::optional<std::pair<std::vector<std::string>, std::size_t>> list_checked;
        Entries entries;
        /// What came damaged, since when, and how long after it is asked for again
        /// (``ask_damaged_again``).
        struct Damaged {
            std::chrono::steady_clock::time_point since;
            std::chrono::milliseconds wait;
        };
        std::map<std::string, Damaged> damaged;
        /// What the list let files in by then (``lets_in``).
        std::set<std::string> let_in;
        /// Why what is here could not be said (``send_have``), as last said.
        std::string unlisted;
    };
    std::map<std::string, LibraryState> state_;
    /// How fast media comes over this connection, and the bytes of it that came
    /// since it was last measured.
    Throughput in_rate_;
    std::int64_t media_bytes_in_ = 0;
    /// Change files and snapshots' indexes that came, in order, to be checked.
    /// A list: Arrived is defined in peer_internal.hpp, and only list, vector and
    /// forward_list may be declared with an incomplete type (libc++ refuses a
    /// deque).
    std::list<Arrived> arrived_;
    /// The one of them being checked (``check_next``): its library and item.
    std::optional<std::pair<std::string, std::string>> checking_;
    /// Reading is held back (``PeerShared::hold_reading``, ``may_read``): it
    /// is tried again in a moment.
    bool reading_held_ = false;
    std::unique_ptr<Incoming> incoming_;
    std::set<std::string> changed_;
    /// The libraries shared log entries came for, since last told.
    std::set<std::string> logged_;
    /// A ``tell_stored`` is on its way (``tell_stored_soon``).
    bool telling_ = false;
    /// What goes out, and the media coming in: gone before the rest, so
    /// nothing they report finds the peer half gone.
    Outbox outbox_;
    MediaIn media_in_;
};

}  // namespace seventhslide::link
