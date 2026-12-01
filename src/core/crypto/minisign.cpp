#include "seventhslide/crypto/minisign.hpp"

#include "openssl_support.hpp"
#include "seventhslide/crypto/encoding.hpp"

#include <array>
#include <utility>

namespace seventhslide::crypto {
namespace {

/// The algorithm a public key names: Ed25519.
constexpr std::string_view k_key_algorithm = "Ed";
/// The algorithm a signature names: Ed25519 over the file's BLAKE2b-512.
constexpr std::string_view k_prehashed = "ED";
constexpr std::string_view k_untrusted_prefix = "untrusted comment: ";
constexpr std::string_view k_trusted_prefix = "trusted comment: ";
/// Far more than any signature file: four short lines.
constexpr std::size_t k_max_signature_file = 16 * 1024;

/// The first four lines of ``text``, each without its line end, when that is
/// all ``text`` holds (a last line end is allowed).
[[nodiscard]] std::optional<std::array<std::string_view, 4>> four_lines(std::string_view text)
{
    std::array<std::string_view, 4> lines;
    for (auto& line : lines) {
        if (text.empty()) {
            return std::nullopt;
        }
        const auto end = text.find('\n');
        line = text.substr(0, end);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    }
    if (!text.empty()) {
        return std::nullopt;
    }
    return lines;
}

}  // namespace

std::string blake2b512(std::string_view bytes)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    openssl::check(EVP_Digest(bytes.data(), bytes.size(), digest, &size, EVP_blake2b512(), nullptr),
                   "BLAKE2b failed");
    return std::string(reinterpret_cast<const char*>(digest), size);
}

MinisignKey::MinisignKey(PublicKey key, std::string id)
    : key_(std::move(key)), id_(std::move(id))
{
}

std::optional<MinisignKey> MinisignKey::from_base64(std::string_view line)
{
    const auto bytes = crypto::from_base64(line);
    if (!bytes || bytes->size() != k_key_algorithm.size() + k_id_size + PublicKey::k_size
        || !std::string_view(*bytes).starts_with(k_key_algorithm)) {
        return std::nullopt;
    }
    auto key = PublicKey::from_bytes(std::string_view(*bytes).substr(k_key_algorithm.size() + k_id_size));
    if (!key) {
        return std::nullopt;
    }
    return from_key(std::move(*key), std::string_view(*bytes).substr(k_key_algorithm.size(), k_id_size));
}

std::optional<MinisignKey> MinisignKey::from_key(PublicKey key, std::string_view id)
{
    if (id.size() != k_id_size) {
        return std::nullopt;
    }
    return MinisignKey(std::move(key), std::string(id));
}

std::string MinisignKey::base64() const
{
    return to_base64(std::string(k_key_algorithm) + id_ + key_.bytes());
}

std::optional<std::string> MinisignKey::verify(std::string_view message,
                                               std::string_view signature_file) const
{
    if (signature_file.size() > k_max_signature_file) {
        return std::nullopt;
    }
    const auto lines = four_lines(signature_file);
    if (!lines || !(*lines)[0].starts_with(k_untrusted_prefix)
        || !(*lines)[2].starts_with(k_trusted_prefix)) {
        return std::nullopt;
    }
    const auto signature_line = crypto::from_base64((*lines)[1]);
    const auto global = crypto::from_base64((*lines)[3]);
    if (!signature_line
        || signature_line->size() != k_prehashed.size() + k_id_size + PublicKey::k_signature_size
        || !global || global->size() != PublicKey::k_signature_size) {
        return std::nullopt;
    }
    const std::string_view fields(*signature_line);
    const auto algorithm = fields.substr(0, k_prehashed.size());
    const auto id = fields.substr(k_prehashed.size(), k_id_size);
    const auto signature = fields.substr(k_prehashed.size() + k_id_size);
    if (algorithm != k_prehashed || id != id_) {
        return std::nullopt;
    }
    std::string comment((*lines)[2].substr(k_trusted_prefix.size()));
    if (!key_.verify(blake2b512(message), signature)
        || !key_.verify(std::string(signature) + comment, *global)) {
        return std::nullopt;
    }
    return comment;
}

}  // namespace seventhslide::crypto
