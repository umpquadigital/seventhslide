// What the member list (member_list.hpp) promises, in histories nobody made
// up: computers that work on the list apart, and hear of each other late.
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/password_box.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/sync/admin_key.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/gate.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "member_test_helpers.hpp"
#include "random_edits.hpp"
#include "sync_history_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace sync = seventhslide::sync;
using seventhslide::crypto::PublicKey;
using seventhslide::crypto::SigningKey;
using sync::FolderStore;
using sync::Identity;
using seventhslide::test::EntryStore;
using seventhslide::test::MemberLog;
using sync::Members;
using sync::Numbered;
using sync::Role;

const std::string k_library(32, 'a');
constexpr const char* k_passphrase = "lilies of the field";
constexpr const char* k_expires = "2999-01-01T00:00:00Z";
constexpr auto k_quick = seventhslide::crypto::k_box_params_quick;

/// An entry's computer and number.
using Name = std::pair<std::string, std::int64_t>;

/// An entry as it was written, read by itself.
struct Written {
    Name name;
    std::string kind;
    nlohmann::json body;
    std::optional<PublicKey> admin;
    std::optional<PublicKey> recovery;
    /// The admin key the invite of a join was signed with, and its id.
    std::optional<PublicKey> invited_by;
    std::string invite;
    /// Whether the recovery code it was signed with is sure: the founding gave it, or
    /// a use of one that is.
    bool sure = false;
    /// Every entry its writer had.
    std::set<Name> saw;
    /// The longest chain of entries, each seen by the next, that ends in it.
    int place = 1;

    [[nodiscard]] std::string text(const char* field) const { return body.value(field, std::string()); }
};

/// What the lists say that the writers of the entries had.
struct ByTheirOwn {
    /// The entries that do not count by the list of their own writer, and why.
    std::map<Name, std::string> refused;
    /// By entry, those its writer had seen that did not count by its list.
    std::map<Name, std::set<Name>> not_in_force;
};

/// Every entry any computer has written.
class Entries {
public:
    /// Those of ``store`` not known yet.
    void read(sync::SyncStore& store)
    {
        for (bool more = true; more;) {
            more = false;
            for (const auto& machine : store.machines(Numbered::Members)) {
                for (const auto n : store.sequences(Numbered::Members, machine)) {
                    more = (!all_.contains({machine, n}) && add(store, {machine, n})) || more;
                }
            }
        }
    }
    [[nodiscard]] const Written& at(const Name& name) const { return all_.at(name); }
    [[nodiscard]] const std::map<Name, Written>& all() const { return all_; }

    /// Whether ``e`` is the stronger change of the two, or the only one.
    [[nodiscard]] bool stronger(const Written& e, const Written& v) const
    {
        const auto [e_is, v_is] = std::pair(std::pair(kind_of(e), joined_as(e)), std::pair(kind_of(v), joined_as(v)));
        return e_is != v_is ? e_is < v_is : std::pair(e.place, e.name) > std::pair(v.place, v.name);
    }
    /// Whether ``e`` cancels ``v`` if both may be written: they were made apart, ``e``
    /// ends what ``v`` was made with, and ``v`` is no stronger change. Of two removals
    /// that of the other's writer does, unless it is so of both, and never one that its
    /// writer had seen.
    [[nodiscard]] bool cancels(const Written& e, const Written& v, const ByTheirOwn& own) const
    {
        const auto had = [&](const Written& a, const Written& b) {
            return a.saw.contains(b.name) && !own.not_in_force.at(a.name).contains(b.name);
        };
        const bool removals = e.kind == "remove" && v.kind == "remove";
        const auto may = [&](const Written& a, const Written& b) {
            return ends(a, b) && !(removals && a.saw.contains(b.name));
        };
        if (e.name == v.name || had(e, v) || had(v, e) || !may(e, v)) {
            return false;
        }
        return stronger(e, v) || (removals && !may(v, e));
    }

private:
    /// The kinds of changes, the strongest first, then all that change no authority.
    [[nodiscard]] static int kind_of(const Written& w)
    {
        if (w.kind == "admin") {
            return w.recovery ? (w.sure ? 0 : 1) : 4;
        }
        return w.kind == "remove" ? 2 : w.kind == "withdraw" ? 3 : 5;
    }
    /// The machine id that the writer of ``w`` had before it moved to any.
    [[nodiscard]] std::string joined_as(const Written& w) const
    {
        auto machine = w.name.first;
        while (at({machine, 1}).kind == "move") {
            machine = at({machine, 1}).text("from");
        }
        return machine;
    }
    /// Whether ``e`` ends what ``v`` was made with: its computer's say, or a key's or an
    /// invite's.
    [[nodiscard]] bool ends(const Written& e, const Written& v) const
    {
        const auto computers = ended_by(e);
        if (computers.contains(v.name.first) || (v.kind == "move" && computers.contains(v.text("from")))) {
            return true;
        }
        if (e.kind == "withdraw") {
            return v.kind == "join" && v.invite == e.text("invite");
        }
        if (e.kind != "admin") {
            return false;
        }
        const auto& password = v.invited_by ? v.invited_by : v.admin;
        if (e.recovery) {
            return password || v.recovery;
        }
        return password.has_value();
    }
    bool add(sync::SyncStore& store, const Name& name)
    {
        const auto text = store.read(Numbered::Members, name.first, name.second);
        const auto envelope = sync::unseal(text, "An entry");
        Written w{name, envelope.body.at("kind"), envelope.body, {}, {}, {}, {}, false, {}, 1};
        std::vector<Name> had;
        if (name.second > 1) {
            had.emplace_back(name.first, name.second - 1);
        }
        for (const auto& [machine, last] : w.body.at("seen").items()) {
            had.emplace_back(machine, last.get<std::int64_t>());
        }
        for (const auto& one : had) {
            const auto it = all_.find(one);
            if (it == all_.end()) {
                return false;  // after that one
            }
            w.saw.insert(it->second.saw.begin(), it->second.saw.end());
            w.saw.insert(one);
            w.place = std::max(w.place, it->second.place + 1);
        }
        if (const auto* key = envelope.signed_as(sync::k_signed_as_admin)) {
            w.admin = *key;
        }
        if (const auto* key = envelope.signed_as(sync::k_signed_as_recovery)) {
            w.recovery = *key;
            w.sure = std::ranges::any_of(w.saw, [&](const Name& giver) {
                const auto& gave = all_.at(giver);
                return gave.text("recovery") == key->base64() && (gave.kind == "found" || gave.sure);
            });
        }
        if (w.kind == "join") {
            const auto invite = sync::join_entry_invite(text);
            w.invited_by = invite.admin;
            w.invite = invite.invite.id;
        }
        all_.emplace(name, std::move(w));
        return true;
    }
    /// The machine ids whose say ``e`` ends: the one it names, and each its
    /// computer moved on to or from.
    [[nodiscard]] std::set<std::string> ended_by(const Written& e) const
    {
        if (e.kind != "remove") {
            return {};
        }
        std::set<std::string> out{e.text("target")};
        for (bool more = true; more;) {
            more = false;
            for (const auto& [name, w] : all_) {
                if (w.kind == "move" && (out.contains(w.text("from")) || out.contains(name.first))) {
                    more = out.insert(name.first).second || out.insert(w.text("from")).second || more;
                }
            }
        }
        return out;
    }

    std::map<Name, Written> all_;
};

/// Why ``list`` refused each entry that it did.
std::map<Name, std::string> refused_in(const Members& list)
{
    std::map<Name, std::string> out;
    for (const auto& r : list.refused) {
        out.emplace(Name(r.machine, r.sequence), r.why);
    }
    return out;
}

const std::string k_no_effect = "of no effect: the computer it is about is not on the list";

