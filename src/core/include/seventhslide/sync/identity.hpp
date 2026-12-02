#pragma once

// Who this computer is to the sync: its machine id (``library::MachineStore``),
// its name for people, and its signing key (``library::load_computer_key``).
// The engine signs what it writes with the key; the member list binds the
// machine id to the key.
//
// A computer's name is what every other computer shows it by, so it is text
// that can be shown in a line (``util::printable``), of at most
// ``k_longest_computer_name`` characters: the member list takes no other,
// and a computer goes by its own name in that form.
//
// Seam: the crypto module.

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace seventhslide::sync {

/// The longest name a computer goes by, in characters.
inline constexpr std::size_t k_longest_computer_name = 64;

/// ``name`` as a computer may go by it: what of it can be shown, cut to
/// ``k_longest_computer_name`` characters.
[[nodiscard]] inline std::string fit_computer_name(std::string_view name)
{
    return util::printable(name, k_longest_computer_name);
}

/// Whether ``name`` is one a computer may go by as it is.
[[nodiscard]] inline bool is_computer_name(std::string_view name)
{
    return !name.empty() && util::is_printable(name, k_longest_computer_name);
}

struct Identity {
    std::string machine;
    std::string computer;
    crypto::SigningKey key;
};

}  // namespace seventhslide::sync
