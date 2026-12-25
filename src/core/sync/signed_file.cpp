#include "seventhslide/sync/signed_file.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/sync/sync_store.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace seventhslide::sync {
namespace {

/// The role a file's writer signs it in.
constexpr std::string_view k_signed_as = "computer";

/// How long a key and a signature are in base64: every three bytes begun are
/// four characters.
constexpr std::size_t k_key_text = (crypto::PublicKey::k_size + 2) / 3 * 4;
constexpr std::size_t k_signature_text = (crypto::PublicKey::k_signature_size + 2) / 3 * 4;

std::string signed_text(const FileName& file, std::string_view digest)
{
    if (file.kind.find('\n') != std::string_view::npos || file.name.find('\n') != std::string::npos) {
        throw std::logic_error("A file's name with a line break: " + file.name);
    }
    std::string out = "SeventhSlide ";
    out.append(file.kind).append("\n").append(k_signed_as).append("\n");
    out.append(file.name).append("\n").append(digest);
    return out;
}

// The first line, around the key and the signature.
constexpr std::string_view k_before_key = R"({"format":3,"signatures":[{"as":"computer","key":")";
constexpr std::string_view k_before_signature = R"(","signature":")";
constexpr std::string_view k_after = "\"}]}\n";
constexpr std::size_t k_first_line =
    k_before_key.size() + k_key_text + k_before_signature.size() + k_signature_text + k_after.size();

std::string first_line(std::string_view key, std::string_view signature)
{
    std::string out(k_before_key);
    out.append(key).append(k_before_signature).append(signature).append(k_after);
    return out;
}

[[noreturn]] void damaged(const FileName& file, const std::string& why)
{
    throw DamagedFile("The " + std::string(file.kind) + " " + file.name + " is damaged: " + why + ".");
}

}  // namespace

std::string sign_file(const FileName& file, std::string_view body, const crypto::SigningKey& key)
{
    const auto signature = key.sign(signed_text(file, crypto::sha256_hex(body)));
    auto out = first_line(key.public_key().base64(), crypto::to_base64(signature));
    out.append(body);
    return out;
}

SignedFile read_signed(const FileName& file, std::string_view text)
{
    if (std::cmp_greater(text.size(), k_largest_store_file)) {
        damaged(file, "it is larger than any file of a library");
    }
    const auto line = text.substr(0, k_first_line);
    if (line.size() < k_first_line) {
        damaged(file, "it is not a signed file");
    }
    const auto key_text = line.substr(k_before_key.size(), k_key_text);
    const auto signature = line.substr(k_before_key.size() + k_key_text + k_before_signature.size(), k_signature_text);
    auto key = crypto::PublicKey::from_base64(key_text);
    if (!key || line != first_line(key_text, signature)) {
        damaged(file, "it is not a signed file");
    }
    const auto body = text.substr(k_first_line);
    Stamp stamp{crypto::sha256_hex(body), std::string(signature)};
    if (!is_stamp(*key, stamp, file)) {
        damaged(file, "its signature is not of this file");
    }
    return {body, std::move(*key), std::move(stamp)};
}

bool is_stamp(const crypto::PublicKey& key, const Stamp& stamp, const FileName& file)
{
    const auto signature = crypto::from_base64(stamp.signature);
    return signature && stamp.digest.size() == 64 && std::ranges::all_of(stamp.digest, util::is_lower_hex_digit)
           && key.verify(signed_text(file, stamp.digest), *signature);
}

bool same_content(std::string_view a, std::string_view b)
{
    const auto body = [](std::string_view text) { return text.substr(std::min(text.size(), k_first_line)); };
    return body(a) == body(b);
}

}  // namespace seventhslide::sync
