#pragma once

// A signage machine updating itself from SeventhSlide's releases on GitHub,
// with nobody at it, whatever the computers that manage it run.
//
// A check reads GitHub's list of releases (app::get_release_list), soon after
// it starts, once a day, and when an editor asks (``check``). It takes the
// newest release on its channel (``UpdateSettings::channel``, stable unless
// set to beta) that is newer than the version it runs, and never goes back:
// a machine on a beta set to stable takes the next final release past it.
// A release is taken only when GitHub lists this build's package in it, with
// its checksums (SHA2-256SUMS) and their signature, and once those checksums
// are read and found signed with the release key for its version
// (app::SignedReleaseFetch); else the next newest is taken, and the newest
// says why it is not. Only the list asks GitHub's API; all else is fetched
// from the releases' files.
//
// An update found is fetched and installed by itself, as soon as it is here
// or when its update hours next begin, and never while a program is
// arriving; or, where that is turned off (``set_settings``), it waits for an
// editor's Update Now (``update_now``), which does not wait for the hours
// either, and may name any version newer than this whose release is signed.
// It fetches this build's package from GitHub itself, kept only when it has
// the digest the signed checksums give it (app::VerifiedDownload), so no
// computer can hand a machine a file to install. It fetches the release it
// runs too, to go back to; a version that was never released has none, and is
// replaced without. Putting the package in place is ``IUpdateInstaller``'s,
// set up on the machine once; a machine without one says it must be updated
// by hand. A build that cannot update at all (no release key, or no package
// of its own) asks GitHub nothing.
//
// A list that fails is tried again after a while when there is none from
// before; else the one from before stands until the next check, so what was
// downloaded from it still installs. GitHub refusing a network that asks too
// often is not asked again before the next check. Checksums or a download
// that failed are fetched again after a while. An install that fails is
// tried again a day later, as each try takes the screens away, and a version
// the machine went back from (``IUpdateInstaller::went_back_from``) is never
// installed again by itself. Update Now tries any of them at once.
//
// Seam: Qt Core and Network.

#include "signed_release_fetch.hpp"
#include "verified_download.hpp"

#include <seventhslide/crypto/minisign.hpp>
#include <seventhslide/library/store_file.hpp>
#include <seventhslide/update/releases.hpp>
#include <seventhslide/update/update_settings.hpp>

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThreadPool>
#include <QTime>
#include <QTimer>
#include <QUrl>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::machine {

/// What puts a staged update (update/staged_update.hpp) in place with nobody
/// there to allow it.
class IUpdateInstaller {
public:
    IUpdateInstaller() = default;
    virtual ~IUpdateInstaller() = default;
    IUpdateInstaller(const IUpdateInstaller&) = delete;
    IUpdateInstaller& operator=(const IUpdateInstaller&) = delete;
    IUpdateInstaller(IUpdateInstaller&&) = delete;
    IUpdateInstaller& operator=(IUpdateInstaller&&) = delete;

    /// Why it cannot install here, in words for an editor; empty when it can.
    [[nodiscard]] virtual std::string why_not() const = 0;
    /// The folder an update is staged in.
    [[nodiscard]] virtual std::filesystem::path staging() const = 0;
    /// Install what is staged. ``done`` gets why it was not installed, or
    /// nothing: the new version runs once this one has ended and starts again.
    virtual void install(std::function<void(std::string)> done) = 0;
    /// The version running was just installed, and is still on trial: it is
    /// gone back from if it cannot run for a while.
    [[nodiscard]] virtual bool on_trial() const = 0;
    /// The version running has run long enough to be kept; ``done`` gets
    /// whether its trial is over.
    virtual void passed(std::function<void(bool kept)> done) = 0;
    /// The version that would not run, and that this one took the place of
    /// again; none for none.
    [[nodiscard]] virtual std::optional<update::Version> went_back_from() const = 0;
};

