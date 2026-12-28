#pragma once

// What came of taking something another computer sent: a member list entry,
// a shared log entry, a locked admin key, a change file or snapshot, a part
// or a media file. Whose it is that it was not taken follows from where it
// failed, and is decided here alone (``put``). The gate's verdict on what was
// sent is the other computer's (``Bad``), or says it may be let in once more
// is known here (``NotYet``). Reading what this computer checks by, and
// keeping what passed, are this computer's own (``Ours``): a full disk or a
// folder it may not write is not held against the computer that sent it. A
// file that is there already (files never change) was had (``Had``).
//
// How long each holds is the peer's to say, in one place
// (``Peer::not_taken``).
//
// Seam: plain C++20.

#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <exception>
#include <optional>
#include <string>
#include <type_traits>

namespace seventhslide::link {

enum class Put {
    /// In the store now.
    Stored,
    /// There already: stored by another way meanwhile.
    Had,
    /// Not let in for now: it may be once more is known here
    /// (``sync::NotYet``).
    NotYet,
    /// Refused: what was sent is not to be had.
    Bad,
    /// Not as its writer made it (``sync::DamagedFile``): not had from there until
    /// that computer next says what it has, or a while after.
    Damaged,
    /// This computer could not read what it checks by, or keep it.
    Ours,
};

struct Taken {
    Put put = Put::Stored;
    /// Why it was not taken; empty when it was.
    std::string why;

    /// In the store now, whichever way it came.
    [[nodiscard]] bool kept() const noexcept { return put == Put::Stored || put == Put::Had; }
};

/// Take something another computer sent. ``here()`` gives what this computer
/// checks it by (a gate on its member list); ``check(ready)`` is the gate's
/// verdict on what was sent; ``keep(ready)`` stores it. A ``sync::NotYet``
/// from ``here`` or ``check`` is ``NotYet``; a ``sync::DamagedFile`` from
/// ``check`` is ``Damaged``, anything else ``Bad``; by ``here`` or ``keep``, ``Ours``, but a file there
/// already (``sync::AlreadyThere``) is ``Had``.
template <class Here, class Check, class Keep>
Taken put(Here&& here, Check&& check, Keep&& keep)
{
    std::optional<std::invoke_result_t<Here&>> ready;
    try {
        ready.emplace(here());
    } catch (const sync::NotYet& ex) {
        return {Put::NotYet, ex.what()};
    } catch (const std::exception& ex) {
        return {Put::Ours, ex.what()};
    }
    try {
        check(*ready);
    } catch (const sync::NotYet& ex) {
        return {Put::NotYet, ex.what()};
    } catch (const sync::DamagedFile& ex) {
        return {Put::Damaged, ex.what()};
    } catch (const std::exception& ex) {
        return {Put::Bad, ex.what()};
    }
    try {
        keep(*ready);
    } catch (const sync::AlreadyThere&) {
        return {Put::Had, {}};
    } catch (const std::exception& ex) {
        return {Put::Ours, ex.what()};
    }
    return {};
}

/// ``put`` of what was checked already, or needs no check: only keeping it
/// is left.
template <class Keep>
Taken put_checked(Keep&& keep)
{
    return put([] { return true; }, [](bool) {}, [&](bool) { keep(); });
}

}  // namespace seventhslide::link
