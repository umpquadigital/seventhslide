#include "seventhslide/crypto/sha256.hpp"

#include "openssl_support.hpp"
#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <array>
#include <fstream>

namespace seventhslide::crypto {

std::string sha256(std::string_view bytes)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    openssl::check(EVP_Digest(bytes.data(), bytes.size(), digest, &size, EVP_sha256(), nullptr),
                   "SHA-256 failed");
    return std::string(reinterpret_cast<const char*>(digest), size);
}

std::string sha256_hex(std::string_view bytes)
{
    return to_hex(sha256(bytes));
}

std::optional<std::string> sha256_hex_of_file(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    Sha256 hash;
    std::array<char, 64 * 1024> buffer{};
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        hash.update(std::string_view(buffer.data(), static_cast<std::size_t>(in.gcount())));
    }
    if (in.bad()) {
        return std::nullopt;
    }
    return hash.finish_hex();
}

std::map<std::string, std::string> parse_sha256sums(std::string_view text)
{
    std::map<std::string, std::string> out;
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string_view line = text.substr(0, end);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const auto parts = util::split_ws(line);
        const auto is_hex = [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        };
        if (parts.size() == 2 && parts[0].size() == 64 && std::ranges::all_of(parts[0], is_hex)) {
            std::string name{parts[1]};
            // "*name" marks a binary file in sha256sum's own output.
            if (!name.empty() && name.front() == '*') {
                name.erase(0, 1);
            }
            out.emplace(std::move(name), util::to_lower(parts[0]));
        }
        if (end == std::string_view::npos) {
            break;
        }
        text.remove_prefix(end + 1);
    }
    return out;
}

struct Sha256::State {
    openssl::Owned<EVP_MD_CTX> ctx{EVP_MD_CTX_new()};
    bool finished = false;
};

Sha256::Sha256() : state_(std::make_unique<State>())
{
    if (!state_->ctx) {
        openssl::fail("SHA-256 failed");
    }
    openssl::check(EVP_DigestInit_ex(state_->ctx.get(), EVP_sha256(), nullptr), "SHA-256 failed");
}

Sha256::~Sha256() = default;
Sha256::Sha256(Sha256&&) noexcept = default;
Sha256& Sha256::operator=(Sha256&&) noexcept = default;

void Sha256::update(std::string_view bytes)
{
    if (!state_ || state_->finished) {
        throw std::logic_error("SHA-256 used after it finished or moved");
    }
    openssl::check(EVP_DigestUpdate(state_->ctx.get(), bytes.data(), bytes.size()), "SHA-256 failed");
}

std::string Sha256::finish_hex()
{
    if (!state_ || state_->finished) {
        throw std::logic_error("SHA-256 already finished");
    }
    // Finished whether or not it succeeds: a failed context is not used again.
    state_->finished = true;
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    openssl::check(EVP_DigestFinal_ex(state_->ctx.get(), digest, &size), "SHA-256 failed");
    return to_hex(std::string_view(reinterpret_cast<const char*>(digest), size));
}

}  // namespace seventhslide::crypto
