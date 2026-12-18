#include "seventhslide/signage/pairing.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/random.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cstdint>

namespace seventhslide::signage {
namespace {

constexpr std::string_view k_commit_prefix = "seventhslide-pair\n";
constexpr std::string_view k_code_prefix = "seventhslide-pair-code\n";

}  // namespace

std::string new_pairing_nonce()
{
    return crypto::to_hex(crypto::random_bytes(32));
}

bool is_pairing_nonce(std::string_view nonce)
{
    return nonce.size() == 64 && std::ranges::all_of(nonce, util::is_lower_hex_digit);
}

std::string pairing_commitment(std::string_view nonce)
{
    std::string text(k_commit_prefix);
    text += nonce;
    return crypto::sha256_hex(text);
}

std::string pairing_code(std::string_view computer_fingerprint, std::string_view machine_fingerprint,
                         std::string_view computer_nonce, std::string_view machine_nonce)
{
    // Each part on its own line: no two sets of parts write the same text.
    std::string text(k_code_prefix);
    for (const auto part : {computer_fingerprint, machine_fingerprint, computer_nonce, machine_nonce}) {
        text += part;
        text += '\n';
    }
    const auto digest = crypto::sha256(text);
    // The first eight bytes as a number, then its last digits. 2^64 is over
    // 10^19, so the six digits taken are even to one part in 10^13.
    std::uint64_t n = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        n = (n << 8) | static_cast<unsigned char>(digest[i]);
    }
    std::string code(k_pairing_code_digits, '0');
    for (int i = k_pairing_code_digits - 1; i >= 0; --i) {
        code[static_cast<std::size_t>(i)] = static_cast<char>('0' + n % 10);
        n /= 10;
    }
    return code;
}

std::string pairing_digits(std::string_view typed)
{
    std::string digits;
    for (const char c : typed) {
        if (util::is_digit(c)) {
            digits += c;
        }
    }
    return digits.size() == static_cast<std::size_t>(k_pairing_code_digits) ? digits : std::string();
}

}  // namespace seventhslide::signage
