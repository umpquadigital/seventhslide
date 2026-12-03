#pragma once

// Updates installed on a Linux signage machine with nobody there, as the
// deb and the rpm set it up (packaging/linux/signage, docs/SIGNAGE_MACHINE.md).
//
// The machine's user stages an update (update/staged_update.hpp) in
// ``k_staging`` and starts ``k_update_service``, which a polkit rule lets it
// do and nothing else of the system's. That service runs, as root and apart
// from the machine's own service,
//
//     seventhslide --install-update
//
// which takes nothing staged at its word (``install_staged``): only a release
// newer than itself, whose checksums the release key signed for that version,
// is installed (the one it runs itself is installed already), by the helper the app's own updates use
// (update::k_install_helper), which holds the package to its digest on a copy
// no user can change. An older release, however well signed, is never one.
//
// The version replaced is kept in ``k_kept``, held to its own release's signed
// digest too, until the new one has run long enough (``k_passed_service``).
// Should it not, packaging/linux/signage/signage-trial, run as root before
// each start of the machine's service, puts the kept one back:
//
//   <kept>/trial/version           the version on trial
//   <kept>/trial/replaced          the version it replaced
//   <kept>/trial/replaced.deb|rpm  and its package
//   <kept>/trial/starts            how often the new one was started
//   <kept>/trial/before            the package installed before it, and the
//   <kept>/trial/installed         one installed for it, as the system's
//                                  package manager says each: a trial of a
//                                  package not installed (any more) is over
//   <kept>/went-back               the version gone back from; until another
//                                  is installed
//   <kept>/failed                  why the last install failed, in words
//
// Seam: Qt Core (QProcess), POSIX.

#include "seventhslide/machine/run.hpp"
#include "seventhslide/machine/updater.hpp"

#include <seventhslide/crypto/minisign.hpp>
#include <seventhslide/update/releases.hpp>

#include <QObject>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::machine {

inline constexpr std::string_view k_staging = "/var/lib/seventhslide-signage/update";
inline constexpr std::string_view k_kept = "/var/lib/seventhslide-update";
inline constexpr std::string_view k_update_service = "seventhslide-signage-update.service";
inline constexpr std::string_view k_passed_service = "seventhslide-signage-passed.service";

/// The machine's side: what is staged, installed by the system's service.
class ServiceInstaller final : public IUpdateInstaller {
public:
    struct Options {
        std::filesystem::path staging{k_staging};
        std::filesystem::path kept{k_kept};
        /// Started with a service's name after it; ends once that service has.
        std::vector<std::string> start{"/usr/bin/systemctl", "--no-ask-password", "start"};
        /// The service that keeps it running, set up with the package's own.
        bool set_up = kept_running();
    };

    explicit ServiceInstaller(update::Version running);
    ServiceInstaller(update::Version running, Options options);

    [[nodiscard]] std::string why_not() const override;
    [[nodiscard]] std::filesystem::path staging() const override { return options_.staging; }
    void install(std::function<void(std::string)> done) override;
    [[nodiscard]] bool on_trial() const override;
    void passed(std::function<void(bool kept)> done) override;
    [[nodiscard]] std::optional<update::Version> went_back_from() const override;

private:
    /// Start ``service``; ``done`` gets whether it did what it is for.
    void start(std::string_view service, std::function<void(bool)> done);
    [[nodiscard]] std::optional<update::Version> version_in(const std::filesystem::path& file) const;

    update::Version running_;
    Options options_;
    /// What is started is its own: gone with this.
    QObject processes_;
};

/// The root's side.
struct InstallStaged {
    std::filesystem::path staging{k_staging};
    std::filesystem::path kept{k_kept};
    update::Version running;
    std::string package_file;
    std::optional<crypto::MinisignKey> key;
    std::string helper{update::k_install_helper};
    /// The SeventhSlide package installed, as the system's package manager
    /// names its version; empty when it does not say. Unless given, as dpkg
    /// or rpm says.
    std::function<std::string()> installed;
};

/// Install what is staged; empty when it is, else why not, in words.
[[nodiscard]] std::string install_staged(InstallStaged options);

/// Whether the command line asks for ``--install-update``.
[[nodiscard]] bool asks_for_install_update(int argc, char** argv);
/// ``seventhslide --install-update``; the exit status.
[[nodiscard]] int run_install_update(int argc, char** argv);

}  // namespace seventhslide::machine