/// The list of the entries of ``store`` that the writer of ``w`` had, with ``w`` or not.
Members list_had(sync::SyncStore& store, const Written& w, bool with_it)
{
    EntryStore had;
    auto names = w.saw;
    if (with_it) {
        names.insert(w.name);
    }
    for (const auto& [machine, n] : names) {
        had.write(Numbered::Members, machine, n, store.read(Numbered::Members, machine, n));
    }
    return sync::read_members(had, k_library);
}

ByTheirOwn by_their_own(sync::SyncStore& store, const Entries& entries)
{
    ByTheirOwn out;
    for (const auto& [name, w] : entries.all()) {
        auto& not_in_force = out.not_in_force[name];
        for (const auto& [other, why] : refused_in(list_had(store, w, false))) {
            if (why != k_no_effect) {
                not_in_force.insert(other);
            }
        }
        // Nothing that its writer had seen cancels it there: what may does not count, nor
        // does it come to by this.
        const auto with_it = refused_in(list_had(store, w, true));
        if (const auto it = with_it.find(name); it != with_it.end()) {
            out.refused.emplace(name, it->second);
        }
    }
    return out;
}

/// Whether ``w`` is the weakest of a ring of removals, each cancelled by the next. Which of
/// several is broken first it does not say.
bool weakest_of_a_ring(const Written& w, const std::vector<const Written*>& passed, const Entries& entries,
                       const ByTheirOwn& own)
{
    std::set<Name> met;
    for (std::vector<const Written*> next{&w}; !next.empty();) {
        const auto& v = *next.back();
        next.pop_back();
        for (const auto* e : passed) {
            if (e->kind != "remove" || !entries.cancels(*e, v, own)) {
                continue;
            }
            if (e->name == w.name) {
                return true;
            }
            if (entries.stronger(*e, w) && met.insert(e->name).second) {
                next.push_back(e);
            }
        }
    }
    return false;
}

/// What the list of ``store`` breaks of its two rules: an entry counts by the list its
/// writer had or never, for the same reason; and of those that do, one is cancelled if and
/// only if one that counts cancels it, but for the weakest of removals in a ring.
/// ``seen`` is how many were cancelled.
///
/// The second is worked out here anew. For the first the list of what each writer had is
/// asked, which shows that nothing else changes the answer; that it is the right one is
/// for the tests that name what was written.
std::string broken(sync::SyncStore& store, const Entries& entries, const ByTheirOwn& own, int& seen)
{
    const auto list = sync::read_members(store, k_library);
    const auto refused = refused_in(list);
    const auto why = [&](const Name& name) {
        const auto it = refused.find(name);
        return it != refused.end() ? it->second : std::string();
    };
    std::vector<const Written*> passed;
    std::vector<const Written*> counting;
    for (const auto& [name, w] : entries.all()) {
        if (!own.refused.contains(name)) {
            passed.push_back(&w);
            if (why(name).empty() || why(name) == k_no_effect) {
                counting.push_back(&w);
            }
        }
    }
    std::ostringstream wrong;
    for (const auto& [name, w] : entries.all()) {
        const auto here = why(name);
        const auto say = [&](const std::string& what) {
            wrong << name.first << ":" << name.second << " (" << w.kind << ") " << what << ": " << here << "\n";
        };
        if (const auto never = own.refused.find(name); never != own.refused.end()) {
            if (here != never->second) {
                say("does not count by the list its writer had, " + never->second);
            }
            continue;
        }
        const auto cancels = [&](const Written* e) { return entries.cancels(*e, w, own); };
        const auto canceller = std::ranges::find_if(counting, cancels);
        if (here.empty() || here == k_no_effect) {
            if (canceller != counting.end()) {
                say("counts, and so does what cancels it, " + (*canceller)->name.first);
            }
            const auto target = w.text("target");
            if (!here.empty() && list.find(target.empty() ? name.first : target) != nullptr) {
                say("has no effect");
            }
        } else if (here == "one of the removals that cancel each other in a ring") {
            if (w.kind != "remove" || canceller != counting.end()
                || !weakest_of_a_ring(w, passed, entries, own)) {
                say("is the weakest of no ring");
            }
        } else {
            ++seen;
            if (canceller == counting.end()) {
                say("is cancelled by nothing that counts");
            }
        }
    }
    return wrong.str();
}

struct ListedComputer {
    Identity me;
    std::unique_ptr<FolderStore> store;

    [[nodiscard]] Members list() const { return sync::read_members(*store, k_library); }
    [[nodiscard]] MemberLog log() const { return {*store, me, k_library}; }
    [[nodiscard]] bool on(const Members& list) const
    {
        const auto* self = list.find(me.machine);
        return self != nullptr && !self->removed;
    }
};

/// The key called ``what`` of the history of ``seed``: the same each time, and
/// so are the machine ids.
SigningKey key_of(unsigned seed, const std::string& what)
{
    return *SigningKey::from_seed(seventhslide::crypto::sha256(std::to_string(seed) + " " + what));
}

/// ``invite`` with ``one_time``, as the code to paste.
std::string code_of(sync::Invite invite, const SigningKey& admin, const SigningKey& one_time)
{
    invite.proof = one_time.public_key();
    const nlohmann::json code{{"invite", sync::seal(invite.to_json(), {{sync::k_signed_as_admin, &admin}})},
                              {"secret", seventhslide::crypto::to_base64(one_time.seed())}};
    return code.dump();
}

/// What ``list`` comes to: of each computer whether it is on, its role, whether
/// it holds the admin key, and with ``files`` how many of its files count; the
/// keys, the invites and the size limit.
std::string said(const Members& list, bool files = true)
{
    std::ostringstream out;
    for (const auto& [machine, member] : list.members) {
        out << machine << (member.removed ? " off, " : " on, ") << sync::role_name(member.role)
            << (member.has_admin_key() ? ", key" : "");
        if (files) {
            out << ", " << list.counted(machine) << (member.to_move() ? " to move" : "");
        }
        out << "\n";
    }
    out << "admin " << list.admin->base64() << "\nrecovery " << list.recovery->base64()
        << (list.recovery_sure ? " sure" : "") << "\nlimit " << list.size_limit;
    for (const auto& [id, invite] : list.invites) {
        out << "\ninvite " << id;
    }
    for (const auto& id : list.invites_used) {
        out << "\nused " << id;
    }
    for (const auto& id : list.invites_withdrawn) {
        out << "\nwithdrawn " << id;
    }
    out << "\n";
    return out.str();
}

/// Whether a computer with one of ``keys`` is on ``list``, or one of its
/// machine ids counts more files than on ``before``.
std::string back(const Members& before, const Members& list, const std::set<PublicKey>& keys)
{
    std::string out;
    for (const auto& [machine, member] : list.members) {
        if (!keys.contains(member.key)) {
            continue;
        }
        if (!member.removed) {
            out += machine + " is on the list\n";
        }
        if (const auto files = list.counted(machine); files > before.counted(machine)) {
            out += machine + " counts " + std::to_string(files) + " files\n";
        }
    }
    return out;
}

/// What ``list`` says but of those with one of ``keys``: of each other computer
/// whether it is on, its role and how many of its files count; the admin key,
/// the recovery key and the size limit. It does not say how many files count of
/// one ``in_doubt``.
std::string others(const Members& list, const std::set<PublicKey>& keys, const std::set<std::string>& in_doubt)
{
    std::ostringstream out;
    for (const auto& [machine, member] : list.members) {
        if (!keys.contains(member.key)) {
            out << machine << (member.removed ? " off, " : " on, ") << sync::role_name(member.role) << ", "
                << (in_doubt.contains(machine) ? "in doubt" : std::to_string(list.counted(machine))) << "\n";
        }
    }
    out << "admin " << list.admin->base64() << "\nrecovery " << list.recovery->base64() << "\nlimit "
        << list.size_limit << "\n";
    return out.str();
}

