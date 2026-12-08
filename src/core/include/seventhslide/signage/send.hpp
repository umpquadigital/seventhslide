#pragma once

// A Send: what a signage machine is to play, as a computer of its library
// made it. It is kept in the library (``signage_sends``) and syncs, so any
// computer of the library hands it to the machine; sealed with its sender's
// key, so none of them can change it, and the machine checks the sender
// against its own member list.
//
// The newest Send for a machine is the one it plays: by ``sent_at`` (the
// sender's clock, to the millisecond, so the times compare as text), then
// ``sender``, then ``uid``. Every computer reads that alike from the same
// rows. One dated ahead of the clock (``is_ahead``) is not one to be newer
// than: the next Send made takes its place. A Stop is a Send of no program.
//
// Seam: the sync envelope (``sync::seal``), and db (the row a Send is kept
// in).

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/db/signage_repository.hpp"
#include "seventhslide/signage/edition.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace seventhslide::signage {

struct Send {
    /// The row's uid: 32 hex digits.
    std::string uid;
    std::string library;
    /// The machine it is for: its machine id in the library.
    std::string machine;
    /// The program's uid, and the edition's hash; both empty for a Stop.
    std::string program;
    std::string edition;
    /// When it was made, by its sender's clock: ``2026-11-23T06:00:18.123Z``.
    std::string sent_at;
    /// The sending computer's machine id in the library.
    std::string sender;

    [[nodiscard]] bool stop() const noexcept { return program.empty(); }

    friend bool operator==(const Send&, const Send&) = default;
};

/// ``a`` is newer than ``b``: by ``sent_at``, then ``sender``, then ``uid``.
[[nodiscard]] bool newer(const Send& a, const Send& b);

/// Now, by this computer's clock, in a Send's form.
[[nodiscard]] std::string send_time_now();
/// ``ms`` milliseconds from now, by this computer's clock, in a Send's form.
[[nodiscard]] std::string send_time_from_now(std::int64_t ms);
/// The first time after ``t`` (a Send's time) in that form: one millisecond on.
[[nodiscard]] std::string send_time_after(std::string_view t);
/// The time a new Send is dated: now, or just after ``newest`` (the newest
/// Send's time, or empty for none) when that is not before now, so the new
/// one is the newest whatever this computer's clock says.
[[nodiscard]] std::string next_send_time(std::string_view newest);
/// How far past a clock a Send may be dated and count.
inline constexpr std::int64_t k_send_ahead_ms = 60LL * 60 * 1000;
/// Whether ``t`` (a Send's time) is further than that past a clock that says
/// ``now_ms`` (ms since the epoch): dated by a clock that is wrong. It counts
/// for nothing until then, so it can hold no machine.
[[nodiscard]] bool is_ahead(std::string_view t, std::int64_t now_ms);
/// Whether ``t`` is a time in a Send's form.
[[nodiscard]] bool is_send_time(std::string_view t);

[[nodiscard]] nlohmann::json send_to_json(const Send& send);
/// Throws ``std::runtime_error`` for what is no Send: a field missing or of
/// another kind, a uid, library or machine id not of its form, a program
/// with no edition or the other way round, or a time not in a Send's form.
[[nodiscard]] Send send_from_json(const nlohmann::json& j);

/// ``send`` sealed with ``key``, its sender's: the text a row keeps and a
/// computer hands on.
[[nodiscard]] std::string seal_send(const Send& send, const crypto::SigningKey& key);

/// A new Send's uid: 32 random hex digits.
[[nodiscard]] std::string new_send_uid();

/// ``send`` as its row keeps it, sealed with ``key``, its sender's, with
/// ``edition``, the edition it sends (none for a Stop).
[[nodiscard]] db::SignageSendRow send_row(const Send& send, const crypto::SigningKey& key, const Edition* edition);

/// A Send read back from its sealed text, with the key that sealed it.
struct SealedSend {
    Send send;
    crypto::PublicKey key;
    std::string text;
};
/// Throws ``std::runtime_error`` for text that is not a Send sealed by a
/// computer's key.
[[nodiscard]] SealedSend unseal_send(std::string_view text);

}  // namespace seventhslide::signage
