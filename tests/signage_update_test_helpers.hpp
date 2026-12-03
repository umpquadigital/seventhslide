#pragma once

// What a signage machine's updates are tested with: published releases
// (file:// folders, signed with a throwaway key), and an installer that
// installs nothing.

#include "signed_release.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/machine/updater.hpp>
#include <seventhslide/update/releases.hpp>
#include <seventhslide/update/staged_update.hpp>
#include <seventhslide/version.hpp>

#include <catch2/catch_test_macros.hpp>

#include <QString>
#include <QUrl>

#include <filesystem>
#include <fstream>
#include <functional>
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

/// What releases are published, and the key they are signed with.
struct Releases {
    TempDir dir;
    TestReleaseKey key;

    /// What the package of ``version`` holds.
    static std::string package_of(const std::string& version) { return "SeventhSlide " + version; }
    void publish(const std::string& version, const std::string& digest = {}) const
    {
        key.publish_sums(dir.path / version, version,
                         {{k_deb, digest.empty() ? crypto::sha256_hex(package_of(version)) : digest}});
        std::ofstream{dir.path / version / k_deb, std::ios::binary} << package_of(version);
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

/// The version this build runs, as the editors of the tests below do.
inline std::string editors_version()
{
    return std::string(version_string());
}

/// An older machine on a network with an editor of this version.
struct OlderMachine {
    Releases releases;
    FakeInstaller installer;

    [[nodiscard]] machine::MachineUpdater::Options options()
    {
        machine::MachineUpdater::Options o;
        o.running = v("0.0.1");
        o.package_file = k_deb;
        o.key = releases.key.key();
        o.installer = &installer;
        o.file_url = releases.url();
        o.look_ms = 100;
        return o;
    }
};

}  // namespace seventhslide::test::signage_update
