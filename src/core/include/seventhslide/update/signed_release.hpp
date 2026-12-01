#pragma once

// What makes a release one SeventhSlide may install: its SHA2-256SUMS,
// signed with the release key.
//
// The release workflow puts every package and their checksums in a draft
// release; the owner signs the checksums offline (tools/sign_release.py)
// and only then publishes it. The signature is minisign's
// (crypto/minisign.hpp), so anyone can check it with the minisign tool, and
// its trusted comment names the version, so the checksums of one release
// cannot be passed off as another's (every release's files have the same
// names). A package is downloaded only to the digest these checksums give
// it: never to one GitHub reports, which whoever can publish a release on
// GitHub could change.
//
// Plain C++20 (no Qt).

#include "seventhslide/crypto/minisign.hpp"
#include "seventhslide/update/releases.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::update {

/// The checksums' file in every release, and its signature beside it.
inline constexpr std::string_view k_sums_file = "SHA2-256SUMS";
inline constexpr std::string_view k_sums_signature_file = "SHA2-256SUMS.sig";

/// The release key this build checks releases with (release_key.hpp);
/// nullopt while it has none.
[[nodiscard]] std::optional<crypto::MinisignKey> release_key();

/// The trusted comment that ``version``'s signature carries:
/// ``SeventhSlide 1.3.1``.
[[nodiscard]] std::string release_signature_comment(const Version& version);

/// The checksums in ``sums`` (a release's SHA2-256SUMS), file name to
/// lower-case hex digest, when ``signature`` (its SHA2-256SUMS.sig) is
/// ``key``'s signature of them for ``version``. Nullopt otherwise.
[[nodiscard]] std::optional<std::map<std::string, std::string>> signed_checksums(
    std::string_view sums, std::string_view signature, const crypto::MinisignKey& key,
    const Version& version);

} // namespace seventhslide::update