/// Which of ``kinds`` entries is written next. A history leans toward some, by
/// its seed: every other one is of ``liked``, one list for each lean but the
/// last, which has none.
std::size_t next_kind(seventhslide::test::Dice& dice, unsigned seed, std::size_t kinds,
                      std::array<std::vector<std::size_t>, 3> liked)
{
    const auto lean = seed % 4;
    if (lean < liked.size() && dice.one_in(2)) {
        std::erase_if(liked[lean], [&](std::size_t kind) { return kind >= kinds; });
        return liked[lean].empty() ? dice.below(kinds) : dice.of(liked[lean]);
    }
    return dice.below(kinds);
}

/// A computer that writes entries as if before others, each seeing whatever suits
/// it: with its own keys alone, or also with passwords it knows. Or more than one,
/// each of which has what the others have.
class Hostile {
public:
    /// As many files it says there are, of any computer.
    static constexpr int k_files = 1000;

    /// ``history``: its seed.
    Hostile(const Members& list, const Identity& me, unsigned history)
        : us_{me}, founding_(list.founding), history_(history), seed_(history), dice_(history)
    {
        hears(list);
        if (mine_.empty()) {
            mine_.push_back(me);  // its join does not count any more
        }
    }

    /// Goes on from here otherwise than before, by ``seed``.
    void turns(unsigned seed)
    {
        seed_ = seed;
        dice_ = seventhslide::test::Dice(seed);
    }
    /// Goes on together with ``other``.
    void joins_with(const Hostile& other)
    {
        us_.insert(us_.end(), other.us_.begin(), other.us_.end());
        mine_.insert(mine_.end(), other.mine_.begin(), other.mine_.end());
        own_.insert(own_.end(), other.own_.begin(), other.own_.end());
    }
    void knows(const SigningKey& password) { passwords_.insert_or_assign(password.public_key(), password); }
    void knows_code(const SigningKey& code) { codes_.insert_or_assign(code.public_key(), code); }
    /// The codes to join by that it has from now on, and no others.
    void holds(const std::vector<std::string>& invites) { invites_ = invites; }
    /// It has no recovery code, and does nothing with a password that a new password
    /// would not cancel.
    void does_no_more_than_a_new_password_ends()
    {
        codes_.clear();
        mild_ = true;
    }
    [[nodiscard]] const std::map<PublicKey, SigningKey>& passwords() const { return passwords_; }
    [[nodiscard]] const std::vector<Identity>& computers() const { return mine_; }
    [[nodiscard]] std::set<PublicKey> keys() const
    {
        std::set<PublicKey> out;
        for (const auto* ids : {&us_, &mine_}) {
            for (const auto& id : *ids) {
                out.insert(id.key.public_key());
            }
        }
        return out;
    }
    void hears(const Members& list)
    {
        for (const auto& [machine, member] : list.members) {
            if (std::ranges::find(targets_, machine) == targets_.end()) {
                targets_.push_back(machine);
                to_come_.push_back(sync::moved_id(machine, member.key));
            }
            const auto same = [&](const Identity& id) { return id.machine == machine; };
            for (const auto& me : us_) {
                if (member.key == me.key.public_key() && std::ranges::none_of(mine_, same)) {
                    mine_.push_back({machine, me.computer, me.key});
                }
            }
        }
    }
    /// Joins by ``invite``, with a key it had or as a computer with another.
    void joins(sync::SyncStore& store, const Entries& entries, const sync::SignedInvite& invite)
    {
        const auto& me = dice_.of(us_);
        const auto fresh = seventhslide::test::joining({"", me.computer, dice_.one_in(2) ? me.key : key()}, invite);
        writes(store, entries, fresh, "join", seventhslide::test::join_fields(fresh, invite),
               {{sync::k_signed_as_invite, &*invite.secret}}, invite.invite.seen);
        mine_.push_back(fresh);
    }
    void writes_something(sync::SyncStore& store, const Entries& entries)
    {
        if (!invites_.empty() && dice_.one_in(5)) {
            joins(store, entries, sync::read_invite(dice_.of(invites_)));
            return;
        }
        const auto by = dice_.of(mine_);
        const std::size_t kinds = passwords_.empty() ? 6 : codes_.empty() ? 20 : 23;
        // Joins, moves and withdrawals; passwords and codes; removals and roles.
        const auto does =
            next_kind(dice_, history_, kinds, {{{1, 2, 3, 17, 18, 19}, {12, 15, 20, 21}, {4, 5, 9, 10, 16}}});
        if (mild_ && ((does >= 4 && does < 9) || (does >= 12 && does < 16) || does == 19)) {
            return;
        }
        const auto write = [&](const std::string& kind, nlohmann::json fields, Signers signers) {
            writes(store, entries, by, kind, std::move(fields), std::move(signers));
        };
        // Knowing no password, it signs with a key it made up.
        const auto password = passwords_.empty() ? key() : any_of(passwords_);
        const auto admin = [&](const std::string& kind, nlohmann::json fields) {
            write(kind, std::move(fields), {{sync::k_signed_as_admin, &password}});
        };
        if (does < 1 && dice_.one_in(4)) {
            write("addresses", {{"addresses", {"192.0.2.1:4000"}}}, {});
        } else if (does < 1) {
            write("name", {{"name", "x"}}, {});
        } else if (does < 2) {
            write("leave", {{"files_kept", k_files}}, {});
        } else if (does < 4) {
            const auto to = seventhslide::test::moving(by);
            writes(store, entries, to, "move",
                   {{"computer", {{"machine", to.machine}, {"key", to.key.public_key().base64()}, {"name", "x"}}},
                    {"from", by.machine},
                    {"files_kept", k_files}},
                   {}, dice_.one_in(8) ? Seen() : Seen{{by.machine, 1}});
            mine_.push_back(to);
            targets_.push_back(to.machine);
        } else if (does < 9) {
            const auto off = target();
            admin("remove", {{"target", off}, {"held", {{by.machine, k_files}, {off, k_files}}}});
        } else if (does < 12) {
            const bool editor = dice_.one_in(2);
            nlohmann::json fields{{"target", target()}, {"role", editor ? "editor" : "viewer"}};
            if (!editor) {
                fields["held"] = nlohmann::json::object();
            }
            admin("role", std::move(fields));
        } else if (does < 15) {
            const auto fresh = key();
            admin("admin", {{"admin", fresh.public_key().base64()}});
            knows(fresh);
        } else if (does < 16) {
            // One of its own, or it says that it gave another's.
            const auto others = given(entries);
            const auto own = key();
            const bool copies = dice_.one_in(3);
            admin("recovery", {{"recovery", copies ? dice_.of(others) : own.public_key().base64()}});
            if (!copies) {
                codes_.insert_or_assign(own.public_key(), own);
            }
        } else if (does < 17 && dice_.one_in(4)) {
            admin("invite", {{"invite", "said" + std::to_string(keys_)}, {"role", "editor"}, {"expires", k_expires}});
        } else if (does < 17 && dice_.one_in(2)) {
            admin("limit", {{"bytes", 5000 + keys_}});
        } else if (does < 17) {
            admin("holds_key", {{"target", target()}, {"holds", dice_.one_in(2)}});
        } else if (does == 19) {
            if (const auto ids = invited(entries); !ids.empty()) {
                admin("withdraw", {{"invite", dice_.of(ids)}});
            }
        } else if (does >= 20) {
            const auto code = any_of(codes_);
            const auto fresh = key();
            const auto next = key();
            write("admin", {{"admin", fresh.public_key().base64()}, {"recovery", next.public_key().base64()}},
                  {{sync::k_signed_as_recovery, &code}});
            knows(fresh);
            codes_.insert_or_assign(next.public_key(), next);
        } else {
            // An invite it makes for itself.
            sync::Invite invite;
            invite.library = k_library;
            invite.expires = k_expires;
            invite.id = "own" + std::to_string(keys_);
            invite.role = dice_.one_in(4) ? Role::Viewer : Role::Editor;
            invite.seen = {{"church", 1}};
            if (dice_.one_in(2)) {
                see(invite.seen, entries.all());
            }
            if (dice_.one_in(2)) {
                invite.files = {{dice_.of(mine_).machine, k_files}};
            }
            invite.founding = founding_;
            joins(store, entries, sync::read_invite(code_of(invite, any_of(passwords_), key())));
        }
    }

private:
    using Signers = std::vector<std::pair<std::string_view, const SigningKey*>>;
    using Seen = std::map<std::string, std::int64_t>;

