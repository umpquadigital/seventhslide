#pragma once

// SHA-256, for fingerprints, the sync's media declarations, and the files
// a download keeps only when they match the checksum published for them.
//
// Plain C++20 over OpenSSL (no Qt).

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::crypto {

/// The 32-byte digest of ``bytes``.
[[nodiscard]] std::string sha256(std::string_view bytes);
/// The digest as 64 lower-case hex digits.
[[nodiscard]] std::string sha256_hex(std::string_view bytes);

/// The digest of the file at ``path``, read a piece at a time, as 64
/// lower-case hex digits; nullopt when it cannot be read, or when
/// ``cancelled``, looked at before each piece, is set.
[[nodiscard]] std::optional<std::string> sha256_hex_of_file(const std::filesystem::path& path,
                                                            const std::atomic<bool>* cancelled = nullptr);

/// A ``SHA2-256SUMS`` file, as ``sha256sum`` writes it: file name to
/// lower-case hex digest. A line that is not 64 hex digits and a name is
/// skipped.
[[nodiscard]] std::map<std::string, std::string> parse_sha256sums(std::string_view text);

/// SHA-256 over bytes given a piece at a time, for a file too large to hold.
class Sha256 {
public:
    Sha256();
    ~Sha256();
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    /// Take in the next ``bytes``.
    void update(std::string_view bytes);
    /// The digest of everything taken in, as 64 lower-case hex digits. Once
    /// asked, nothing more can be taken in.
    [[nodiscard]] std::string finish_hex();

private:
    struct State;
    std::unique_ptr<State> state_;  ///< null once finished
};

}  // namespace seventhslide::crypto
