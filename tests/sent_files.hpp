#pragma once

// Change files as the computers of a test get them from each other: written,
// signed and read again.

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/library_state.hpp>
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

/// The key the files of a test's computers are signed with.
inline const crypto::SigningKey& files_key()
{
    static const auto key = crypto::SigningKey::generate();
    return key;
}

/// ``file`` as a computer writes it for the others. One no computer takes
/// throws.
inline sync::WrittenFile as_written(const sync::FileChanges& file, const std::string& library = std::string(32, 'e'))
{
    auto out = sync::write_change_file({library, "", "2026-12-25T10:00:00Z"}, file, files_key());
    out.stamp = stamp_of(file.file);
    return out;
}

/// ``file`` as another computer reads it.
inline sync::FileChanges read_back(const sync::WrittenFile& file, const std::string& library = std::string(32, 'e'))
{
    return sync::read_change_file(library, file.file, files_key().public_key(), file.text).changes.value();
}

/// ``files`` of ``library`` as another computer reads them. A file no computer
/// takes throws.
inline std::vector<sync::FileChanges> as_read(const std::vector<sync::FileChanges>& files,
                                              const std::string& library = std::string(32, 'e'))
{
    std::vector<sync::FileChanges> out;
    for (const auto& file : files) {
        out.push_back(read_back(as_written(file, library), library));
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
