#pragma once

// The member list: who belongs to a synced library, and what each may do. It
// is the library's own signed log, kept in the store (``SyncStore::entries``):
// each computer writes entries of its own, and every computer resolves the
// same list from the union of them. Nothing here is decided by "the later
// change wins" on a record.
//
// The first entry founds the library: the founding computer, the admin key
// and the recovery key. Every later entry is signed by the computer that
// wrote it, which alone may take itself off the list or give itself a new
// name, and, for admin work, by the admin key: a computer joining by an
// invite (signed by the admin key when the invite was made, so nobody need
// be online), an invite made or withdrawn, a role changed, a viewer given
// the locked admin key or not, a computer removed, the size limit set, the
// recovery key replaced, or the admin key replaced: by the old admin key (a
// new password; the recovery code stands) or by the recovery key, which may
// sign nothing else (a forgotten password; the code is spent, and a new one is
// made).
//
// **An entry is named by its digest** (``EntryName``), the SHA-256 of what its
// writer signed. A computer numbers its entries too, but one whose disk was
// put back from an old copy writes a number again: both are entries, and
// nothing goes by which of the two came first.
//
// **Before and after are facts, not claims.** Each entry names the last ones its
// writer had when it wrote it (``seen``, by digest): those that no other it had
// names, its own last one among them or under them. All that those rest on it
// had too: that is what it **had seen**, the same on every computer that has the
// entry, as nobody can name one not written yet. A store takes an entry in only
// once all that it had seen is here (``EntryGate``), but for this computer's own
// join, so the list is worked out from what is whole. Where an entry was lost
// from the disk the list is not told until that has come again, or a person
// goes on without it (``MemberList::lost``, ``set_aside_lost``).
//
// Those that count have their effect in an order where each comes after
// everything it had seen. Of two of which neither had seen the other, the one
// whose longest chain of entries, each seen by the next, is shorter comes first,
// then the one of the lower machine id, number and digest: that only has every
// computer take them alike. Of two size limits, roles of a computer or recovery
// codes given so, all of which count, the one placed later holds.
//
// **Two entries are made apart unless the writer of one had the other in force:**
// had seen it, and it counted by their list.
//
// **What was made apart from a change of authority, with what it ends, does not
// count, if the change does.** A removed laptop, or whoever kept an old
// password, could else slip an entry in by claiming to have written it earlier,
// or to have seen the change cancelled: only the entries say what came first, and
// they are the same whether that claim is honest. The cost is that what somebody
// did in good faith just then, not having heard, is undone too, and said so
// (``Members::refused``).
//
// The changes of authority are entries themselves, so they may cancel each
// other. What counts follows from four rules, the same on every computer:
//
// 1. *An entry counts only if it counts by the list its writer had:* that of the
//    entries it had seen, worked out by these same rules. That is a fact of the
//    entry: nothing that it had not seen changes it. So what an admin did
//    counts though it was made a viewer meanwhile, and what a viewer did as an admin
//    does not though it was made an editor meanwhile. Nor does work signed with a
//    password or a code its writer had not seen given, or about a machine id it had
//    not seen come in: anybody can work out the one a computer will move to. A role,
//    or the admin key given or taken, is for a computer on that list; a removal is
//    for any that had come in, off it already or not.
// 2. *A change of authority that counts cancels what was made apart from it with what
//    it ends, but never a change of a stronger kind.* The kinds, the strongest first: a use of
//    a sure recovery code, which ends every recovery key and every admin key; a use of
//    any other, which ends the same; a removal, which ends its computer, under each
//    machine id it had or has moved on to, on the list still or not; a withdrawal, which
//    ends its invite; a new password, which ends every admin key (what is signed with the
//    one it gives had it in force). A new recovery code cancels nothing, as only the uses
//    of one are made with a recovery key. Of two of a kind that cancel each
//    other, the one whose computer joined under the lower machine id is the stronger,
//    whichever it has moved on to; of two of one computer's, the one placed later. The
//    stronger wins. But a removal cancels no removal that its writer had seen.
//    Removals alone can cancel each other in a ring: going from each to the strongest that
//    cancels it, and on, some lead back to where they began. The ring with the strongest
//    of those is broken first: its weakest is refused, and the rest is gone through anew.
//    So what an admin does who has every entry counts, and nothing else comes to count by
//    it, or no longer does.
//    An entry is made with its writer's computer; admin work with an admin key too, but
//    a use of a code with a recovery key instead; a join with its invite too, and the
//    admin key that signed that.
//    A code is sure if the founding gave it, or a use of a sure code did, whether that
//    use counts or not, and is so though others say that they gave that code: whoever
//    kept an old password could else give a code of their own as if before, use it, and
//    win by the machine id.
// 3. *What takes a machine id off the list takes off with it each that its computer
//    moves on to from there.* That is a removal, a leave, or a join again that had seen
//    the id, as its invite had. Whoever left or was removed could else come back by a
//    move as if before. Only a join again leaves one on the list: an id moved on to that
//    it had seen and its invite had not, unless another join by that invite takes it off.
//    A leave or a join takes the place alone: what
//    was written under those ids, not having seen it, counts, admin work too, or whoever
//    changed the password could undo that by leaving as if before.
//    An id off the list from its start has no files that count by the list.
// 4. *An entry names all that its writer had* (``Members::ends``), also what did
//    not count, or is of a computer never let on the list: that may have decided
//    what counts.
//
// **An entry that counts by rule 1 and is not cancelled counts, whether its writer is
// on the list in the end or not.** One other than a removal, about a computer never
// let on the list, its join cancelled, has no effect, and that is said as for one
// refused. So whoever was removed by a computer that is off the list itself, or that
// was given the admin key by an entry since cancelled, stays removed: an admin sees
// it, and lets them in again.
//
// **Who is kept out for sure.** Whoever knows no password and no recovery code: by a
// removal, that counts, of each machine id they joined under, those off the list
// already too (``MemberLog::remove`` writes them all: a join that took one off may be
// cancelled), but for an invite they hold that is not withdrawn. The removal
// withdraws those the admin's computer knew them to have used; one not used, or that
// it had not heard of, is the admin's to withdraw. Whoever knew passwords, and no
// sure recovery code: by a use of a sure recovery code that counts and then the
// removal, as above, of each computer they have on the list, in that order. A code
// given with a password is as sure as that, and so is what comes down from it. Whoever
// knows the password while they are a member can give a new code: once that counts,
// the sure one is ended, and none is left (``Members::recovery_sure``). Whoever knew
// an earlier sure code can use it as if before, and no rule tells that from an honest
// use.
//
// **To be sure, remove a computer, don't make it a viewer.** One made a viewer is an
// editor again where a new password made apart from that cancels it, or where the join
// it was made one under is cancelled and it was an editor before that join.
//
// **A new password alone does not stop a removal, or the withdrawal of an invite,**
// made apart from it, signed with the one before: whoever was shut out by either stays
// out. It cancels whatever else was signed so. A use of the recovery code cancels all
// that was signed with a password, if made apart from it. A removal in force on its
// user's list stays, and so does the number of files it says: whoever it removed is
// let in again. Of two uses made apart one is cancelled, and a removal made after that
// one falls with it.
//
// **An invite admits one computer.** A join on an invite an earlier join used
// (one it had seen) is refused, whether that one counts or not. Anyone holding
// a copy of the code can still join with it, also after it was used, by
// writing a join that says it had not seen that use: each such computer is on
// the list beside the first, under a machine id of its own, for an admin to
// remove. Changing the admin password ends every code made before it: a join
// on one of them made apart from the change is cancelled, as anything signed
// with a key the change ended is. The app keeps no code once it has joined by
// it. An invite's expiry is checked when the joining computer is let in (by
// the computer letting it in, by its own clock), not here: the time an entry
// gives is its writer's say. Whoever holds an invite's code joins by it, as
// the role it names, whatever the list says of the key joining. So
// removing a computer, or making it a viewer, withdraws with it the invites
// that computer joined by: their codes bring nobody back beside what the admin
// did. One it may hold and has not used is the admin's to withdraw.
//
// **A machine id is worked out, not chosen**, but for the founding computer's.
// A computer joins under the one its invite gives its key (``joined_id``) and
// moves to the one that follows the id it leaves (``moved_id``); its first
// entry says so, and any other that founds, joins or moves adds no computer
// (``detail::added_by``). So nobody writes under somebody else's id, an id is
// moved from to one other only, and a computer that joins again writes under
// numbers it never wrote under before, unless it is by the same invite. Whether
// an id is a computer's is the same wherever the entries are, whatever counts:
// one whose join or move does not count is not on the list, but its key is
// known (``Members::never_on``). A join that had seen another on its invite
// adds none, and neither does one that is signed with no admin key the list was
// given.
//
// More than one entry may add an id, by a computer put back from an old copy
// of its disk before it wrote the first. *A machine id has come in for an entry if
// that had seen any entry that adds it. It comes in on the list if any of those counts:
// as the first placed of those that count says, but where the first of all that add it
// is placed, whether that one counts or not.* So whatever is written about it comes
// after that.
//
// A join takes the computer's id on the list that it and its invite saw join
// (the invite's ``seen``, which the admin key signed) off it: from then on,
// what was written under that id counts as it did, but for an entry whose
// writer had the join in force, and its change files count as far as the
// invite's maker had them (``Invite::files``): none of an id they had not seen
// come in. An id one of the two had not seen join stays on the list beside the
// new one, the same on every computer, as an earlier entry for an admin to remove
// (``Members::earlier_entry``).
//
// **A computer may move** to another machine id (``MemberLog::move``), with no
// password: it carries on in the place of its own on the list, as that one,
// which it takes off the list as a leave would. It needs no more say than a
// leave does, and gains none: what an admin did to the id it left holds for the
// one it moved to, whichever was placed first. A computer removed while it was
// away stays removed (rule 2), and one that had left, or joined again, stays
// off the list under the id it moved to (rule 3): a copy of a library that goes
// on, not having heard of that, is to be invited again.
//
// **An invite made is said on the list**, without its secret: its id, role and
// expiry, for every member to show it waiting, to reach out with it where
// someone said the computer joining is, and for an admin to withdraw it.
//
// **An invite names the latest entries its maker had, passing over those that
// say an invite, a name or addresses** to what those rest on: they decide
// nothing of who is on the list, and its join would wait for them where the
// computer that wrote them has not passed them on. Where that would be
// ``k_most_seen`` or more, it names the latest as they are. It never names the
// one that says it was made: a join placed before that leaves it used, not
// waiting. A withdrawal lets no computer in by the invite from then on, and
// cancels a join by it made apart from the withdrawal: whoever withdrew it had
// not that computer on their list.
//
// **An invite's secret stays with whoever was given it.** An invite names a
// one-time key (``Invite::proof``) the admin key signed; the secret half is
// only in the code pasted (``invite_code``). A join entry is signed with it
// as well as by the computer joining, and that covers the machine and key the
// entry adds. So the entry can be passed around, and the signed invite in it
// read by every member, and neither lets anyone else join. An invite without
// a proof is refused, and so is any join on it.
//
// **An invite names the library's founding entry**, by its digest
// (``Invite::founding``), and the computer joining lets in no other while its
// list is not founded (``EntryGate``): no computer it joins through can found
// another library under the same uid for it.
//
// **How many of its change files count** goes with a computer
// (``Member::files_kept``). An editor's all do, if it was never an editor
// before. One made an editor again keeps the count it had, as others may have
// dropped what was past it, and moves (``Member::to_move``); an "editor" entry
// that was cancelled is such a time too, unless it had seen the one that
// counts. An editor that leaves or moves says itself how many it had. That holds
// as if before too: one made a viewer can still say so for the time it was an
// editor, and no more files count than that admin had. Of one removed none do. An
// admin's entry that removes a computer or makes it a viewer says what the
// admin's computer had of everybody's (``held``), and holds to that what it had
// seen others say of the computer it is about, and that one of others
// (``Members::claimed``). Each removal of a computer that counts holds its files to
// what that admin had, also of one that had left by its own word: whoever left, or
// removed it with a password since ended, may have said any number, and it writes on
// up to that until an admin removes it. The count is of numbers, not of what the
// files say: of a computer that wrote a number again after its disk was put back,
// others may have taken in the one file or the other, and no list mends that. That
// computer is to join again.
//
// A computer's name entry may carry its picture (``Picture``), shown beside
// what it says and does in the shared log: a later name entry without one
// takes it away. A picture that is not one is no picture; it refuses nothing.
// A name that is not one a computer may go by (``is_computer_name``: control
// characters, or too long) is refused in a name entry; in the entry a
// computer joins, founds or moves by, it is no name, and the entry stands.
//
// A member may also say where it takes connections (``set_addresses``), no
// password needed, as for its name: an invite names every member that has, for
// the computer joining to join through, and every member reaches the others
// there. The key is checked wherever a computer connects, so what a member
// says gets it only a computer's attempts.
//
// A computer always on, which keeps a library for the others, is a viewer
// unless it is wanted to edit: its key, the one most exposed, then changes
// nothing.
//
// **A signage machine** (``Role::Signage``) is a member only to be sent
// signage programs, and to know who may send them: it holds nothing of the
// library, writes nothing to it, may hold no admin key and do no admin
// work, and is a signage machine for good (no role changes to or from it).
// Its change files, snapshots and shared log entries are refused, whoever
// built on them. What each role may do is asked by name (``holds_library``
// and the questions beside it), so a role added later is weighed at every
// place one is.
//
// Refused entries are kept with the reason, for the operator.
//
// Seam: the crypto module, nlohmann/json; Qt Core for the clock.

