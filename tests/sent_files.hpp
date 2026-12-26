#pragma once

// Change files as the computers of a test get them from each other: written,
// signed and read again.

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/signed_file.hpp>

#include <string>
#include <vector>

namespace seventhslide::test {

/// The stamp of ``file``, as it looks: whose it is is the gate's to ask.
inline sync::Stamp stamp_of(const sync::FileId& file)
{
    return {crypto::sha256_hex(file.machine + "/" + std::to_string(file.sequence)),
            crypto::to_base64(std::string(crypto::PublicKey::k_signature_size, 'a'))};
}

/// ``files`` of ``library`` as another computer reads them. A file no computer
/// takes throws.
inline std::vector<sync::FileChanges> as_read(const std::vector<sync::FileChanges>& files,
                                              const std::string& library = std::string(32, 'e'))
{
    static const auto key = crypto::SigningKey::generate();
    const sync::FileOrigin origin{library, "", "2026-12-25T10:00:00Z"};
    std::vector<sync::FileChanges> out;
    for (const auto& file : files) {
        const auto text = sync::write_change_file(origin, file, key);
        out.push_back(sync::read_change_file(library, file.file, key.public_key(), text).changes.value());
    }
    return out;
}

/// ``as_read``, of all that was sent in one go.
inline std::vector<sync::FileChanges> capture_as_read(const std::vector<sync::FileChanges>& files,
                                                      const std::string& library = std::string(32, 'e'))
{
    auto out = as_read(files, library);
    sync::check_capture(out);
    return out;
}

}  // namespace seventhslide::test
