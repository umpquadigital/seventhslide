#include "seventhslide/update/staged_update.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/update/signed_release.hpp"
#include "seventhslide/util/read_file.hpp"

#include <nlohmann/json.hpp>

namespace seventhslide::update {
namespace {

/// A request, checksums or a signature is far smaller.
constexpr std::size_t k_max_text = 64 * 1024;

}  // namespace

std::string UpdateRequest::to_text() const
{
    nlohmann::json out{{"version", version.text()}};
    if (replaces) {
        out["replaces"] = replaces->text();
    }
    return out.dump() + "\n";
}

std::optional<UpdateRequest> UpdateRequest::from_text(std::string_view text)
{
    const auto j = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
    const auto version = parse_version(json::str_or(j, "version"));
    const auto replaces = parse_version(json::str_or(j, "replaces"));
    if (!version || (j.contains("replaces") && !replaces)) {
        return std::nullopt;
    }
    return UpdateRequest{*version, replaces};
}

std::optional<UpdateRequest> staged_request(const std::filesystem::path& folder)
{
    const auto text = util::read_file(folder / k_staged_request, k_max_text, util::Links::Refuse);
    return text ? UpdateRequest::from_text(*text) : std::nullopt;
}

std::optional<StagedPackage> check_staged(const std::filesystem::path& folder, const Version& version,
                                          const std::string& package_file, const crypto::MinisignKey& key)
{
    const auto own = folder / version.text();
    const auto sums = util::read_file(own / k_sums_file, k_max_text, util::Links::Refuse);
    const auto signature = util::read_file(own / k_sums_signature_file, k_max_text, util::Links::Refuse);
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