class MachineUpdater final : public QObject {
    Q_OBJECT

public:
    struct Options {
        /// The version running, this build's file of a release, and the key
        /// releases are signed with: none for a build that cannot update.
        update::Version running;
        std::string package_file;
        std::optional<crypto::MinisignKey> key;
        /// Outlives this; none on a system that has no unattended install.
        IUpdateInstaller* installer = nullptr;
        /// Where GitHub lists the releases (app::AppUpdater::k_releases_url),
        /// and the repository its links must point into.
        QUrl releases_url;
        update::Repository repository;
        /// Where a release keeps its file ``name`` (update::release_file_url).
        std::function<QUrl(const update::Version& version, std::string_view name)> file_url;
        /// Where its settings are kept. A file there that cannot be read, or
        /// is damaged, is left as it is: nothing is installed by itself until
        /// an editor sets it, and what is set lasts the run.
        std::filesystem::path kept;
        /// A program is arriving: nothing is installed meanwhile.
        std::function<bool()> busy;
        /// The machine's clock.
        std::function<QTime()> clock;
        /// How often the hours are looked at, how often it checks by itself,
        /// how long a list or a fetch that failed and an install that failed
        /// each wait, and how long a version just installed runs to be kept.
        int look_ms = 60 * 1000;
        int check_ms = 24 * 60 * 60 * 1000;
        int retry_ms = 30 * 60 * 1000;
        int install_again_ms = 24 * 60 * 60 * 1000;
        int trial_ms = 10 * 60 * 1000;
    };

    enum class State {
        /// Nothing is known: no list of releases was read yet, or the newest
        /// on its channel is not taken (``trouble`` says why).
        unknown,
        /// No newer release is on its channel.
        current,
        /// Found, and left for an editor to install.
        available,
        downloading,
        /// Downloaded; its hours, or a program arriving, hold it.
        waiting,
        installing,
        /// The last try failed; ``why`` says how.
        failed,
        /// It cannot update itself; ``why`` says so. With no version, it
        /// does not check either.
        cannot,
    };

    explicit MachineUpdater(Options options, QObject* parent = nullptr);
    ~MachineUpdater() override;
    MachineUpdater(const MachineUpdater&) = delete;
    MachineUpdater& operator=(const MachineUpdater&) = delete;
    MachineUpdater(MachineUpdater&&) = delete;
    MachineUpdater& operator=(MachineUpdater&&) = delete;

    /// Check now: a check already under way is the one asked for.
    void check();
    /// An editor on this network says to update to ``version`` now: taken
    /// when that is newer than this, whatever its channel.
    void update_now(const std::string& version);

    [[nodiscard]] const update::UpdateSettings& settings() const noexcept { return settings_; }
    /// Whether it installs updates by itself, when, and from which channel.
    void set_settings(const update::UpdateSettings& settings);
    /// The channel it takes releases from: stable until set.
    [[nodiscard]] update::Channel channel() const noexcept
    {
        return settings_.channel.value_or(update::Channel::stable);
    }

    [[nodiscard]] State state() const noexcept { return state_; }
    /// The newer version it found, or cannot update to; empty for none.
    [[nodiscard]] std::string version() const { return target_ ? target_->text() : std::string(); }
    [[nodiscard]] const std::string& why() const noexcept { return why_; }
    /// A check is under way: the list of releases, or the checksums of the
    /// release it names.
    [[nodiscard]] bool checking() const noexcept { return list_ != nullptr || finding_ != nullptr; }
    /// When a list of releases was last read (ISO 8601, UTC); empty for
    /// never.
    [[nodiscard]] const std::string& checked() const noexcept { return checked_; }
    /// Why the last check came to nothing, or why the newest release on its
    /// channel is not taken; empty for neither.
    [[nodiscard]] const std::string& trouble() const noexcept
    {
        if (!list_trouble_.empty()) {
            return list_trouble_;
        }
        return sums_trouble_.empty() ? passed_over_ : sums_trouble_;
    }
    /// What its status says: ``{"state": "waiting", "version": "1.4.0",
    /// "why": "", "channel": "stable", "checking": false, "checked":
    /// "2026-11-30T09:00:00Z", "trouble": "", "from": "02:00"}`` (``from``:
    /// when its hours next begin).
    [[nodiscard]] nlohmann::json status() const;

signals:
    /// What its status says, or its settings, changed.
    void changed();
    /// Installing began: the program is about to be replaced.
    void install_began();
    /// It was installed: the program ends, to start again as the new version.
    void installed();
    /// It was not: the machine goes on as it was.
    void not_installed();

private:
    /// A release that is signed: its checksums as they came, and the digest
    /// they give this build's package.
    struct Found {
        update::Version version;
        std::string sums;
        std::string signature;
        std::string sha256;
    };
    /// What fetching a release's checksums came to: the release, or none when
    /// they are not signed for it or give this build's package no digest; or
    /// ``trouble``, why it is not known.
    struct Sums {
        std::optional<Found> found;
        std::string trouble;
    };