    /// A machine id it heard of, or one that nobody has yet, but may move to.
    [[nodiscard]] const std::string& target() { return dice_.of(dice_.one_in(5) ? to_come_ : targets_); }
    /// Another key each time.
    [[nodiscard]] SigningKey key() { return key_of(seed_, "own " + std::to_string(keys_++)); }
    [[nodiscard]] const SigningKey& any_of(const std::map<PublicKey, SigningKey>& keys)
    {
        return std::next(keys.begin(), static_cast<std::ptrdiff_t>(dice_.below(keys.size())))->second;
    }
    /// Every recovery code an entry names, as they are named.
    [[nodiscard]] static std::vector<std::string> given(const Entries& entries)
    {
        std::vector<std::string> out;
        for (const auto& [name, w] : entries.all()) {
            if (auto code = w.text("recovery"); !code.empty()) {
                out.push_back(std::move(code));
            }
        }
        return out;
    }
    /// The invites that the entries name.
    [[nodiscard]] static std::vector<std::string> invited(const Entries& entries)
    {
        std::vector<std::string> out;
        for (const auto& [name, w] : entries.all()) {
            if (w.kind == "join" || w.kind == "invite") {
                out.push_back(w.kind == "join" ? w.invite : w.text("invite"));
            }
        }
        return out;
    }
    /// Up to some entry there is, and to some of its own.
    void see(Seen& seen, const std::map<Name, Written>& from)
    {
        const auto it = std::next(from.begin(), static_cast<std::ptrdiff_t>(dice_.below(from.size())));
        for (const auto& [machine, n] : it->second.saw) {
            seen[machine] = std::max(seen[machine], n);
        }
        seen[it->first.first] = std::max(seen[it->first.first], it->first.second);
    }
    /// All there is, but one or two changes of authority and what had seen them.
    void see_all_but(Seen& seen, const std::map<Name, Written>& from)
    {
        std::vector<Name> changes;
        for (const auto& [name, w] : from) {
            if (w.kind == "remove" || w.kind == "admin" || w.kind == "withdraw") {
                changes.push_back(name);
            }
        }
        std::set<Name> but;
        for (auto n = changes.empty() ? 0 : 1 + dice_.below(2); n > 0; --n) {
            but.insert(dice_.of(changes));
        }
        for (const auto& [name, w] : from) {
            if (!but.contains(name)
                && std::ranges::none_of(but, [&](const Name& one) { return w.saw.contains(one); })) {
                seen[name.first] = std::max(seen[name.first], name.second);
            }
        }
    }
    void writes(sync::SyncStore& store, const Entries& entries, const Identity& by, const std::string& kind,
                nlohmann::json fields, Signers signers, Seen seen = {})
    {
        const auto have = store.sequences(Numbered::Members, by.machine);
        if (!have.empty() && (kind == "join" || kind == "move")) {
            return;
        }
        if (dice_.one_in(3)) {
            see_all_but(seen, entries.all());
        } else {
            for (auto times = 1 + dice_.below(2); times > 0; --times) {
                see(seen, entries.all());
            }
        }
        if (!own_.empty() && !dice_.one_in(3)) {
            const auto& [machine, n] = dice_.of(own_);
            seen[machine] = std::max(seen[machine], n);
        }
        seen.erase(by.machine);
        const auto n = have.empty() ? 1 : have.back() + 1;
        seventhslide::test::write_member_entry(store, k_library, by, n, seen, kind, std::move(fields),
                                               std::move(signers));
        own_.emplace_back(by.machine, n);
    }

    /// It, and those it goes on with.
    std::vector<Identity> us_;
    std::map<PublicKey, SigningKey> passwords_;
    /// Recovery codes it gave, or was given with a password.
    std::map<PublicKey, SigningKey> codes_;
    std::vector<std::string> invites_;
    bool mild_ = false;
    std::string founding_;
    unsigned history_;
    unsigned seed_;
    int keys_ = 0;
    seventhslide::test::Dice dice_;
    std::vector<Identity> mine_;
    std::vector<std::string> targets_;
    std::vector<std::string> to_come_;
    std::vector<Name> own_;
};

/// Whoever is on the list by their own word works on it, hearing of the others
/// now and then. In two histories of three one computer writes what suits it,
/// which the others hear of as of the rest: in one of the two it knows each
/// password there was.
class ListHistory {
public:
    /// ``joining``: what all join as, or as it comes.
    explicit ListHistory(unsigned seed, std::optional<Role> joining = {})
        : seed_(seed), joining_(joining), dice_(seed)
    {
        const auto founded = add("church").log().found(k_passphrase, k_quick);
        know(founded);
        for (const auto* name : {"ada", "ben", "pew", "zoe"}) {
            const auto code = invite(*all_.front());
            joins(add(name), code);
            take(*all_.front(), *all_.back());
        }
        for (const auto& c : all_) {
            hear_all(*c);
        }
        entries_.read(*all_.front()->store);
        if (seed % 3 != 0) {
            its_ = all_[1 + dice_.below(4)].get();
            hostile_.emplace(its_->list(), its_->me, seed);
        }
    }