#include "seventhslide/crypto/password_box.hpp"
#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::sync {

/// The entries' format. An entry of another format is refused.
inline constexpr int k_member_format = 6;
/// The form of an invite. An earlier SeventhSlide's names none. Raised together with
/// ``k_member_format``, as a join entry carries its invite.
inline constexpr int k_invite_format = 1;

enum class Role { Editor, Viewer, Signage };

[[nodiscard]] std::string_view role_name(Role role);
[[nodiscard]] std::optional<Role> role_from_name(std::string_view name);

// What each role may do. Each is a ``switch`` over every role, so a role
// added later is weighed in each.

/// Whether a computer of ``role`` may hold a copy of the locked admin key:
/// an editor always does, a viewer when given one (``set_key_holder``).
[[nodiscard]] bool may_hold_admin_key(Role role);
/// Whether a computer of ``role`` edits: its change files count, every one,
/// while it has the role. A viewer's count up to those it wrote as an
/// editor (``Member::files_kept``).
[[nodiscard]] bool edits(Role role);
/// Whether a computer of ``role`` writes snapshots and shared log entries.
[[nodiscard]] bool writes_snapshots(Role role);
/// Whether a computer of ``role`` holds the library: its store and media,
/// and change files of its own.
[[nodiscard]] bool holds_library(Role role);
/// Whether a computer of ``role`` may send a program to a signage machine.
[[nodiscard]] bool may_send_to_signage(Role role);
/// Whether a role may be changed from ``from`` to ``to``: between editor and
/// viewer, never to or from a signage machine.
[[nodiscard]] bool role_may_change(Role from, Role to);