    /// End the trial of the version running once it has run long enough.
    void end_trial_later();
    /// Do what there is to do now.
    void look();
    /// Read GitHub's list of releases, unless that is under way.
    void list();
    void listed(QNetworkReply* reply);
    /// Whether ``release`` may be taken: it lists this build's package and
    /// signed checksums, and was not put off or found unsigned.
    [[nodiscard]] bool takes(const update::Release& release) const;
    /// Look for ``version``: whether its checksums are signed.
    void find(const update::Version& version);
    void found(const update::Version& version, Sums sums);
    /// Whether this build updates at all: it has the release key, and a
    /// package of its own.
    [[nodiscard]] bool updates_at_all() const;
    /// Why it cannot update itself here; empty when it can.
    [[nodiscard]] std::string why_cannot() const;
    /// How it stands: ``state``, of ``target``.
    void settle(State state, std::optional<update::Version> target, std::string why = {});
    void set_state(State state, std::string why = {});
    /// Say so when its status changed.
    void tell();
    /// Fetch ``release`` and the version running into the staging folder.
    void fetch(const Found& release);
    /// Fetch the checksums of ``version``, kept in ``into`` while they come.
    void fetch_sums(QPointer<app::SignedReleaseFetch>& into, const update::Version& version,
                    std::function<void(Sums)> done);
    /// Put ``release`` in the staging folder, whole; ``done`` once it is.
    void stage(const Found& release, std::function<void()> done);
    void staged(const update::Version& version, bool running_too);
    /// What was being fetched failed: nothing is done for a while, but by
    /// ``check`` and Update Now.
    void fetch_failed(const std::string& why);
    /// Ask for ``next``, staged whole, to be installed, when nothing holds it.
    void install(const update::Version& next);
    void install_failed(const update::Version& version, const std::string& why);
    /// Remove what is staged of any version but these.
    void sweep(const update::Version& next) const;

    Options options_;
    QNetworkAccessManager network_;
    QThreadPool hashing_;
    QTimer look_;
    QTimer check_;
    /// Something failed: nothing is done until this ends.
    QTimer hold_;
    library::JsonStoreFile kept_;
    update::UpdateSettings settings_;
    /// The releases GitHub listed last; none before a list was read.
    std::optional<std::vector<update::Release>> listed_;
    /// The list is to be read again, at the next look.
    bool list_due_ = true;
    /// The version Update Now asked for.
    std::optional<update::Version> asked_;
    /// The versions not installed by itself, why, and which failed install
    /// it was.
    struct PutOff {
        std::string why;
        int install = 0;
    };
    std::map<update::Version, PutOff> put_off_;
    int installs_failed_ = 0;
    /// The versions whose checksums were not signed for them, or give this
    /// build's package no digest.
    std::set<update::Version> unsigned_;
    std::string checked_;
    /// Why the last list came to nothing: only a list read clears it.
    std::string list_trouble_;
    /// Why the last checksums fetched came to nothing.
    std::string sums_trouble_;
    /// Why the newest release on its channel is not taken, as last looked.
    std::string passed_over_;
    State state_ = State::unknown;
    std::string why_;
    std::optional<update::Version> target_;
    /// The release the last check found.
    std::optional<Found> found_;
    /// The release staged whole, and whether the running one is beside it.
    std::optional<update::Version> staged_;
    bool staged_running_ = false;
    /// The version being looked for, fetched or installed now.
    std::optional<update::Version> working_;
    /// Its status as last told.
    nlohmann::json told_;
    QPointer<QNetworkReply> list_;
    /// The checksums of the release looked for, and of one being fetched.
    QPointer<app::SignedReleaseFetch> finding_;
    QPointer<app::SignedReleaseFetch> fetch_;
    QPointer<app::VerifiedDownload> download_;
};

/// How a machine's updates stand (``MachineUpdater::status``), in words.
[[nodiscard]] std::string update_said(const nlohmann::json& status);

}  // namespace seventhslide::machine