    void step()
    {
        auto& c = *dice_.of(all_);
        if (dice_.one_in(3)) {
            take(*dice_.of(all_), c);
            if (dice_.one_in(4)) {
                hear_all(c);
            }
        } else if (&c == its_) {
            if (with_passwords()) {
                knows_what_passwords_give(*hostile_);
            }
            hostile_->hears(c.list());
            hostile_->holds(unused_);
            hostile_->writes_something(*c.store, entries_);
            entries_.read(*c.store);
            // Whoever is to go on with one of its passwords is told it.
            admins_.insert(hostile_->passwords().begin(), hostile_->passwords().end());
        } else {
            work(c);
            entries_.read(*c.store);
        }
    }
    /// A store with every entry there is.
    FolderStore& together()
    {
        auto& c = *all_.front();
        hear_all(c);
        entries_.read(*c.store);
        return *c.store;
    }
    /// The list is the same whichever order its entries come in, read at
    /// each.
    void check_other_orders()
    {
        auto& store = together();
        const auto here = sync::read_members(store, k_library);
        std::vector<Name> names;
        for (const auto& [name, w] : entries_.all()) {
            names.push_back(name);
        }
        for (auto left = names.size(); left > 1; --left) {
            std::swap(names[left - 1], names[dice_.below(left)]);
        }
        FolderStore other(dir_.path / ("order " + std::to_string(++orders_)));
        for (const auto& [machine, n] : names) {
            other.write(Numbered::Members, machine, n, store.read(Numbered::Members, machine, n));
            (void)sync::read_members(other, k_library);
        }
        const auto there = sync::read_members(other, k_library);
        CHECK(there.members == here.members);
        CHECK(there.never_on == here.never_on);
        CHECK(there.admins == here.admins);
        CHECK(there.waiting.empty());
        CHECK(there.heads == here.heads);
        CHECK(said(there) == said(here));
        CHECK(refused_in(there) == refused_in(here));
        CHECK(std::ranges::equal(there.limits, here.limits, [](const auto& a, const auto& b) { return *a == *b; }));
    }
    /// What the list breaks of its rules (``broken``), and whether what does not count by
    /// the list its writer had changes anything: with an entry that says nothing in the
    /// place of each the list is the same. ``cancelled`` and ``never`` are how many were.
    void check_the_rules(int& cancelled, int& never)
    {
        auto& store = together();
        const auto own = by_their_own(store, entries_);
        CHECK(broken(store, entries_, own, cancelled) == "");
        never += static_cast<int>(own.refused.size());
        EntryStore there;
        copy(store, there);
        const Identity nobody{"nobody", "nobody", key_of(seed_, "nobody")};
        for (const auto& [name, why] : own.refused) {
            there.set_aside(Numbered::Members, name.first, name.second);
            seventhslide::test::write_member_entry(there, k_library, {name.first, name.first, nobody.key}, name.second,
                                                   entries_.at(name).body.at("seen"), "nothing", {}, {});
        }
        CHECK(said(sync::read_members(there, k_library)) == said(sync::read_members(store, k_library)));
    }
    /// Whoever is on the list may write, having all there is, and whoever was on it and is
    /// off it may not, under each machine id it had there.
    void check_who_may_write()
    {
        auto& store = together();
        const auto list = sync::read_members(store, k_library);
        std::map<PublicKey, SigningKey> keys;
        for (const auto& c : all_) {
            keys.emplace(c->me.key.public_key(), c->me.key);
        }
        for (const auto& id : hostile_ ? hostile_->computers() : std::vector<Identity>{}) {
            keys.emplace(id.key.public_key(), id.key);
        }
        EntryStore there;
        copy(store, there);
        for (const auto& [machine, member] : list.members) {
            auto seen = list.heads;
            seen.erase(machine);
            const Identity by{machine, machine, keys.at(member.key)};
            seventhslide::test::write_member_entry(there, k_library, by, list.heads.at(machine) + 1, seen, "name",
                                                   {{"name", "here"}}, {});
        }
        std::set<Name> refused;
        for (const auto& r : sync::read_members(there, k_library).refused) {
            refused.emplace(r.machine, r.sequence);
        }
        for (const auto& [machine, member] : list.members) {
            CAPTURE(machine);
            CHECK(refused.contains(Name(machine, list.heads.at(machine) + 1)) == member.removed);
        }
    }
    /// Nobody is on the list by an invite that was withdrawn by a computer that had not
    /// them on its own.
    void check_the_withdrawn()
    {
        auto& store = together();
        const auto list = sync::read_members(store, k_library);
        const auto refused = refused_in(list);
        for (const auto& [name, w] : entries_.all()) {
            if (w.kind != "withdraw" || refused.contains(name)) {
                continue;
            }
            for (const auto& [machine, member] : list.members) {
                if (!member.removed && member.invite == w.text("invite")) {
                    CAPTURE(machine, name);
                    CHECK(list_had(store, w, false).find(member.joined_as) != nullptr);
                }
            }
        }
    }
    /// Of each machine id that an admin's app removed, no more files count than an app
    /// says there are, whatever its computer said, nor by what the first files of others
    /// removed say they were made on top of.
    void check_the_files_of_the_removed()
    {
        auto& store = together();
        const auto list = sync::read_members(store, k_library);
        const auto refused = refused_in(list);
        std::set<std::string> removed;
        for (const auto& [name, w] : entries_.all()) {
            const auto by_an_app = std::ranges::none_of(w.body.value("held", nlohmann::json::object()),
                                                        [](const auto& files) { return files > k_most_files; });
            if (w.kind == "remove" && by_an_app && !refused.contains(name)) {
                removed.insert(w.text("target"));
            }
        }
        sync::Vouches vouches(store);
        for (const auto& machine : removed) {
            sync::FileLabel label;
            label.file = {machine, 1};
            for (const auto& other : removed) {
                label.seen[other] = Hostile::k_files;
            }
            vouches.add(label);
        }
        for (const auto& machine : removed) {
            CAPTURE(machine);
            CHECK(list.counted(machine) <= k_most_files);
            CHECK(vouches.up_to(machine, list) <= k_most_files);
        }
    }
    /// Each computer off the list writes entries as if before, ``times``,
    /// knowing no password: that changes nothing. Nor does it for any other
    /// computer when it has an invite nobody used, which lets it in, nor what more than one
    /// of them write together. How many computers did that an admin had removed.
    int check_those_off_the_list(int times)
    {
        auto& store = together();
        const auto list = sync::read_members(store, k_library);
        const auto refused = refused_in(list);
        std::set<PublicKey> removed;
        for (const auto& [name, w] : entries_.all()) {
            if (w.kind != "remove" || refused.contains(name)) {
                continue;
            }
            if (const auto* key = list.key_of(w.text("target"))) {
                removed.insert(*key);
            }
        }
        const auto on = [&](const PublicKey& key) { return !list.on_list(key).empty(); };
        // The invites that an admin withdrew let nobody in.
        const auto withdrawn = withdrawn_on(list);
        int out = 0;
        std::optional<Hostile> together_off;
        for (const auto& c : all_) {
            if (c.get() == its_ && with_passwords()) {
                continue;
            }
            const auto its = [&](const auto& member) { return member.second.key == c->me.key.public_key(); };
            const auto one = c.get() == its_ ? *hostile_ : Hostile(list, c->me, seed_);
            const auto keys = one.keys();
            if (std::ranges::any_of(keys, on) || std::ranges::none_of(list.members, its)) {
                continue;
            }
            out += std::ranges::any_of(keys, [&](const PublicKey& key) { return removed.contains(key); }) ? 1 : 0;
            check_as_if_before(store, list, one, withdrawn, true, times);
            check_as_if_before(store, list, one, unused_, false, times);
            if (together_off) {
                together_off->joins_with(one);
                check_as_if_before(store, list, *together_off, withdrawn, true, times);
            } else {
                together_off = one;
            }
        }
        return out;
    }
    /// What whoever is removed knows: no password; each there was until a new one, and
    /// no recovery code; each there was until the use of a sure code.
    enum class Knew { Nothing, PasswordsBefore, PasswordsBeforeTheCode };

