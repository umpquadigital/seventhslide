#pragma once

// What this computer is fetching of each library, across all its connections:
// one entry per item, with one owner and one stage, and what each connection
// said of what it was asked.
//
// An item is fetched from one connection at a time: a change file is not
// fetched twice, and a media file has one writer, so the part on the disk is
// only ever added to by the transfer it belongs to. The connection that asked
// owns the entry until it ends: fetched, refused, not to be had there, or let
// go of, when another may ask for it. One being written to the store when its
// connection closes passes to the link, which ends it when the write does.
//
// What a connection said ends by a rule of its own. Refused: it sent one the
// gate refused, for as long as the connection lasts (some kinds less: see
// ``lift_refused``). Missing: it said it has not got it, until its next
// ``have``, or until it says it has it (``lift``). Unanswered: it did not
// answer in time, taken as missing until its next ``have`` or a late answer.
// Damaged: what came of it was, whatever it says meanwhile, until lifted.
// Not yet: the list here did not let it in yet, until the store here changes;
// kept per connection, so every connection that met it asks again then. What
// this computer could not keep (``ours``) is no connection's doing: no
// connection is asked for it until a while after.
//
// Items are named as the peer names them ("member/<sha256>",
// "change/<machine>/<n>", "media/<path>", ...), per library. Media files are
// claimed here too, at the one stage; their own progress is ``MediaIn``'s.
//
// Seam: plain C++20.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::link {

class FetchTable {
public:
    /// Who holds an entry: a connection (``Peer``), or the link (``link``).
    using Owner = const void*;
    using Time = std::chrono::steady_clock::time_point;

    enum class Stage {
        /// Asked of its owner, not come yet.
        Asked,
        /// Come, waiting to be checked or being checked.
        Arrived,
        /// Checked and kept here, waiting: a change file for its media, a
        /// snapshot's index for its parts.
        Held,
        /// Being put in the store.
        Storing,
    };

    struct Fetch {
        Owner owner = nullptr;
        Stage stage = Stage::Asked;
        /// When it came to this stage.
        Time since;
    };

    /// What a connection said of an item it was asked for (above), as flags:
    /// one taken as missing for want of an answer is both.
    enum class Said : unsigned {
        Refused = 1,
        Missing = 2,
        Unanswered = 4,
        NotYet = 8,
        Damaged = 16,
    };
    /// The bit ``said`` gives back for ``what``.
    [[nodiscard]] static constexpr unsigned flag(Said what) { return static_cast<unsigned>(what); }

    /// What this computer could not keep of what came, and since when.
    struct Trouble {
        Time since;
        std::string why;
        /// Tried again since it first could not be kept, and not kept then either.
        bool again = false;
    };

    /// The owner of what outlasts its connection.
    [[nodiscard]] Owner link() const noexcept { return this; }

    /// Claim ``item`` of ``library`` for ``by``, at ``stage``, from ``now``:
    /// true when no one else holds it. One it holds already stays as it is.
    bool claim(const std::string& library, const std::string& item, Owner by, Time now,
               Stage stage = Stage::Asked);
    /// ``by`` is done with ``item``: fetched, refused or not to be had there.
    void release(const std::string& library, const std::string& item, Owner by);
    /// The write of ``item`` is over, whoever holds it now.
    void stored(const std::string& library, const std::string& item);
    /// Let go of everything ``by`` holds (of ``library`` only, when given),
    /// and forget what it said: the libraries it held any of. What it is
    /// writing passes to the link.
    std::set<std::string> release_all(Owner by, const std::string* library = nullptr);
    /// Move ``item``, held by ``by``, on to ``stage`` from ``now`` (and to
    /// ``to``, when given): false when ``by`` does not hold it.
    bool move(const std::string& library, const std::string& item, Owner by, Stage stage, Time now,
              Owner to = nullptr);
    /// ``item`` came to ``by``, and is being put in the store, whoever else it was asked of.
    void storing(const std::string& library, const std::string& item, Owner by, Time now);
    /// Forget ``library``: what was said of it, its troubles, and what is
    /// fetched of it, but what is being written, which ends when the write does.
    void forget(const std::string& library);

    /// Whether anyone is fetching ``item``.
    [[nodiscard]] bool claimed(const std::string& library, const std::string& item) const;
    [[nodiscard]] const Fetch* find(const std::string& library, const std::string& item) const;
    /// Whether ``by`` holds ``item``, at ``stage``.
    [[nodiscard]] bool holds(const std::string& library, const std::string& item, Owner by, Stage stage) const;
    /// The items of ``library`` ``by`` holds, with their stage.
    [[nodiscard]] std::vector<std::pair<std::string, Stage>> held_by(Owner by, const std::string& library) const;
    /// Whether ``by`` holds anything of ``library`` (whose name starts with
    /// ``prefix``, at a stage ``stages`` names, a bit for each, when given).
    [[nodiscard]] bool any(Owner by, const std::string& library, const std::string& prefix = {},
                           unsigned stages = ~0U) const;
    /// Whether ``by`` holds anything of any library.
    [[nodiscard]] bool any(Owner by) const;
    /// Whether nothing of any library is being fetched, by anyone.
    [[nodiscard]] bool empty() const;
    /// The bit ``any`` takes for ``stage``.
    [[nodiscard]] static constexpr unsigned bit(Stage stage) { return 1U << static_cast<unsigned>(stage); }

