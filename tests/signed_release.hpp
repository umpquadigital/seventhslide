#pragma once

// Signed releases for tests: a throwaway release key made for the run, and
// SHA2-256SUMS files signed with it as tools/sign_release.py signs a real
// release's (minisign's prehashed form, with the version in the trusted
// comment). The app only checks signatures; these make them. And a version
// that must read as one.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/minisign.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/update/releases.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// The version ``text`` reads as; the test fails when it reads as none.
inline update::Version v(std::string_view text)
{
    const auto version = update::parse_version(text);
    REQUIRE(version.has_value());
    return *version;  // NOLINT(bugprone-unchecked-optional-access): just required
}

class TestReleaseKey {
public:
    /// The public half, as the app takes it.
    [[nodiscard]] crypto::MinisignKey key() const
    {
        const auto line = crypto::to_base64("Ed" + id_ + secret_.public_key().bytes());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): a key's line, its id 8 bytes
        return *crypto::MinisignKey::from_base64(line);
    }

    /// A minisign signature file for ``message``: prehashed ("ED"), as
    /// minisign and tools/sign_release.py make one, or the legacy form
    /// ("Ed") the app refuses.
    [[nodiscard]] std::string sign(std::string_view message, std::string_view trusted_comment,
                                   std::string_view algorithm = "ED") const
    {
        const std::string signed_bytes =
            algorithm == "ED" ? crypto::blake2b512(message) : std::string(message);
        const std::string signature = secret_.sign(signed_bytes);
        const std::string global = secret_.sign(signature + std::string(trusted_comment));
        return "untrusted comment: signature from a throwaway test key\n"
               + crypto::to_base64(std::string(algorithm) + id_ + signature) + "\ntrusted comment: "
               + std::string(trusted_comment) + "\n" + crypto::to_base64(global) + "\n";
    }

    /// Write ``SHA2-256SUMS`` (each name with its digest) and its signature
    /// ``SHA2-256SUMS.sig`` for SeventhSlide ``version`` into ``dir``.
    void publish_sums(const std::filesystem::path& dir, std::string_view version,
                      const std::vector<std::pair<std::string, std::string>>& digests) const
    {
        std::string sums;
        for (const auto& [name, digest] : digests) {
            sums += digest + "  " + name + "\n";
        }
        std::filesystem::create_directories(dir);
        std::ofstream{dir / "SHA2-256SUMS", std::ios::binary} << sums;
        std::ofstream{dir / "SHA2-256SUMS.sig", std::ios::binary}
            << sign(sums, "SeventhSlide " + std::string(version));
    }

private:
    crypto::SigningKey secret_ = crypto::SigningKey::generate();
    std::string id_ = "test-key";
};

}  // namespace seventhslide::test
