#pragma once

// What a signage machine's updates are tested with: published releases
// (file:// folders, signed with a throwaway key, and GitHub's list of them),
// and an installer that installs nothing.

#include "app_updater.hpp"
#include "signed_release.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/machine/updater.hpp>
#include <seventhslide/update/releases.hpp>
#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/update/staged_update.hpp>
#include <seventhslide/version.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <QString>
#include <QUrl>

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test::signage_update {

inline const std::string k_deb = "seventhslide-ubuntu-24.04-amd64.deb";

inline update::Version v(std::string_view text)
{
    const auto version = update::parse_version(text);
    REQUIRE(version.has_value());
    return *version;  // NOLINT(bugprone-unchecked-optional-access): just required
}

/// Every file of a release: its checksums, their signature and the package.
inline const std::vector<std::string> k_all_files = {std::string(update::k_sums_file),
                                                     std::string(update::k_sums_signature_file), k_deb};

/// What releases are published, the key they are signed with, and GitHub's
/// list of them (``list_url``), as the machine's check reads it.
struct Releases {
    TempDir dir;
    TestReleaseKey key;
    /// Each release listed, and the files listed of it.
    std::map<std::string, std::vector<std::string>> listed;

    /// None yet, and GitHub lists none.
    Releases() { list_all(); }

    /// What the package of ``version`` holds.
    static std::string package_of(const std::string& version) { return "SeventhSlide " + version; }
    /// Publish ``version``, its package's digest ``digest`` (its own when
    /// empty), listing ``files`` of it.
    void publish(const std::string& version, const std::string& digest = {},
                 const std::vector<std::string>& files = k_all_files)
    {
        key.publish_sums(dir.path / version, version,
                         {{k_deb, digest.empty() ? crypto::sha256_hex(package_of(version)) : digest}});
        std::ofstream{dir.path / version / k_deb, std::ios::binary} << package_of(version);
        list(version, files);
    }
    /// List ``version`` with ``files``, whatever is in its folder.
    void list(const std::string& version, const std::vector<std::string>& files = k_all_files)
    {
        listed[version] = files;
        list_all();
    }
    /// Write GitHub's list of what is listed, as its API answers.
    void list_all() const
    {
        const auto repo = app::AppUpdater::repository();
        auto out = nlohmann::json::array();
        for (const auto& [text, names] : listed) {
            const auto release = v(text);
            auto assets = nlohmann::json::array();
            for (const auto& name : names) {
                assets.push_back({{"name", name},
                                  {"size", 1},
                                  {"browser_download_url", update::release_file_url(repo, release, name)}});
            }
            out.push_back({{"tag_name", "v" + text},
                           {"html_url", update::release_page_url(repo, release)},
                           {"prerelease", release.is_beta()},
                           {"assets", std::move(assets)}});
        }
        std::ofstream{dir.path / "list.json"} << out.dump();
    }
    /// Where GitHub's list of them is.
    [[nodiscard]] QUrl list_url() const
    {
        return QUrl::fromLocalFile(QString::fromStdString((dir.path / "list.json").string()));
    }
    [[nodiscard]] std::function<QUrl(const update::Version&, std::string_view)> url() const
    {
        return [root = dir.path](const update::Version& version, std::string_view name) {
            return QUrl::fromLocalFile(QString::fromStdString((root / version.text() / name).string()));
        };
    }
};

/// Installs nothing: says what it was asked, when it was.
struct FakeInstaller final : machine::IUpdateInstaller {
    TempDir dir;
    std::string cannot;
    bool trial = false;
    int kept = 0;
    std::optional<update::Version> back;
    /// Each request staged as an install began, and its answer.
    std::vector<update::UpdateRequest> asked;
    std::function<void(std::string)> done;

    [[nodiscard]] std::string why_not() const override { return cannot; }
    [[nodiscard]] std::filesystem::path staging() const override { return dir.path; }
    void install(std::function<void(std::string)> answer) override
    {
        const auto request = update::staged_request(dir.path);
        REQUIRE(request.has_value());
        asked.push_back(*request);
        done = std::move(answer);
    }
    [[nodiscard]] bool on_trial() const override { return trial; }
    /// Whether a trial can be ended, as it is.
    bool can_end_trial = true;
    void passed(std::function<void(bool kept)> ended) override
    {
        ++kept;
        ended(can_end_trial);
    }
    [[nodiscard]] std::optional<update::Version> went_back_from() const override { return back; }
};

/// The version this build runs, as the computers of the tests below do: the
/// one their Update Now names.
inline std::string editors_version()
{
    return std::string(version_string());
}

/// A machine running 0.0.1, and the releases it checks.
struct OlderMachine {
    /// A final release newer than it.
    static constexpr const char* k_newer = "0.0.2";

    Releases releases;
    FakeInstaller installer;

    [[nodiscard]] machine::MachineUpdater::Options options()
    {
        machine::MachineUpdater::Options o;
        o.running = v("0.0.1");
        o.package_file = k_deb;
        o.key = releases.key.key();
        o.installer = &installer;
        o.releases_url = releases.list_url();
        o.repository = app::AppUpdater::repository();
        o.file_url = releases.url();
        o.look_ms = 100;
        return o;
    }
};

}  // namespace seventhslide::test::signage_update
