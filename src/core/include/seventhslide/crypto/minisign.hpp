#pragma once

// minisign's signatures, as the minisign tool writes and checks them: an
// Ed25519 key named by an 8-byte id, and a signature file holding the key's
// signature of a file's BLAKE2b-512 digest and a second signature over the
// first and a line of text that comes with it (the "trusted comment").
// SeventhSlide's releases are signed this way (update/signed_release.hpp),
// so anyone can check one with the minisign tool as well.
//
// Only the prehashed form is taken ("ED", minisign's own since 0.11); the
// legacy form, which signs the whole file, is refused.
//
// Plain C++20 over OpenSSL (no Qt).

#include "seventhslide/crypto/signing.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::crypto {

/// BLAKE2b's 64-byte digest of ``bytes``.
[[nodiscard]] std::string blake2b512(std::string_view bytes);

class MinisignKey {
public:
    static constexpr std::size_t k_id_size = 8;

    /// The key as a minisign public key file's second line gives it: base64
    /// of "Ed", the 8-byte id and the 32-byte key. Anything else is refused.
    [[nodiscard]] static std::optional<MinisignKey> from_base64(std::string_view line);
    /// ``key`` named by ``id``; nullopt for an id that is not 8 bytes.
    [[nodiscard]] static std::optional<MinisignKey> from_key(PublicKey key, std::string_view id);

    [[nodiscard]] const PublicKey& key() const noexcept { return key_; }
    [[nodiscard]] const std::string& id() const noexcept { return id_; }
    /// The line ``from_base64`` reads.
    [[nodiscard]] std::string base64() const;

    /// The trusted comment of ``signature_file`` (the text of a minisign
    /// signature file) when it is this key's prehashed signature of
    /// ``message`` and its trusted comment is signed too; nullopt for
    /// anything else: another key's, a legacy signature, a file not laid out
    /// as minisign writes one.
    [[nodiscard]] std::optional<std::string> verify(std::string_view message,
                                                    std::string_view signature_file) const;

private:
    MinisignKey(PublicKey key, std::string id);

    PublicKey key_;
    std::string id_;
};

}  // namespace seventhslide::crypto