    /// ``by`` said ``what`` of ``item``.
    void say(const std::string& library, Owner by, const std::string& item, Said what);
    /// What ``by`` said of ``item``: 0 for nothing.
    [[nodiscard]] unsigned said(const std::string& library, Owner by, const std::string& item) const;
    /// How many items ``by`` said ``what`` of.
    [[nodiscard]] std::size_t count(const std::string& library, Owner by, Said what) const;
    /// What ``by`` said is missing, unanswered too, and what came from it,
    /// end: it said what it has, or it is a new session.
    void new_have(const std::string& library, Owner by);
    /// ``what`` of ``item`` by ``by`` ends: whether it had said it.
    bool lift(const std::string& library, Owner by, const std::string& item, Said what);
    /// ``by`` answered after all: what was taken as missing for want of an
    /// answer is not.
    void answered_late(const std::string& library, Owner by);
    /// The store here changed: what was not let in yet may be. Whether ``by``
    /// had any.
    bool store_changed(const std::string& library, Owner by);
    /// Refusals by ``by`` of items ``which`` names are lifted.
    template <typename Which>
    void lift_refused(const std::string& library, Owner by, Which which);
    /// Something of ``prefix`` (``"change/<machine>/"``) came from ``by``:
    /// what it says is missing of it is a gap, not all there is.
    void came(const std::string& library, Owner by, const std::string& prefix);
    /// Nothing more is asked of ``by`` until it next says what it has
    /// (``new_have``) or answers late.
    void set_quiet(const std::string& library, Owner by);
    [[nodiscard]] bool quiet(const std::string& library, Owner by) const;

    /// ``item`` could not be kept here, for ``why``.
    void not_kept(const std::string& library, const std::string& item, std::string why, Time now);
    /// ``item`` was written here: whether that ends what ``failing`` said.
    bool kept(const std::string& library, const std::string& item);
    /// The libraries of which something may be asked for again, and those of which
    /// ``failing`` ended, as nothing that could not be kept is wanted any more.
    struct Lifted {
        std::set<std::string> asked;
        std::set<std::string> kept;
    };
    /// What could not be kept may be asked for again: ``soon`` after the first time,
    /// ``longest`` after any other, by ``now``.
    Lifted lift_ours(Time now, std::chrono::milliseconds soon, std::chrono::milliseconds longest);
    /// Why this computer keeps nothing of ``library``: something could not be kept
    /// after what could not was tried again, and nothing was since. Empty for none.
    [[nodiscard]] std::string failing(const std::string& library) const;
    /// Why the newest of what could not be kept of ``library`` was not;
    /// empty for none.
    [[nodiscard]] std::string trouble(const std::string& library) const;
    /// Whether anything of ``library`` could not be kept here but for items whose
    /// name starts with one of ``but``.
    [[nodiscard]] bool has_trouble(const std::string& library, std::initializer_list<std::string_view> but) const;

    /// Whether ``item`` could not be kept here, and is asked of nobody for now.
    [[nodiscard]] bool troubled(const std::string& library, const std::string& item) const;
    /// Whether ``item`` is not to be asked of ``by`` now: it said something of
    /// it, or it could not be kept here.
    [[nodiscard]] bool blocked(const std::string& library, Owner by, const std::string& item) const;
    /// Whether nothing more of ``prefix`` (a kind and a computer,
    /// ``"change/<machine>/"``) is to be asked of ``by`` for now: one of them
    /// was refused, or said missing while none came. Of what is taken in turn
    /// (``in_turn``), also one that could not be kept here; one not let in yet
    /// holds back only those after it (``plan``), as one before it may be what
    /// lets it in. Of what is not, also one not let in yet.
    [[nodiscard]] bool stopped(const std::string& library, Owner by, const std::string& prefix, bool in_turn) const;

private:
    struct Answers {
        std::map<std::string, unsigned> said;
        std::set<std::string> came;
        bool quiet = false;
    };
    struct Library {
        std::map<std::string, Fetch> fetching;
        std::map<std::string, Trouble> ours;
        /// What of ``ours`` may be asked for again, since when: until it comes, or is
        /// not wanted any more.
        std::map<std::string, Time> tried;
        std::string failing;
        std::map<Owner, Answers> answers;
    };
    [[nodiscard]] const Library* library(const std::string& uid) const;
    [[nodiscard]] const Answers* answers(const std::string& library, Owner by) const;

    std::map<std::string, Library> libraries_;
};

template <typename Which>
void FetchTable::lift_refused(const std::string& library, Owner by, Which which)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return;
    }
    const auto it = lib->second.answers.find(by);
    if (it == lib->second.answers.end()) {
        return;
    }
    auto& by_item = it->second.said;
    for (auto s = by_item.begin(); s != by_item.end();) {
        if ((s->second & flag(Said::Refused)) != 0 && which(s->first)) {
            s->second &= ~flag(Said::Refused);
        }
        s = s->second == 0 ? by_item.erase(s) : std::next(s);
    }
}

}  // namespace seventhslide::link