/// Every change file of a computer counts.
inline constexpr std::int64_t k_all_files = std::numeric_limits<std::int64_t>::max();

/// The machine id a computer with ``key`` joins under, by an invite with the
/// one-time key ``proof``.
[[nodiscard]] std::string joined_id(const crypto::PublicKey& proof, const crypto::PublicKey& key);
/// The machine id a computer with ``key`` moves to from ``from``.
[[nodiscard]] std::string moved_id(std::string_view from, const crypto::PublicKey& key);

/// An invite made, as the list says it (``MemberLog::invite``): not the
/// invite itself, which only whoever was given the code has.
struct InviteMade {
    std::string id;
    Role role = Role::Editor;
    /// ISO 8601, UTC: when it runs out.
    std::string expires;
    /// The computer that made it.
    std::string made_by;

    friend bool operator==(const InviteMade&, const InviteMade&) = default;
};

/// A computer's picture: a glyph on a colour, or an image of its own; none
/// (empty) for its initials.
struct Picture {
    /// A glyph's name, as the app names them ("song").
    std::string glyph;
    /// "#rrggbb".
    std::string colour;
    /// A PNG, in base64, no larger than ``k_largest_picture``.
    std::string image;

    [[nodiscard]] bool empty() const noexcept { return glyph.empty() && image.empty(); }
    friend bool operator==(const Picture&, const Picture&) = default;
};
/// The most base64 a picture's image takes.
inline constexpr std::size_t k_largest_picture = 48 * 1024;

/// The most a member list entry may be, as stored: a name entry, with its
/// picture; any other. Every computer keeps every entry for good. A member may
/// write as many entries of its own name, picture and addresses as it likes,
/// each small and quick to resolve: an admin removes a computer that writes
/// too many. The entries one names are few (below), 67 bytes each. What grows,
/// as computers join again and move, is what an invite says of the files its
/// maker had (``files``), and an entry removing a computer or making it a viewer
/// (``held``): about 45 bytes for each computer the list has had, so there is
/// room for thousands.
///
/// No later format may take less: an entry that a computer refuses for its size
/// it never has, nor any that rests on it.
inline constexpr std::size_t k_largest_name_entry = k_largest_picture + 64 * 1024;
inline constexpr std::size_t k_largest_member_entry = 256 * 1024;