    /// An editor changes the password, or uses the recovery code, if that is what ``knew``
    /// asks, and removes another computer: the one that wrote what suited it, if one did.
    /// Now and then it removes a second, which goes on together with that one.
    /// The others go on, hearing of that and of each other now and then. Where what the
    /// editor did counts in the end, that computer changes nothing with ``times`` entries
    /// as if before: with the passwords before a new one, by nothing that this does not
    /// cancel. Whether it came to that.
    bool check_removed_while_others_go_on(Knew knew, int times)
    {
        auto list = sync::read_members(together(), k_library);
        std::vector<ListedComputer*> on;
        for (const auto& c : all_) {
            if (c.get() != its_ && c->on(list) && list.find(c->me.machine)->role == Role::Editor) {
                on.push_back(c.get());
            }
        }
        CHECK(list.recovery_sure == sure_codes_.contains(*list.recovery));
        const bool by_code = knew == Knew::PasswordsBeforeTheCode;
        const bool it_did = hostile_ && !(knew == Knew::Nothing && with_passwords());
        // Given with a password, the code is as sure as that password.
        if (on.size() < (it_did ? 1 : 2) || (by_code && !list.recovery_sure)) {
            return false;
        }
        auto& by = *dice_.of(on);
        std::erase(on, &by);
        const auto& its = it_did ? *its_ : *dice_.of(on);
        hear_all(its);
        auto other = it_did ? *hostile_ : Hostile(list, its.me, seed_);
        const ListedComputer* second = on.size() > 1 && dice_.one_in(3) ? dice_.of(on) : nullptr;
        if (second != nullptr && second != &its) {
            hear_all(*second);
            other.joins_with(Hostile(list, second->me, seed_));
        }
        std::erase_if(on, [&](const ListedComputer* c) { return other.keys().contains(c->me.key.public_key()); });
        on.push_back(&by);
        hear_all(by);
        auto log = by.log();
        const auto by_id = by.me.machine;  // it may go on under another
        const auto first = list.heads.at(by_id) + 1;
        Codes invites;
        if (knew != Knew::Nothing) {
            knows_what_passwords_give(other);
            if (knew == Knew::PasswordsBefore) {
                other.does_no_more_than_a_new_password_ends();
            }
            // Every one made with those passwords.
            invites = every_invite();
            const auto& key = by_code ? codes_.at(*list.recovery) : admins_.at(*list.admin);
            const auto fresh = log.replace_admin(k_passphrase, key, k_quick);
            know(fresh, by_code ? list.recovery : std::nullopt);
            // What it cancels may have kept another machine id off the list.
            list = by.list();
            CHECK(list.admin == fresh.admin.public_key());
        }
        const auto& admin = admins_.at(*list.admin);
        unused_.push_back(made_invite(by));
        for (const auto* c : on) {
            if (dice_.one_in(2)) {
                take(by, *c);
            }
        }
        if (dice_.one_in(2)) {
            log.withdraw_invite(sync::read_invite(unused_.back()).invite.id, admin);
        }
        for (const auto& its_key : other.keys()) {
            for (const auto* id : list.on_list(its_key)) {
                log.sync::MemberLog::remove(id->machine, held(list), admin);
            }
        }
        const auto last = by.list().heads.at(by_id);
        entries_.read(*by.store);
        other.holds(unused_);
        go_on(on, its, other);
        if (second != nullptr) {
            take(its, *second);  // what was written there under its machine id
        }

        auto& store = together();
        list = sync::read_members(store, k_library);
        other.hears(list);
        const auto keys = other.keys();
        const bool all_count = std::ranges::none_of(list.refused, [&](const Members::Refused& r) {
            return r.machine == by_id && r.sequence >= first && r.sequence <= last;
        });
        // Whatever cancels its withdrawals cancels its removals, as each of the others got
        // them all at once.
        const auto refused = refused_in(list);
        bool removes = false;
        bool withdraws = true;
        for (const auto& [name, w] : entries_.all()) {
            if (name.first == by_id && name.second >= first && name.second <= last) {
                removes = removes || (w.kind == "remove" && !refused.contains(name));
                withdraws = withdraws && (w.kind != "withdraw" || !refused.contains(name));
            }
        }
        CHECK((!removes || withdraws));
        if (!all_count || !back(list, list, keys).empty()) {
            return false;
        }
        const auto withdrawn = withdrawn_on(list);
        invites.insert(invites.end(), withdrawn.begin(), withdrawn.end());
        check_as_if_before(store, list, other, invites, true, times);
        return true;
    }
    /// The editors remove each other, each having heard of few of the others, ``times`` over
    /// from the list there is. Whoever is on the list then and has all there is removes
    /// anybody on it, and nothing else changes. ``cancelled`` is how many removals were.
    void check_removals_apart(int times, int& cancelled)
    {
        auto& store = together();
        const auto now = sync::read_members(store, k_library);
        const auto& admin = admins_.at(*now.admin);
        std::map<std::string, Identity> editors;
        for (const auto& c : all_) {
            editors.emplace(c->me.machine, c->me);
        }
        for (; times > 0; --times) {
            EntryStore all;
            copy(store, all);
            auto entries = entries_;
            for (auto n = 5 + dice_.below(5); n > 0; --n) {
                const auto& by = dice_.of(all_)->me;
                Written next;
                auto seen = now.heads;
                for (const auto& [name, w] : entries.all()) {
                    const bool first = entries_.all().contains(name);
                    if (first || name.first == by.machine || dice_.one_in(6)) {
                        next.saw.insert(w.saw.begin(), w.saw.end());
                        next.saw.insert(name);
                    }
                }
                for (const auto& [machine, last] : next.saw) {
                    seen[machine] = std::max(seen[machine], last);
                }
                const auto list = list_had(all, next, false);
                const auto others = others_on(list, by.machine);
                if (!list.find(by.machine)->removed && !others.empty()) {
                    write_removal(all, by, dice_.of(others), std::move(seen), admin);
                    entries.read(all);
                }
            }
            INFO(told(entries, entries_));
            CHECK(broken(all, entries, by_their_own(all, entries), cancelled) == "");
            const auto list = sync::read_members(all, k_library);
            for (const auto& [machine, by] : editors) {
                for (const auto& other : list.find(machine)->removed ? Codes{} : others_on(list, machine)) {
                    CAPTURE(machine, other);
                    EntryStore there;
                    copy(all, there, entries);
                    write_removal(there, by, other, list.heads, admin);
                    const auto after = sync::read_members(there, k_library);
                    CHECK(after.find(other)->removed);
                    CHECK(std::ranges::equal(refused_in(after) | std::views::keys,
                                             refused_in(list) | std::views::keys));
                }
            }
        }
    }
    /// What an editor does who has all there is counts, and whatever else counted does, and
    /// nothing that did not.
    void check_what_is_done_knowing_all()
    {
        auto& store = together();
        const auto now = sync::read_members(store, k_library);
        for (const auto& c : all_) {
            if (c.get() == its_ || !c->on(now) || now.find(c->me.machine)->role != Role::Editor) {
                continue;
            }
            EntryStore there;
            copy(store, there);
            CAPTURE(c->me.computer);
            MemberLog log(there, c->me, k_library);
            auto admin = admins_.at(*now.admin);
            for (int i = 0; i < 4; ++i) {
                const auto list = log.members();
                const auto does = dice_.below(5);
                CAPTURE(i, does);
                std::vector<std::string> others;
                for (const auto& [machine, member] : list.members) {
                    if (!member.removed && machine != c->me.machine && sync::holds_library(member.role)) {
                        others.push_back(machine);
                    }
                }
                if (does < 2 && others.empty()) {
                    continue;
                }
                if (does == 0) {
                    log.sync::MemberLog::remove(dice_.of(others), held(list), admin);
                } else if (does == 1) {
                    const auto& other = dice_.of(others);
                    const auto role = dice_.one_in(2) ? Role::Viewer : Role::Editor;
                    log.sync::MemberLog::set_role(other, role, held(list), admin);
                    CHECK(log.members().find(other)->role == role);
                } else if (does == 2) {
                    const auto codes = every_invite();
                    const auto id = sync::read_invite(dice_.of(codes)).invite.id;
                    log.withdraw_invite(id, admin);
                    CHECK(log.members().invites_withdrawn.contains(id));
                } else if (does == 3) {
                    admin = log.replace_admin(k_passphrase, admin, k_quick).admin;
                    CHECK(log.members().admin == admin.public_key());
                } else {
                    const auto known = codes_.find(*list.recovery);
                    const bool gives_one = known == codes_.end() || dice_.one_in(2);
                    const auto code = gives_one ? *sync::key_from_recovery_code(log.replace_recovery(admin))
                                                : known->second;
                    CHECK(log.members().recovery == code.public_key());
                    CHECK(log.members().recovery_sure == (!gives_one && list.recovery_sure));
                    admin = log.replace_admin(k_passphrase, code, k_quick).admin;
                    CHECK(log.members().admin == admin.public_key());
                }
                CHECK(std::ranges::equal(refused_in(log.members()) | std::views::keys,
                                         refused_in(list) | std::views::keys));
            }
        }
    }
    /// What was written, for a failing test to say.
    [[nodiscard]] std::string told() const { return told(entries_, {}); }

private:
    using Codes = std::vector<std::string>;

