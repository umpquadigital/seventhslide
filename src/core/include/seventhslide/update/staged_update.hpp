#pragma once

// An update staged for an install nobody watches: what a signage machine
// downloaded, laid out for the root service that installs it.
//
//   <folder>/update.json                  what is asked for (UpdateRequest)
//   <folder>/<version>/SHA2-256SUMS       that release's checksums,
//   <folder>/<version>/SHA2-256SUMS.sig   signed with the release key,
//   <folder>/<version>/<package>          and this build's file of it
//
// The folder is the machine's own, so nothing in it is taken at its word:
// ``check_staged`` gives a release's package only with the digest its
// checksums give it, once they carry the release key's signature for that
// very version. Whoever installs it then holds the file to that digest
// (update::k_install_helper, on a copy no user can change).
//
// Beside the version asked for may be staged the one it replaces, to go back
// to if the new one will not run.
//
// Seam: plain C++20 + nlohmann/json (no Qt).

#include "seventhslide/crypto/minisign.hpp"
#include "seventhslide/update/releases.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::update {

/// The file in a staged update's folder that says what is asked for.
inline constexpr std::string_view k_staged_request = "update.json";
/// More than any package holds: a file without end is not one.
inline constexpr std::int64_t k_max_package_bytes = 4LL * 1024 * 1024 * 1024;

struct UpdateRequest {
    /// The version to install.
    Version version;
    /// The version it replaces, when that one's package is staged too.
    std::optional<Version> replaces;

    /// ``{"version": "1.4.0", "replaces": "1.3.0"}``.
    [[nodiscard]] std::string to_text() const;
    /// None for what is no such request.
    [[nodiscard]] static std::optional<UpdateRequest> from_text(std::string_view text);

    [[nodiscard]] bool operator==(const UpdateRequest&) const = default;
};

/// A staged package, and the SHA-256 its release's signed checksums give it
/// (lower-case hex). The file has not been held to it yet.
struct StagedPackage {
    std::filesystem::path path;
    std::string sha256;
};

/// The file ``path`` whole, when it is a plain file (not a link to one, nor
/// a pipe) of at most ``max_bytes``; none otherwise.
[[nodiscard]] std::optional<std::string> read_plain_file(const std::filesystem::path& path,
                                                         std::size_t max_bytes);

/// What ``folder`` asks for; none for nothing that can be read.
[[nodiscard]] std::optional<UpdateRequest> staged_request(const std::filesystem::path& folder);

/// ``package_file`` of the release ``version`` staged in ``folder``, when its
/// checksums are signed with ``key`` for that version and name it; none
/// otherwise.
[[nodiscard]] std::optional<StagedPackage> check_staged(const std::filesystem::path& folder,
                                                        const Version& version,
                                                        const std::string& package_file,
                                                        const crypto::MinisignKey& key);

}  // namespace seventhslide::update