/// The kind of an entry that says only what it names, and the most it names; the most
/// any other entry names, an invite fewer. Whoever has more to name writes such entries
/// first: a join says its invite's names twice, and is to fit in a connection's first
/// message. No later format may name fewer, for the same reason.
inline constexpr std::string_view k_seen_kind = "seen";
inline constexpr std::size_t k_most_seen_by_seen = 1000;
inline constexpr std::size_t k_most_seen = 100;

/// An entry that says ``body``, signed by its computer (``k_signed_as_computer``) and the
/// others of ``signers``, as a store keeps it.
[[nodiscard]] std::string
seal_entry(nlohmann::json body, const std::vector<std::pair<std::string_view, const crypto::SigningKey*>>& signers);
/// What names the entry ``text``, whatever else is wrong with it. Throws
/// ``std::runtime_error`` for what is none.
[[nodiscard]] EntryName entry_name(std::string_view text);

[[nodiscard]] nlohmann::json picture_to_json(const Picture& picture);
/// ``j`` as a picture; none for anything that is not one.
[[nodiscard]] Picture picture_from_json(const nlohmann::json& j);

struct Member {
    std::string machine;
    crypto::PublicKey key;
    std::string name;
    Picture picture;
    Role role = Role::Editor;
    /// Where it takes connections, "host:port" each (``parse_address``).
    std::vector<std::string> addresses;
    /// Off the list, for good: it left, an admin removed it, or its computer
    /// joined again, or moved, under another machine id. It stays for the
    /// files it wrote.
    bool removed = false;
    /// How many of its change files count, from the first: all for an editor
    /// (but ``to_move``); for a viewer or one off the list, those the computer
    /// that made it so had (and any later ones another computer's files were
    /// made on top of: ``Vouches``).
    std::int64_t files_kept = k_all_files;
    /// A viewer given a copy of the locked admin key (``set_key_holder``),
    /// for admin work with the password on that computer. An editor always
    /// has one (``has_admin_key``). Taking it away stops only what is sent
    /// from then on.
    bool holds_admin_key = false;
    /// Whether it has ever been an editor. A viewer that has may hold edits
    /// made then, which go in its change files and count if it is made an
    /// editor again; one that has not has nothing of its own.
    bool has_edited = false;
    /// When it joined (founded the library, for the first computer), as its
    /// own clock wrote it in that entry (``now_utc``'s form); empty when the
    /// entry does not say.
    std::string joined;
    /// The first computer: it founded the library, rather than joining it.
    bool founded = false;
    /// The id of the invite it joined by, under this machine id or one it
    /// moved on from; empty for the first computer.
    std::string invite;

    /// The machine id its computer founded the library or joined it under; it has
    /// moved to this one if it is another.
    std::string joined_as;

    /// Whether it holds a copy of the locked admin key now: an editor, or a
    /// viewer given one; not removed.
    [[nodiscard]] bool has_admin_key() const;
    /// Whether it is an editor again, some of whose change files do not count:
    /// what it writes from now on counts once it has moved to another id
    /// (``MemberLog::move``).
    [[nodiscard]] bool to_move() const;

    friend bool operator==(const Member&, const Member&) = default;
};

/// The list as it stands: what the entries resolve to.
struct Members {
    /// What an admin's entry removing a computer, or making it a viewer, holds
    /// the counts of change files to that it had seen (``claimed``).
    struct Limit {
        /// How many files of each computer the admin's computer had.
        std::map<std::string, std::int64_t> held;
        /// The computer it is about: that id, those it moved from and to.
        std::set<std::string> about;
        /// The editors on the list, the entry applied.
        std::set<std::string> editors;
        /// How many files of every other one the list counted.
        std::map<std::string, std::int64_t> counted;

        friend bool operator==(const Limit&, const Limit&) = default;
    };
    /// A computer never let on the list, by an entry that was genuine and did
    /// not count.
    struct Known {
        crypto::PublicKey key;
        /// It joined to hold the library, not as a signage machine.
        bool holds_library = true;
        /// As ``Member`` has them.
        std::string invite;
        std::string joined_as;

        friend bool operator==(const Known&, const Known&) = default;
    };

    std::string library;
    /// The admin key, once the library is founded.
    std::optional<crypto::PublicKey> admin;
    std::optional<crypto::PublicKey> recovery;
    /// Whether the founding gave that recovery key, or a use of one it or such a
    /// use gave: by a use of it, then a removal, whoever knew only passwords is
    /// kept out.
    bool recovery_sure = false;
    /// In bytes; 0 for none.
    std::int64_t size_limit = 0;
    /// By machine id, those off the list too.
    std::map<std::string, Member> members;
    /// The entries here that no other names, by digest, but those that wait: with
    /// all they rest on, every entry the list comes from. What a new entry names.
    std::vector<std::string> ends;

    struct Refused {
        EntryName entry;
        std::string why;
    };
    std::vector<Refused> refused;
    /// By machine id. The list counts none of their files, but an editor may
    /// have built on some before it heard (``Vouches``).
    std::map<std::string, Known> never_on;
    /// In the order of their entries. Shared by the copies of a list, as each
    /// names every computer.
    std::vector<std::shared_ptr<const Limit>> limits;
    /// Entries that rest on one not here: this computer's own join until the others'
    /// have come, or what rests on one that was lost (``MemberList::now``).
    std::vector<EntryName> waiting;
    /// The ids of the invites a computer has joined by. Such an invite lets
    /// in no other computer: not a code seen since, in a chat or a photo.
    std::set<std::string> invites_used;
    /// The invites made and neither used nor withdrawn, by id, since the admin
    /// key last changed (one signed with an earlier key admits no one). Those
    /// run out too, as the list goes by no clock (``waiting_invites``).
    std::map<std::string, InviteMade> invites;
    /// The ids of the invites withdrawn. Such an invite lets in no computer.
    std::set<std::string> invites_withdrawn;
    /// What names the founding entry (``EntryName::digest``), as an invite does
    /// (``Invite::founding``); empty before it is founded.
    std::string founding;