    /// Those of ``entries`` that ``but`` has not.
    [[nodiscard]] static std::string told(const Entries& entries, const Entries& but)
    {
        std::string out;
        for (const auto& [name, w] : entries.all()) {
            if (but.all().contains(name)) {
                continue;
            }
            out += name.first + ":" + std::to_string(name.second) + " " + w.kind;
            for (const auto* field : {"target", "role", "from"}) {
                if (const auto text = w.text(field); !text.empty()) {
                    out += " " + text;
                }
            }
            out += w.recovery ? " (by the code)" : "";
            out += " saw";
            for (const auto& [machine, last] : w.body.at("seen").items()) {
                out += " " + machine + ":" + last.dump();
            }
            out += "\n";
        }
        return out;
    }

    [[nodiscard]] bool with_passwords() const { return seed_ % 3 == 1; }
    /// Every password there was, and every recovery code that is no surer than one.
    void knows_what_passwords_give(Hostile& hostile) const
    {
        for (const auto& [key, password] : admins_) {
            hostile.knows(password);
        }
        for (const auto& [key, code] : codes_) {
            if (!sure_codes_.contains(key)) {
                hostile.knows_code(code);
            }
        }
    }
    void copy(sync::SyncStore& from, sync::SyncStore& to) const { copy(from, to, entries_); }
    static void copy(sync::SyncStore& from, sync::SyncStore& to, const Entries& entries)
    {
        for (const auto& [name, w] : entries.all()) {
            to.write(Numbered::Members, name.first, name.second,
                     from.read(Numbered::Members, name.first, name.second));
        }
    }
    /// Those on ``list`` but ``machine``.
    [[nodiscard]] static std::vector<std::string> others_on(const Members& list, const std::string& machine)
    {
        std::vector<std::string> out;
        for (const auto& [other, member] : list.members) {
            if (!member.removed && other != machine) {
                out.push_back(other);
            }
        }
        return out;
    }
    /// ``by`` removes ``target``, having ``seen`` that.
    static void write_removal(sync::SyncStore& store, const Identity& by, const std::string& target,
                              std::map<std::string, std::int64_t> seen, const SigningKey& admin)
    {
        const auto n = seen[by.machine] + 1;
        seen.erase(by.machine);
        seventhslide::test::write_member_entry(store, k_library, by, n, seen, "remove",
                                               {{"target", target}, {"held", nlohmann::json::object()}},
                                               {{sync::k_signed_as_admin, &admin}});
    }
    [[nodiscard]] Codes every_invite() const
    {
        auto out = invites_;
        out.insert(out.end(), unused_.begin(), unused_.end());
        return out;
    }
    [[nodiscard]] Codes withdrawn_on(const Members& list) const
    {
        auto out = every_invite();
        std::erase_if(out, [&](const std::string& code) {
            return !list.invites_withdrawn.contains(sync::read_invite(code).invite.id);
        });
        return out;
    }
    /// Those ``on`` the list work on it, hearing of each other now and then, and of what
    /// ``hostile`` writes, on ``its`` computer.
    void go_on(const std::vector<ListedComputer*>& on, const ListedComputer& its, Hostile& hostile)
    {
        for (auto n = dice_.below(16); n > 0; --n) {
            auto& c = *dice_.of(on);
            if (dice_.one_in(4)) {
                take(*dice_.of(on), c);
                continue;
            }
            if (dice_.one_in(5)) {
                take(c, its);
                hostile.writes_something(*its.store, entries_);
                entries_.read(*its.store);
                take(its, c);
                admins_.insert(hostile.passwords().begin(), hostile.passwords().end());
            } else {
                // Mostly removals, new passwords and withdrawals.
                const std::array<std::size_t, 4> mostly{7, 7, 16, 23};
                work(c, dice_.one_in(3) ? dice_.below(k_kinds) : dice_.of(mostly));
            }
            entries_.read(*c.store);
        }
    }
    /// ``hostile``, off ``list`` (that of ``store``), writes a few entries as if
    /// before, some by ``invites``, ``times`` over: ``list`` stays as it is for
    /// all others and, if it ``stays_off``, the computer off it, counting no more
    /// files.
    void check_as_if_before(FolderStore& store, const Members& list, const Hostile& hostile, const Codes& invites,
                            bool stays_off, int times)
    {
        for (int i = 0; i < times; ++i) {
            EntryStore there;
            copy(store, there);
            auto one = hostile;
            one.turns(seed_ * 1000 + static_cast<unsigned>(++tries_));
            one.holds(invites);
            for (const auto& code : invites) {
                if (dice_.one_in(3)) {
                    one.joins(there, entries_, sync::read_invite(code));
                }
            }
            for (auto n = 1 + dice_.below(6); n > 0; --n) {
                one.writes_something(there, entries_);
            }
            const auto after = sync::read_members(there, k_library);
            const auto keys = one.keys();
            Entries all;
            all.read(there);
            INFO((hostile.passwords().empty() ? "" : "with passwords\n") << told(all, entries_));
            if (stays_off) {
                CHECK(back(list, after, keys) == "");
            }
            // One it would have made an editor before may have been one, by a password:
            // no more files of it count than did, and maybe fewer.
            std::set<std::string> in_doubt;
            for (const auto& [name, w] : all.all()) {
                if (!hostile.passwords().empty() && !entries_.all().contains(name) && w.text("role") == "editor") {
                    in_doubt.insert(w.text("target"));
                    CHECK(after.counted(w.text("target")) <= list.counted(w.text("target")));
                }
            }
            CHECK(others(after, keys, in_doubt) == others(list, keys, in_doubt));
        }
    }
    ListedComputer& add(const std::string& name)
    {
        all_.push_back(std::make_unique<ListedComputer>(
            ListedComputer{{name, name, key_of(seed_, name)}, std::make_unique<FolderStore>(dir_.path / name)}));
        return *all_.back();
    }
    /// ``used``: the recovery code that ``given`` was given by, if one was.
    void know(const MemberLog::Founded& given, const std::optional<PublicKey>& used = {})
    {
        admins_.emplace(given.admin.public_key(), given.admin);
        if (auto code = sync::key_from_recovery_code(given.recovery_code)) {
            codes_.emplace(code->public_key(), *code);
            if (!used || sure_codes_.contains(*used)) {
                sure_codes_.insert(code->public_key());
            }
        }
    }
    /// ``to`` has what ``from`` has.
    static void take(const ListedComputer& from, const ListedComputer& to)
    {
        for (const auto& machine : from.store->machines(Numbered::Members)) {
            const auto have = to.store->sequences(Numbered::Members, machine);
            for (const auto n : from.store->sequences(Numbered::Members, machine)) {
                if (std::ranges::find(have, n) == have.end()) {
                    to.store->write(Numbered::Members, machine, n, from.store->read(Numbered::Members, machine, n));
                }
            }
        }
    }
    void hear_all(const ListedComputer& c)
    {
        for (const auto& other : all_) {
            if (other.get() != &c) {
                take(*other, c);
            }
        }
    }
    /// An invite by ``by``, and now and then another that nobody uses.
    std::string invite(const ListedComputer& by)
    {
        if (dice_.one_in(2)) {
            unused_.push_back(made_invite(by));
        }
        invites_.push_back(made_invite(by));
        return invites_.back();
    }
    std::string made_invite(const ListedComputer& by)
    {
        const auto& admin = admins_.at(*by.list().admin);
        const auto any = dice_.one_in(8) ? Role::Signage : dice_.one_in(4) ? Role::Viewer : Role::Editor;
        const auto role = joining_.value_or(any);
        const auto made = sync::read_invite(by.log().invite(role, k_expires, admin));
        const auto n = invites_.size() + unused_.size();
        return code_of(made.invite, admin, key_of(seed_, "invite " + std::to_string(n)));
    }
    /// By one it joined by before, ``c`` is back under the machine id it had then.
    static void joins(ListedComputer& c, const std::string& code)
    {
        const auto invite = sync::read_invite(code);
        c.me = seventhslide::test::joining(c.me, invite);
        c.log().join(invite);
    }

