#pragma once

// Pairing a signage machine with a computer of a library on its network: the
// numbers both ends work out. The computer sends a nonce of its own; the
// machine draws one, keeps it, and sends only its commitment to it
// (``pairing_commitment``). The machine works out the code (``pairing_code``)
// from both keys, as each end saw them over TLS, and both nonces, and shows
// it. A person types it on the computer, which sends it; only when it is the
// code shown does the machine reveal its nonce, and the computer then checks
// that nonce against the commitment and that it makes the code typed.
//
// So a computer that cannot see the screen cannot work out the code (it lacks
// the machine's nonce), and guesses it once in a million tries, unless the
// person pairing types it there (``link/pairing.hpp`` says when); and a
// machine in the middle, committed to its nonce before the code is typed,
// makes the code typed once in a million tries.
//
// Seam: the crypto module.

#include <string>
#include <string_view>

namespace seventhslide::signage {

/// How many digits a pairing code has.
inline constexpr int k_pairing_code_digits = 6;

/// A new nonce: 32 random bytes, as 64 lower-case hex digits.
[[nodiscard]] std::string new_pairing_nonce();
/// Whether ``nonce`` is one: 64 lower-case hex digits.
[[nodiscard]] bool is_pairing_nonce(std::string_view nonce);

/// The commitment to ``nonce``: the SHA-256 of "seventhslide-pair" and the
/// nonce, as hex.
[[nodiscard]] std::string pairing_commitment(std::string_view nonce);

/// The code the machine shows, to be typed on the computer:
/// ``k_pairing_code_digits`` decimal digits from the SHA-256 of both keys'
/// fingerprints (the computer's, then the machine's) and both nonces
/// (likewise).
[[nodiscard]] std::string pairing_code(std::string_view computer_fingerprint, std::string_view machine_fingerprint,
                                       std::string_view computer_nonce, std::string_view machine_nonce);

/// The digits of ``typed``, when there are as many as a code has; empty
/// otherwise. What else is typed among them (spaces) is left out.
[[nodiscard]] std::string pairing_digits(std::string_view typed);

}  // namespace seventhslide::signage