    [[nodiscard]] bool founded() const noexcept { return admin.has_value(); }
    [[nodiscard]] const Member* find(std::string_view machine) const;
    /// How many of ``machine``'s change files count by the list alone:
    /// ``Member::files_kept`` of one that holds the library, else 0.
    [[nodiscard]] std::int64_t counted(std::string_view machine) const;
    /// Whether ``machine``'s change file ``sequence`` is one of them.
    [[nodiscard]] bool may_have_written(std::string_view machine, std::int64_t sequence) const;
    /// How many of ``about``'s change files ``by``'s file ``at`` vouches for,
    /// which says ``count``: for each of ``limits``, no more than the admin's
    /// computer had of them where
    /// - the limit is about ``about``, and that computer had the file;
    /// - the limit is about ``about``, and it lacked the file, but the list
    ///   counted it then, and ``by`` was no editor;
    /// - the limit is about ``by``, that computer had the file, and ``about``
    ///   was no editor.
    [[nodiscard]] std::int64_t claimed(std::string_view about, std::string_view by, std::int64_t at,
                                       std::int64_t count) const;
    /// The members on the list whose key is ``key``: one machine id, or more
    /// where the computer joined again by an invite that had not seen it
    /// join, or says it had not itself (``MemberLog::join``); none when it is not on it.
    [[nodiscard]] std::vector<const Member*> on_list(const crypto::PublicKey& key) const;
    /// Whether ``member``, on the list, is an earlier entry of a computer on
    /// it under another machine id it joined by later (by its own clock):
    /// the one to remove.
    [[nodiscard]] bool earlier_entry(const Member& member) const;
    /// Whether ``machine`` may write snapshots and shared log entries: an
    /// editor, not removed.
    [[nodiscard]] bool may_write(std::string_view machine) const;
    /// Whether ``machine`` is turned away: off the list, or never let on it,
    /// an entry of its own refused or cancelled (a join or a move a removal
    /// cancelled, a move from an id its computer had left). One whose join
    /// waits for an entry not here yet is not.
    [[nodiscard]] bool turned_away(std::string_view machine) const;
    /// Whether ``machine`` is known here (``key_of``) and holds the library:
    /// not a signage machine. Removed or not.
    [[nodiscard]] bool holds_library(std::string_view machine) const;
    /// The key ``machine`` signs with: a member's, on the list or off it, or
    /// one's never let on it (``never_on``); null when none is known here.
    [[nodiscard]] const crypto::PublicKey* key_of(std::string_view machine) const;
};

/// The machine ids the computer with ``key`` has had in a library it joined or
/// founded as ``first``, by its own moves in ``list``, those that do not count
/// too: the one it has now last.
[[nodiscard]] std::vector<std::string> ids_of(const Members& list, std::string first, const crypto::PublicKey& key);

/// An address as the member list keeps one: "host:port", or
/// "[v6 address]:port".
struct HostPort {
    std::string host;
    std::uint16_t port = 0;

    friend bool operator==(const HostPort&, const HostPort&) = default;
};
[[nodiscard]] std::optional<HostPort> parse_address(std::string_view address);
/// The most addresses one computer gives.
inline constexpr std::size_t k_most_addresses = 16;

/// A computer as an invite names it: enough to reach it and know it.
struct ComputerAddress {
    std::string machine;
    crypto::PublicKey key;
    std::vector<std::string> addresses;

    friend bool operator==(const ComputerAddress&, const ComputerAddress&) = default;
};

/// What an invite says. Signed by the admin key, it is the secret itself:
/// whoever has it may join once as ``role``, until it expires.
struct Invite {
    std::string library;
    Role role = Role::Editor;
    /// ISO 8601, UTC: "2026-11-01T00:00:00Z".
    std::string expires;
    /// Random, so two invites are told apart.
    std::string id;
    /// The members that take connections, to join through.
    std::vector<ComputerAddress> through;
    /// The latest entries that the computer that made it had, as ``MemberLog::invite``
    /// names them: the join entry names them too, so it comes after all of them,
    /// wherever the joining computer's id falls among the others', and is judged by
    /// the admin key that signed the invite.
    std::vector<std::string> seen;
    /// How many change files of each computer the one that made it had, by
    /// its state: a join by it that takes a machine id off the list keeps that
    /// many of its files.
    std::map<std::string, std::int64_t> files;
    /// What the library is called on the computer that made it, for the
    /// one joining to call it too.
    std::string name;
    /// The computer that made it, and where it takes connections: one to
    /// join through when no member publishes an address, on the church
    /// network.
    std::optional<ComputerAddress> from;
    /// The public half of the one-time key whose secret half is in the code
    /// pasted, and only there. Set by ``invite_code``.
    crypto::PublicKey proof;
    /// The library's founding entry (``Members::founding``): the only one
    /// the computer joining lets in (``EntryGate``), so no computer it joins
    /// through can found another library under its uid.
    std::string founding;

    [[nodiscard]] nlohmann::json to_json() const;
    /// Throws ``std::invalid_argument`` for anything but an invite.
    [[nodiscard]] static Invite from_json(const nlohmann::json& j);

    friend bool operator==(const Invite&, const Invite&) = default;
};

/// An invite as it was signed: the invite, the admin key that signed it
/// (checked against the list when the join entry is resolved), and the
/// signed text itself, which the join entry carries as it is.
struct SignedInvite {
    Invite invite;
    crypto::PublicKey admin;
    std::string sealed;
    /// The one-time key (``Invite::proof``), when this came from the code
    /// pasted; none when it came from a join entry.
    std::optional<crypto::SigningKey> secret;
    /// The join entry it came from (``own_invite``, ``proved_invite``).
    std::string entry;
};

