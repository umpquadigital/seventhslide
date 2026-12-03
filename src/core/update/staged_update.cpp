#include "seventhslide/update/staged_update.hpp"

#include "seventhslide/update/signed_release.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <system_error>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace seventhslide::update {
namespace {

using nlohmann::json;

/// A request, checksums or a signature is far smaller.
constexpr std::size_t k_max_text = 64 * 1024;

[[nodiscard]] std::optional<Version> version_in(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? parse_version(it->get_ref<const std::string&>()) : std::nullopt;
}

}  // namespace

std::string UpdateRequest::to_text() const
{
    json out{{"version", version.text()}};
    if (replaces) {
        out["replaces"] = replaces->text();
    }
    return out.dump() + "\n";
}

std::optional<UpdateRequest> UpdateRequest::from_text(std::string_view text)
{
    const auto j = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (!j.is_object()) {
        return std::nullopt;
    }
    const auto version = version_in(j, "version");
    if (!version || (j.contains("replaces") && !version_in(j, "replaces"))) {
        return std::nullopt;
    }
    return UpdateRequest{*version, version_in(j, "replaces")};
}

std::optional<std::string> read_plain_file(const std::filesystem::path& path, std::size_t max_bytes)
{
#if defined(_WIN32)
    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec))) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    std::string out{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return in && out.size() <= max_bytes ? std::optional(std::move(out)) : std::nullopt;
#else
    // Opened before it is looked at, so what was looked at is what is read;
    // and without waiting, should it be a pipe.
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return std::nullopt;
    }
    std::optional<std::string> out;
    struct stat what {};
    if (::fstat(fd, &what) == 0 && S_ISREG(what.st_mode)) {
        std::string bytes(max_bytes + 1, '\0');
        std::size_t got = 0;
        ssize_t n = 0;
        while (got < bytes.size() && (n = ::read(fd, bytes.data() + got, bytes.size() - got)) > 0) {
            got += static_cast<std::size_t>(n);
        }
        if (n >= 0 && got <= max_bytes) {
            bytes.resize(got);
            out = std::move(bytes);
        }
    }
    ::close(fd);
    return out;
#endif
}

std::optional<UpdateRequest> staged_request(const std::filesystem::path& folder)
{
    const auto text = read_plain_file(folder / k_staged_request, k_max_text);
    return text ? UpdateRequest::from_text(*text) : std::nullopt;
}

std::optional<StagedPackage> check_staged(const std::filesystem::path& folder, const Version& version,
                                          const std::string& package_file, const crypto::MinisignKey& key)
{
    if (package_file.empty()) {
        return std::nullopt;
    }
    const auto own = folder / version.text();
    const auto sums = read_plain_file(own / k_sums_file, k_max_text);
    const auto signature = read_plain_file(own / k_sums_signature_file, k_max_text);
    if (!sums || !signature) {
        return std::nullopt;
    }
    const auto checksums = signed_checksums(*sums, *signature, key, version);
    if (!checksums) {
        return std::nullopt;
    }
    const auto digest = checksums->find(package_file);
    if (digest == checksums->end()) {
        return std::nullopt;
    }
    return StagedPackage{own / package_file, digest->second};
}

}  // namespace seventhslide::update
