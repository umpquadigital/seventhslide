#include "seventhslide/update/signed_release.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/update/release_key.hpp"

namespace seventhslide::update {

std::optional<crypto::MinisignKey> release_key()
{
    if (k_release_key.empty()) {
        return std::nullopt;
    }
    return crypto::MinisignKey::from_base64(k_release_key);
}

std::string release_signature_comment(const Version& version)
{
    return "SeventhSlide " + version.text();
}

std::optional<std::map<std::string, std::string>> signed_checksums(
    std::string_view sums, std::string_view signature, const crypto::MinisignKey& key,
    const Version& version)
{
    if (key.verify(sums, signature) != release_signature_comment(version)) {
        return std::nullopt;
    }
    return crypto::parse_sha256sums(sums);
}

} // namespace seventhslide::update