/// ``invite``, with a new one-time key, signed by ``admin``, as the code to
/// paste or scan.
[[nodiscard]] std::string invite_code(Invite invite, const crypto::SigningKey& admin);
/// A code to paste, or the signed text a join entry carries. Throws
/// ``std::runtime_error`` for anything but a signed invite.
[[nodiscard]] SignedInvite read_invite(std::string_view code);
/// The invite in the join entry ``entry``, its proof not looked at. Throws
/// ``std::runtime_error`` for anything but a join entry.
[[nodiscard]] SignedInvite join_entry_invite(std::string_view entry);
/// The invite to ``library`` that the join entry ``entry`` proves the computer
/// with key ``computer`` holds; none when it does not. The entry is how a
/// computer not on the list yet shows it was invited: it can be seen by anyone
/// and gets no other computer in.
[[nodiscard]] std::optional<SignedInvite> proved_invite(std::string_view entry, std::string_view library,
                                                        const crypto::PublicKey& computer);

/// A library's member list as a store has it now, or why it cannot be read
/// now (a folder that will not list, an entry that will not read or was lost):
/// never an empty list, or an earlier one, in place of one that cannot be read.
/// Cheap to ask again: an entry is read and checked once, and the list resolved
/// again only when entries came or went (``SyncStore::member_cache``); nothing
/// need keep it.
///
/// While it cannot be read, nothing is decided anew by it, and every caller
/// goes by one of these, stated here once:
/// - **Decide** (let files go, a role or holds-only setting, take a library
///   back from a computer, write to the list, leave, a mark kept on
///   disk): only by ``now()``; while that is none, it is not done now, what
///   was decided stands, and the next read that can be made decides.
/// - **Let in** (a file at the gate, a library shared anew, a join, an
///   introduction): not yet, asked again once the list can be read.
/// - **Show and reach** (names, the Sync page, status, whom to dial):
///   ``known()``, with ``unreadable()`` shown beside it.
/// - **Anything left?** (is something coming, lacking, joining): no, for that
///   library; its problem says why it is not in step.
/// A library's own thread syncs nothing while its list cannot be read
/// (``link::LibrarySync``), and tries again. While an entry is lost (``lost``)
/// the member list alone goes between computers, until that has come again.
class MemberList {
public:
    /// The list as one read of the store found it (``now``).
    class Read;

    /// The list as read now; none while it cannot be read. What decides
    /// anything goes by this alone, and what decides by the entries takes it
    /// (``own_invite``, ``joined_here``, ``came_in_here``).
    [[nodiscard]] const Read* now() const noexcept;
    /// As ``now``, but where entries are lost too: the list as it was before them. For
    /// having them again: whom to ask, and as whom.
    [[nodiscard]] const Read* but_for_lost() const noexcept;
    /// Whether the list cannot be told for an entry that is damaged here, or gone,
    /// though others rest on it. One that is gone, and that a join alone names, is not
    /// known to be: a computer's own join is here before what it names. It comes again
    /// as any does that is not here.
    [[nodiscard]] bool lost() const noexcept { return lost_; }
    /// The list read now, as far as it can be told, else the last read through the same
    /// store, else an empty list, not founded: for showing, naming and reaching.
    [[nodiscard]] const Members& known() const noexcept;

    /// The entries here, counted or not, that rest on none that is not here, by those
    /// of them that no other names. Whoever has these has them all.
    [[nodiscard]] const std::vector<std::string>& ends() const noexcept;
    /// Whether the entry named ``digest`` is one of them.
    [[nodiscard]] bool has(const std::string& digest) const;
    /// What names that one; none when it is not one of them.
    [[nodiscard]] std::optional<EntryName> name_of(const std::string& digest) const;
    /// The last ``most`` of them, each after all it rests on.
    [[nodiscard]] std::vector<std::string> latest(std::size_t most) const;
    /// How many are here, with all they rest on.
    [[nodiscard]] std::size_t size() const;
    /// Those that whoever has ``theirs`` may lack, each after all it rests on.
    [[nodiscard]] std::vector<EntryName> beyond(const std::vector<std::string>& theirs) const;
    /// The last of each machine id of the computer with ``key``: those that no other of
    /// that id names.
    [[nodiscard]] std::vector<std::string> last_of(const crypto::PublicKey& key) const;
    /// Whether the computer with ``key`` wrote an entry here that rests on a lost one: it
    /// had that.
    [[nodiscard]] bool had_lost(const crypto::PublicKey& key) const;
    /// Whether ``entry``, one as it was written, is lost here: damaged, or not there though
    /// another rests on it.
    [[nodiscard]] bool lacks(std::string_view entry) const;
    /// Why it cannot be read now, in words for people naming the folder or
    /// file; empty when it can.
    [[nodiscard]] const std::string& unreadable() const noexcept { return why_; }

    /// ``last`` as it was known, not to be decided by now, for ``why``: what
    /// a fault in reading the list, past what ``member_list`` answers, comes
    /// to for whoever reads it.
    [[nodiscard]] static MemberList cannot_read(const MemberList& last, std::string why);

private:
    friend MemberList member_list(SyncStore& store, std::string_view library);
    std::shared_ptr<const Read> read_;
    /// ``read_`` is what is there now.
    bool now_ = false;
    bool lost_ = false;
    std::string why_;
};

namespace detail {
class MemberEntries;
}  // namespace detail

/// The list one read of a store found, and the entries it was worked out from.
/// ``MemberList::now`` gives one that is whole: what decides by it cannot go by
/// a list read before.
class MemberList::Read : public Members {
private:
    friend class MemberList;
    friend MemberList member_list(SyncStore& store, std::string_view library);
    friend std::optional<SignedInvite> own_invite(const Read& list, std::string_view machine);
    friend bool joined_here(const Read& list, std::string_view machine);
    friend std::string called_itself(const Read& list, std::string_view machine);
    friend bool came_in_here(const Read& list, std::string_view machine);
    friend class MemberLog;
    Read() = default;

    /// Those that could be read as entries, the ones that wait too.
    std::shared_ptr<const detail::MemberEntries> entries_;
    /// The computers whose first entry is here, damaged or not.
    std::set<std::string> came_in_;
};

