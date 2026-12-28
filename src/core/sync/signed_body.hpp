#pragma once

// What the bodies of a store's signed files have in common
// (``sync/file_bytes.hpp``, ``sync/snapshot_file.hpp``): each is one JSON
// object that says its format and schema, its library, who wrote it and when.
// What is wrong is refused with ``std::invalid_argument``, which ``refusing``
// says of the file. Not part of the public API.
// Seam: nlohmann/json and the crypto module.

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/sync/signed_file.hpp"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <functional>
#include <string>
#include <string_view>

namespace seventhslide::sync {

[[noreturn]] void refuse_file(const FileName& file, const std::string& why);

/// ``read()``, what it refuses said as ``file`` being refused.
template <typename Read>
auto refusing(const FileName& file, Read read)
{
    try {
        return read();
    } catch (const std::invalid_argument& ex) {
        refuse_file(file, ex.what());
    }
}

/// ``read_signed``, of a file whose writer's key is ``key``.
[[nodiscard]] SignedFile read_signed_by(const crypto::PublicKey& key, const FileName& file, std::string_view text);

/// The body that ``write`` gives as the text of the file ``file``, signed with
/// ``key``. Throws ``RefusedFile`` for one that no store takes, or that is no JSON.
[[nodiscard]] std::string sign_body(const FileName& file, const std::function<std::string()>& write,
                                    const crypto::SigningKey& key);

/// A body, as the one thing every reader takes it for.
[[nodiscard]] nlohmann::json parse_body(std::string_view body);

/// What every body says of itself first.
struct BodyHead {
    int format = 0;
    int schema = 0;
    FileOrigin origin;
    /// Whether it is of a later format or schema than this build's, so that only
    /// its label is read here.
    bool later = false;
};

/// The head of a body that this build writes, in ``format``.
[[nodiscard]] nlohmann::json head_to_json(int format, const FileOrigin& origin);
/// The head of ``body``, an object, which must be of ``library``. Where this
/// build reads ``format``, one of an earlier format or schema is refused: every
/// computer of a library reads the same, and this one cannot say what a reader
/// of that one took.
[[nodiscard]] BodyHead head_from_json(const nlohmann::json& body, std::string_view library, int format);

}  // namespace seventhslide::sync
