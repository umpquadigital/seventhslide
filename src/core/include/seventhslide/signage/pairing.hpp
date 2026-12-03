#pragma once

// Pairing a signage machine with a computer of a library on its network: the
// numbers both ends work out. The computer commits to a nonce of its own
// (``pairing_commitment``) before it sees the machine's, then reveals it; each
// end then works out the code (``pairing_code``) from both keys, as each saw
// them over TLS, and both nonces. The machine shows the code; a person types
// it on the computer, which sends the invite only when it is the code it
// worked out. Neither end, nor anything between them, can choose the code,
// so a computer in the middle matches it once in a million tries.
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

/// The code both ends show and compare: ``k_pairing_code_digits`` decimal
/// digits from the SHA-256 of both keys' fingerprints (the computer's, then
/// the machine's) and both nonces (likewise).
[[nodiscard]] std::string pairing_code(std::string_view computer_fingerprint, std::string_view machine_fingerprint,
                                       std::string_view computer_nonce, std::string_view machine_nonce);

}  // namespace seventhslide::signage