/// The member list of ``library`` in ``store``, or why it cannot be read
/// now. Never throws ``StoreUnreadable``: that is the answer it gives. Any
/// other exception is a fault here, and goes on.
[[nodiscard]] MemberList member_list(SyncStore& store, std::string_view library);
/// An entry let go of (``set_aside_lost``).
struct LetGo {
    /// Its kind ("remove", "withdraw", ...); empty for a damaged one, of which no more
    /// can be told than whose it was.
    std::string kind;
    /// The machine id of the computer that wrote it.
    std::string by;
    /// The machine id it was about (of a computer removed, say; the one before of a
    /// computer that moved, on the list again), or the invite's; for any other, that of
    /// its writer.
    std::string about;

    friend bool operator==(const LetGo&, const LetGo&) = default;
};
/// Goes on without what is lost (``MemberList::lost``): sets that and what rests on it
/// aside. For a person to decide, who is to be asked whether another computer may still
/// have it, and told what went, as is said here. What each of them did is undone until a
/// computer that has it comes: whoever it removed is a member again, an invite it withdrew
/// lets in again, and the password or the role before it holds. Files taken in here by that
/// meanwhile stay. Of an entry gone, file and all, nothing can be said, so there may have
/// been more. None, and nothing is set aside, where that would
/// leave this computer, ``machine``, no place of its own here: its first entry is lost, or
/// the founding, and it is to join again by a new invite. Nothing either where nothing is
/// lost. Throws ``StoreUnreadable``.
std::optional<std::vector<LetGo>> set_aside_lost(SyncStore& store, std::string_view library,
                                                 std::string_view machine);
/// The list now: ``member_list``'s ``now()``. Throws ``StoreUnreadable``
/// while it cannot be read: for work that reports what it could not do
/// (writing to the list, on the library's own thread).
[[nodiscard]] Members read_members(SyncStore& store, std::string_view library);

/// The invite computer ``machine`` joined the library by, from its own join
/// entry among those ``list`` was read from: what to reach the library through
/// (the members it names, the computer that made it) until the library's own
/// list has come. None when ``machine`` wrote no join entry there. Reads no
/// file.
[[nodiscard]] std::optional<SignedInvite> own_invite(const MemberList::Read& list, std::string_view machine);
/// What computer ``machine`` called itself last in the entries it wrote among those
/// ``list`` was read from, counted or not; empty when it did not. Reads no file.
[[nodiscard]] std::string called_itself(const MemberList::Read& list, std::string_view machine);
/// Whether computer ``machine`` joined the library rather than founding it:
/// it wrote a join entry, or moved to it from another id (where it had
/// founded or joined it), whether or not that counts by today's rules (an
/// invite from before invites had to prove themselves does not).
[[nodiscard]] bool joined_here(const MemberList::Read& list, std::string_view machine);
/// Whether computer ``machine`` made the library here rather than joined it
/// (``joined_here``); none while ``list`` cannot be read now, when it is not
/// known.
[[nodiscard]] std::optional<bool> made_here(const MemberList& list, std::string_view machine);
/// Whether computer ``machine`` founded the library, joined it or moved to it
/// here: its own entry doing so is there, counted or not, damaged or not. A copy of
/// the library from before then is no place for it to write.
[[nodiscard]] bool came_in_here(const MemberList::Read& list, std::string_view machine);
/// Whether ``invite`` has run out, by this computer's clock.
[[nodiscard]] bool invite_expired(const Invite& invite);
[[nodiscard]] bool invite_expired(const InviteMade& invite);
/// The invites of ``list`` still waiting for their computer: neither used nor
/// withdrawn, nor run out by this computer's clock. The soonest to run out first.
[[nodiscard]] std::vector<InviteMade> waiting_invites(const Members& list);

/// How many change files of each computer in ``list`` are here, from the first
/// with none missing: those the library holds (``held``: ``counts_held``), those
/// let go of as old, and those that ``store`` has after them.
[[nodiscard]] std::map<std::string, std::int64_t> files_here(SyncStore& store, const Members& list,
                                                             const std::map<std::string, std::int64_t>& held);

/// Writing entries to this computer's own place in the store, under its
/// machine id in the library (``me``). Each call writes one entry, numbered
/// after this computer's last, having seen every entry here; removing a
/// computer, or making it a viewer, writes those withdrawing its codes first,
/// and where more are the last here than one entry may name, entries that
/// only name them come first.
///
/// ``held`` is how many change files of each computer this one's state holds.
/// An entry that says it is not made while it holds none after joining:
/// ``std::runtime_error`` is thrown.
class MemberLog {
public:
    MemberLog(SyncStore& store, Identity me, std::string library);

    [[nodiscard]] Members members() const;

    /// A new admin key, unlocked, and the recovery code to write down
    /// (empty when the code stands: a password changed with the password).
    struct Founded {
        crypto::SigningKey admin;
        std::string recovery_code;
    };

    /// Found the library on this computer: a new admin key locked under
    /// ``passphrase``, a new recovery key, and this computer its first
    /// editor. Throws ``std::logic_error`` when the list here is founded
    /// already, and ``std::invalid_argument`` for a passphrase
    /// ``passphrase_problem`` refuses.
    Founded found(std::string_view passphrase, crypto::BoxParams params = crypto::k_box_params);

    /// Join by ``invite``: the entry adding this computer, for the admin
    /// signature on the invite to admit, under the machine id that invite gives
    /// it (``me``, ``joined_id``), which it is on the list under from then on
    /// (and off it under any the invite saw join). Nothing is written when that
    /// entry is here already. It names what the invite names, so it waits here for
    /// those entries, which come from the computer letting this one in. Throws
    /// ``std::runtime_error`` when the invite is for another library, expired
    /// by this computer's clock (the computer letting this one in checks it
    /// again by its own), or has no one-time key with it (not a code as it
    /// was pasted).
    void join(const SignedInvite& invite);