    [[nodiscard]] std::int64_t files() { return static_cast<std::int64_t>(dice_.below(k_most_files)); }
    /// What whoever has ``list`` has of each computer's files.
    [[nodiscard]] std::map<std::string, std::int64_t> held(const Members& list)
    {
        std::map<std::string, std::int64_t> out;
        for (const auto& [machine, member] : list.members) {
            out.emplace(machine, files() + 1);
        }
        return out;
    }

    void work(ListedComputer& c)
    {
        // Joins, moves and invites; passwords and codes; removals and roles.
        work(c, next_kind(dice_, seed_, k_kinds,
                          {{{2, 3, 6, 6, 22, 23}, {16, 19, 19, 20}, {7, 8, 11, 12, 14, 23}}}));
    }
    /// One of the ``k_kinds`` things that a computer does.
    void work(ListedComputer& c, std::size_t does)
    {
        const auto list = c.list();
        if (!list.founded() || !c.on(list)) {
            if (dice_.one_in(3)) {
                joins(c, dice_.of(invites_));
            }
            return;
        }
        auto log = c.log();
        if (does < 2) {
            log.rename(c.me.computer + " " + std::to_string(dice_.below(100)));
            return;
        }
        if (does < 3) {
            log.sync::MemberLog::leave(files());
            return;
        }
        if (does < 6) {
            if (!sync::holds_library(list.find(c.me.machine)->role)) {
                return;
            }
            const auto from = c.me.machine;
            c.me = seventhslide::test::moving(c.me);
            c.log().move(from, files());
            return;
        }
        if (does < 7) {
            joins(c, dice_.of(invites_));
            return;
        }
        if (!list.find(c.me.machine)->has_admin_key()) {
            return;
        }
        const auto& admin = admins_.at(*list.admin);
        const auto others = others_on(list, c.me.machine);
        if (does < 16) {
            if (others.empty()) {
                return;
            }
            const auto& other = dice_.of(others);
            if (does < 11) {
                log.sync::MemberLog::remove(other, held(list), admin);
            } else if (!sync::holds_library(list.find(other)->role)) {
                return;
            } else if (does < 14) {
                log.sync::MemberLog::set_role(other, dice_.one_in(2) ? Role::Viewer : Role::Editor, held(list), admin);
            } else {
                log.set_key_holder(other, dice_.one_in(2), admin);
            }
        } else if (does < 19) {
            know(log.replace_admin(k_passphrase, admin, k_quick));
        } else if (does < 20) {
            if (!codes_.contains(*list.recovery)) {
                return;  // one that nobody else was told
            }
            know(log.replace_admin(k_passphrase, codes_.at(*list.recovery), k_quick), list.recovery);
        } else if (does < 21) {
            auto code = sync::key_from_recovery_code(log.replace_recovery(admin));
            codes_.emplace(code->public_key(), *code);
        } else if (does < 22) {
            log.set_size_limit(static_cast<std::int64_t>(dice_.below(1000)), admin);
        } else if (does < 23) {
            const auto code = invite(c);
            if (all_.size() < 8) {
                auto& fresh = add("new" + std::to_string(all_.size()));
                take(c, fresh);
                joins(fresh, code);
                entries_.read(*fresh.store);
            }
        } else {
            // One by which nobody is on its list, waiting there or not.
            auto codes = every_invite();
            std::erase_if(codes, [&](const std::string& code) {
                const auto id = sync::read_invite(code).invite.id;
                return std::ranges::any_of(list.members, [&](const auto& member) {
                    return !member.second.removed && member.second.invite == id;
                });
            });
            if (!codes.empty()) {
                log.withdraw_invite(sync::read_invite(dice_.of(codes)).invite.id, admin);
            }
        }
    }

    /// As many files as an honest computer says there are of any.
    static constexpr int k_most_files = 9;
    static constexpr std::size_t k_kinds = 26;

    seventhslide::test::TempDir dir_{(seventhslide::test::ensure_qt_application(), seventhslide::test::TempDir{})};
    unsigned seed_;
    std::optional<Role> joining_;
    seventhslide::test::Dice dice_;
    std::vector<std::unique_ptr<ListedComputer>> all_;
    /// Every password and recovery code there was: whoever works on the list
    /// knows those of the list they have.
    std::map<PublicKey, SigningKey> admins_;
    std::map<PublicKey, SigningKey> codes_;
    /// The founding's, and those given by the use of one of these.
    std::set<PublicKey> sure_codes_;
    Codes invites_;
    Codes unused_;
    /// The computer that writes what suits it, if one does.
    ListedComputer* its_ = nullptr;
    std::optional<Hostile> hostile_;
    int orders_ = 0;
    int tries_ = 0;
    Entries entries_;
};

}  // namespace

// SEVENTHSLIDE_SEEDS seeds (default 10, and 15 for the last, whose cases are rarer) from SEVENTHSLIDE_SEED (default 1).
TEST_CASE("Whatever is done to a list, what counts by the list its writer had does unless one that counts cancels it, "
          "on every computer the same",
          "[sync][members]")
{
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 10);
    int cancelled = 0;
    int never = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ListHistory history(static_cast<unsigned>(seed));
        for (int i = 0; i < 60; ++i) {
            history.step();
        }
        (void)history.together();
        INFO(history.told());
        history.check_the_rules(cancelled, never);
        history.check_the_withdrawn();
        history.check_the_files_of_the_removed();
        history.check_who_may_write();
        history.check_other_orders();
        history.check_what_is_done_knowing_all();
    }
    CHECK(cancelled > 0);
    CHECK(never > 0);
}

TEST_CASE("Whatever is done to a list by admins who remove each other apart, one who has heard of it all removes "
          "anybody and changes nothing else",
          "[sync][members]")
{
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 10);
    int cancelled = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ListHistory(static_cast<unsigned>(seed), Role::Editor).check_removals_apart(10, cancelled);
    }
    CHECK(cancelled > 0);
}

TEST_CASE("Whatever is done to a list, a computer removed from it gets back by nothing it writes as if before, and "
          "with a password it knew not once the recovery code was used",
          "[sync][members]")
{
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 15);
    int removed = 0;
    int with_passwords = 0;
    int with_the_code = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ListHistory history(static_cast<unsigned>(seed));
        for (int i = 0; i < 20; ++i) {
            history.step();
        }
        removed += history.check_those_off_the_list(4);
        using Knew = ListHistory::Knew;
        removed += history.check_removed_while_others_go_on(Knew::Nothing, 8) ? 1 : 0;
        with_passwords += history.check_removed_while_others_go_on(Knew::PasswordsBefore, 8) ? 1 : 0;
        with_the_code += history.check_removed_while_others_go_on(Knew::PasswordsBeforeTheCode, 8) ? 1 : 0;
        INFO(history.told());
        history.check_the_withdrawn();
        history.check_the_files_of_the_removed();
    }
    CHECK(removed > 0);
    CHECK(with_passwords > 0);
    CHECK(with_the_code > 0);
}
