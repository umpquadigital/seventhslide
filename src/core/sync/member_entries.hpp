#pragma once

// The member list's entries as a store has them: one entry read by itself
// (``MemberEntry``), and all those of a store, each after what it names
// (``MemberEntries``). What they come to is worked out in ``member_list.cpp``;
// ``member_list.hpp`` says what an entry holds. Not part of the public API.
// Seam: nlohmann/json and the crypto module.

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace seventhslide::sync::detail {

/// The computer an entry founding the library, joining it or moving adds, by
/// that entry alone.
struct Added {
    Member computer;
    /// The invite it joins by; empty for any other.
    SignedInvite invite;
    /// The machine id it moves from.
    std::string from;
};
/// Throws ``std::runtime_error`` saying why it adds none: it is not signed by
/// the computer, or its machine id is not the one it joins under or moves to;
/// or a join does not prove it holds its invite.
[[nodiscard]] Added added_by(const Envelope& entry);
/// Whether an entry of ``kind`` adds a computer: its first, and no other, does.
[[nodiscard]] bool adds_computer(std::string_view kind);

/// An entry read, its signatures checked; never changed since, and shared by
/// whoever works on the entries.
struct MemberEntry {
    EntryName name;
    std::string kind;
    /// The entries it names, by digest.
    std::vector<std::string> seen;
    Envelope envelope;
    /// Of a computer's first entry.
    std::optional<Added> added;
    /// Of a join: the entry as stored, which a computer joining shows to be
    /// let in (``own_invite``).
    std::string text;

    /// ``added``, which a computer's first entry has.
    [[nodiscard]] const Added& adds() const;
    /// The key of the computer that wrote it.
    [[nodiscard]] const crypto::PublicKey& key() const { return envelope.signatures.front().key; }
};

/// ``text``, an entry of ``library``. Throws ``DamagedFile`` where it is not as
/// its writer made it, ``NewerFormat`` for one of a later format, and
/// ``std::runtime_error`` for one that no computer takes: all that can be said
/// against an entry without another is said here.
[[nodiscard]] MemberEntry read_entry(std::string_view library, std::string_view text);

/// Entries, each once everything it names is among them (**whole**), in the
/// order they are taken in: by the longest chain of entries, each named by the
/// next, that ends in one, then by name.
class MemberEntries {
public:
    using Entry = std::shared_ptr<const MemberEntry>;

    MemberEntries() = default;
    explicit MemberEntries(std::vector<Entry> read);

    [[nodiscard]] const std::vector<Entry>& whole() const noexcept { return whole_; }
    /// For each whole one, those it names, by their place in ``whole``.
    [[nodiscard]] const std::vector<std::vector<std::size_t>>& named() const noexcept { return named_; }
    /// Those that rest on one that is not there.
    [[nodiscard]] const std::vector<Entry>& waiting() const noexcept { return waiting_; }
    /// All of ``machine``'s, those that wait last.
    [[nodiscard]] std::vector<Entry> of(std::string_view machine) const;

    /// Those whole that no other whole one names, by digest: with everything
    /// they rest on, all that are whole.
    [[nodiscard]] const std::vector<std::string>& ends() const noexcept { return ends_; }
    /// The ends, passing over those that ``passed_over`` picks to what they name. One that an
    /// entry not passed over rests on is under that, as any other is.
    [[nodiscard]] std::vector<std::string>
    ends_but(const std::function<bool(const MemberEntry&)>& passed_over) const;
    /// The whole one named ``digest``; none when it is not one.
    [[nodiscard]] Entry find(const std::string& digest) const;
    /// The whole ones, in order, but ``theirs`` and what those rest on.
    [[nodiscard]] std::vector<EntryName> beyond(const std::vector<std::string>& theirs) const;
    /// The last whole entry of each machine id of the computer with ``key``, by
    /// digest: those no later one of that id names.
    [[nodiscard]] std::vector<std::string> last_of(const crypto::PublicKey& key) const;

private:
    std::vector<Entry> whole_;
    std::vector<std::vector<std::size_t>> named_;
    std::vector<Entry> waiting_;
    std::vector<std::string> ends_;
    std::unordered_map<std::string, std::size_t> at_;
};

}  // namespace seventhslide::sync::detail