    /// Make ``target`` an editor or a viewer. A viewer's change files from
    /// here on do not count, nor any past ``held``. Made a viewer, it holds no
    /// admin key until given one (``set_key_holder``). Throws
    /// ``std::invalid_argument`` for a role change ``role_may_change`` refuses.
    /// Made a viewer, it gets no more of a say by a code it joined by: those
    /// invites are withdrawn first.
    void set_role(std::string_view target, Role role, const std::map<std::string, std::int64_t>& held,
                  const crypto::SigningKey& admin);
    /// Give viewer ``target`` a copy of the locked admin key from now on, or
    /// send it no more. A copy it has already stays until the password
    /// changes.
    void set_key_holder(std::string_view target, bool holds, const crypto::SigningKey& admin);
    /// Remove ``target``, and with it the machine ids its computer had joined
    /// under before; those of its change files that are in ``held`` count.
    /// The invites it joined by are withdrawn first; it joins again by any
    /// other it holds: withdraw those to keep it out.
    void remove(std::string_view target, const std::map<std::string, std::int64_t>& held,
                const crypto::SigningKey& admin);
    /// Take this computer off the list, as ``remove`` would: no password is
    /// needed to remove oneself. An editor's own change files up to ``kept``
    /// count. It joins again by any new invite. Throws ``std::runtime_error``
    /// when it is not a member.
    void leave(std::int64_t kept);
    /// Carry on in the library as this computer's machine id ``from`` on the
    /// list, under the one that moves to (``me``, ``moved_id``): the first
    /// entry it writes, and nothing when that is here already. It takes
    /// ``from``'s place, with its role, name, picture, addresses and admin key,
    /// and ``from`` is off the list. An editor's change files under ``from``
    /// count up to ``kept``: any after are what it leaves behind. No password:
    /// ``from`` is this computer's own (its key). Throws ``std::runtime_error``
    /// when ``from`` is not this computer on the list.
    void move(std::string_view from, std::int64_t kept);
    /// Give this computer ``name`` on the list, and ``picture`` (none for
    /// none), for every computer to show: no password, as a computer only
    /// ever names itself. Throws ``std::invalid_argument`` for a name a
    /// computer may not go by (``is_computer_name``), and
    /// ``std::runtime_error`` when it is not a member.
    void rename(std::string_view name, const Picture& picture = {});
    /// Say where this computer takes connections (``addresses``, each
    /// "host:port"; none to say it takes none): no password, as for its
    /// name. Throws ``std::runtime_error`` when it is not a member, and
    /// ``std::invalid_argument`` for an address that is not one, or more
    /// than ``k_most_addresses``.
    void set_addresses(const std::vector<std::string>& addresses);
    void set_size_limit(std::int64_t bytes, const crypto::SigningKey& admin);
    /// A new admin key under a new passphrase: changing the password
    /// (``signer`` the admin key, unlocked by the old one; the recovery code
    /// stands) or recovering it (``signer`` the recovery key, from the code;
    /// the code is spent, and a new one made). The old admin key signs
    /// nothing after this.
    Founded replace_admin(std::string_view passphrase, const crypto::SigningKey& signer,
                          crypto::BoxParams params = crypto::k_box_params);
    /// A new recovery key (the paper was lost); its code to write down.
    std::string replace_recovery(const crypto::SigningKey& admin);

    /// The admin key, unlocked by ``passphrase``; ``std::nullopt`` for the
    /// wrong one. Throws ``std::runtime_error`` when this computer holds no
    /// locked copy (a viewer not given one, or a library not founded).
    [[nodiscard]] std::optional<crypto::SigningKey> unlock_admin(std::string_view passphrase) const;

    /// An invite for ``role``, good until ``expires``, naming the members on
    /// the list that take connections, the library's ``name`` and, when given,
    /// the computer making it (``from``); as the code to pass on. It is said on the list too
    /// (``Members::invites``), in an entry it has not seen.
    [[nodiscard]] std::string invite(Role role, std::string_view expires,
                                     const std::map<std::string, std::int64_t>& held,
                                     const crypto::SigningKey& admin, std::string_view name = {},
                                     const std::optional<ComputerAddress>& from = std::nullopt);
    /// Withdraw invite ``id``: no computer joins by it from now on, and a join by it
    /// that does not count here never does.
    void withdraw_invite(std::string_view id, const crypto::SigningKey& admin);

private:
    /// What a new entry of ``kind`` says before what its kind does.
    nlohmann::json body(std::string_view kind);
    /// Of ``machine``, this computer's, naming at most ``most``.
    [[nodiscard]] nlohmann::json body(std::string_view kind, const std::string& machine, std::size_t most) const;
    /// Writes entries as ``machine`` that say only what they name, until a next one
    /// can name all there is.
    void name_in_few(const std::string& machine);
    [[nodiscard]] std::shared_ptr<const detail::MemberEntries> entries() const;
    /// Whether ``machine``'s first entry is here.
    [[nodiscard]] bool wrote_here(std::string_view machine) const;
    /// Throws unless ``held`` may be said (above).
    void check_held(const std::map<std::string, std::int64_t>& held) const;
    /// Withdraws the invites ``target``'s computer joined by, under whichever
    /// machine id, also those withdrawn already, as that may be cancelled.
    /// Whoever else is on the list here by one of them stays, for an admin to
    /// see.
    void withdraw_used(std::string_view target, const crypto::SigningKey& admin);
    /// The machine ids ``target``'s computer joined under beside that one, and is
    /// off the list under: what took one off, or kept it off, may come not to
    /// count, so a removal is written of each.
    [[nodiscard]] std::vector<std::string> off_the_list(std::string_view target,
                                                        const crypto::SigningKey& admin) const;
    void write(const nlohmann::json& body,
               const std::vector<std::pair<std::string_view, const crypto::SigningKey*>>& signers);

    SyncStore& store_;
    Identity me_;
    std::string library_;
};

}  // namespace seventhslide::sync
