// A signage machine's own updates; see updater.hpp.

#include "seventhslide/machine/updater.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/link/off_thread.hpp>
#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/update/staged_update.hpp>
#include <seventhslide/update/update_target.hpp>
#include <seventhslide/util/atomic_file.hpp>

#include <QDateTime>
#include <QLoggingCategory>

#include <algorithm>
#include <chrono>
#include <system_error>
#include <utility>
#include <vector>

namespace seventhslide::machine {
namespace {

Q_LOGGING_CATEGORY(lc_updater, "seventhslide.signage.update")

namespace fs = std::filesystem;
using nlohmann::json;

/// More than any package holds.
constexpr qint64 k_max_package_bytes = 4LL * 1024 * 1024 * 1024;
/// A large package on a slow network, as long as something keeps arriving.
constexpr std::chrono::milliseconds k_package_timeout{120'000};

const char* state_name(MachineUpdater::State state)
{
    using State = MachineUpdater::State;
    switch (state) {
    case State::unknown:
        return "unknown";
    case State::current:
        return "current";
    case State::ahead:
        return "ahead";
    case State::available:
        return "available";
    case State::downloading:
        return "downloading";
    case State::waiting:
        return "waiting";
    case State::installing:
        return "installing";
    case State::failed:
        return "failed";
    case State::cannot:
        return "cannot";
    }
    return "unknown";
}

std::string could_not_reach(const QString& detail)
{
    return "This machine could not reach GitHub: " + detail.toStdString();
}

}  // namespace

MachineUpdater::MachineUpdater(Options options, QObject* parent) : QObject(parent), options_(std::move(options)), kept_(options_.kept)
{
    if (!options_.clock) {
        options_.clock = [] { return QTime::currentTime(); };
    }
    hashing_.setMaxThreadCount(1);
    if (const auto got = kept_.read(); got.state != library::StoreFileRead::State::Missing) {
        const auto kept = update::UpdateSettings::from_json(got.doc);
        if (got.state == library::StoreFileRead::State::Read && !kept) {
            kept_.found_damaged("they are no update settings");
        }
        // Perhaps not to update by itself.
        settings_ = kept.value_or(update::UpdateSettings{.automatic = false, .hours = {}});
        if (kept_.refusing()) {
            qCWarning(lc_updater).noquote()
                << "How this machine's updates are set cannot be read, and is left as it is:"
                << QString::fromStdString(kept_.path().string());
        }
    }
    look_.setInterval(options_.look_ms);
    connect(&look_, &QTimer::timeout, this, &MachineUpdater::look);
    look_.start();
    check_.setInterval(options_.check_ms);
    connect(&check_, &QTimer::timeout, this, &MachineUpdater::check);
    check_.start();
    hold_.setSingleShot(true);
    connect(&hold_, &QTimer::timeout, this, &MachineUpdater::look);
    look_for_again_.setSingleShot(true);
    connect(&look_for_again_, &QTimer::timeout, this, &MachineUpdater::check);
    told_ = status();
    if (options_.installer == nullptr) {
        return;
    }
    if (const auto back = options_.installer->went_back_from()) {
        put_off_[*back] = {"SeventhSlide " + back->text() + " would not run on this machine, which went back to "
                           + options_.running.text() + "."};
    }
    if (options_.installer->on_trial()) {
        end_trial_later();
    }
}

void MachineUpdater::end_trial_later()
{
    QTimer::singleShot(options_.trial_ms, this, [this] {
        options_.installer->passed([self = QPointer(this)](bool kept) {
            if (!self) {
                return;
            }
            if (kept) {
                qCInfo(lc_updater).noquote() << "SeventhSlide"
                                             << QString::fromStdString(self->options_.running.text())
                                             << "has run long enough: it is kept.";
                return;
            }
            qCWarning(lc_updater) << "The trial of the version running could not be ended: it is tried again.";
            self->end_trial_later();
        });
    });
}

MachineUpdater::~MachineUpdater()
{
    // Before the network manager they fetch with.
    delete fetch_.data();
    delete download_.data();
    hashing_.waitForDone();
}

void MachineUpdater::heard(const std::string& who, const std::string& app)
{
    const auto version = update::parse_version(app);
    if (!version) {
        return;
    }
    const auto [it, first] = editors_.try_emplace(who, *version);
    if (!first && it->second == *version) {
        return;
    }
    it->second = *version;
    check_due_ = true;
    look();
}

void MachineUpdater::keep_editors(const std::set<std::string>& who)
{
    if (std::erase_if(editors_, [&](const auto& editor) { return !who.contains(editor.first); }) > 0) {
        look();
    }
}

void MachineUpdater::forget_editors()
{
    editors_.clear();
    asked_.reset();
    unpublished_.clear();
    checked_.clear();
    hold_.stop();
    look();
}

void MachineUpdater::check()
{
    if (checking_) {
        return;
    }
    unpublished_.clear();
    hold_.stop();
    check_due_ = true;
    look();
}

void MachineUpdater::update_now(const std::string& version, const std::string& app)
{
    const auto to = update::parse_version(version);
    const auto theirs = update::parse_version(app);
    if (!to || !theirs || !(*to > options_.running)) {
        return;
    }
    if (*to > *theirs && std::ranges::none_of(editors_, [&](const auto& editor) { return *to <= editor.second; })) {
        return;
    }
    asked_ = to;
    put_off_.erase(*to);
    unpublished_.erase(*to);
    hold_.stop();
    look();
}

void MachineUpdater::set_settings(const update::UpdateSettings& settings)
{
    if (settings == settings_) {
        return;
    }
    settings_ = settings;
    if (!kept_.write(settings_.to_json())) {
        qCWarning(lc_updater) << "The update settings could not be kept on this machine's disk.";
    }
    emit changed();
    look();
}

json MachineUpdater::status() const
{
    json out{{"state", state_name(state_)}, {"version", version()}, {"why", why_},
             {"checking", checking_},       {"checked", checked_},  {"trouble", trouble_}};
    if (state_ == State::waiting && settings_.hours) {
        out["from"] = update::clock_text(settings_.hours->from);
    }
    return out;
}

void MachineUpdater::tell()
{
    if (auto now = status(); now != told_) {
        told_ = std::move(now);
        emit changed();
    }
}

void MachineUpdater::set_state(State state, std::string why)
{
    state_ = state;
    why_ = std::move(why);
    tell();
}

void MachineUpdater::settle(State state, std::optional<update::Version> target, std::string why)
{
    target_ = std::move(target);
    set_state(state, std::move(why));
}

std::string MachineUpdater::why_cannot() const
{
    if (!options_.key || update::installer_for(options_.package_file) == update::Installer::none) {
        return "This build of SeventhSlide cannot update itself. Update it by hand.";
    }
    if (options_.installer == nullptr) {
        return "A machine on this system cannot update itself yet. Update it by hand.";
    }
    return options_.installer->why_not();
}

void MachineUpdater::look()
{
    if (working_ || hold_.isActive()) {
        return;
    }
    std::vector<update::Version> all;
    std::vector<update::Version> taken;
    for (const auto& [who, version] : editors_) {
        all.push_back(version);
        if (!put_off_.contains(version) && !unpublished_.contains(version)) {
            taken.push_back(version);
        }
    }
    const auto stands = update::standing(options_.running, all);
    auto target = update::standing(options_.running, taken).target;
    // The one asked for, and no other in its place, until it is installed or
    // cannot be.
    if (asked_) {
        target = asked_;
    }
    const auto newest = target ? target : stands.target;
    if (!newest) {
        trouble_.clear();
        if (all.empty()) {
            check_due_ = false;
            settle(State::unknown, {});
            return;
        }
        check_done();
        settle(stands.ahead ? State::ahead : State::current, {});
        return;
    }
    if (auto why = why_cannot(); !why.empty()) {
        check_done();
        settle(State::cannot, newest, std::move(why));
        return;
    }
    if (!target) {
        // Each one newer than this is left alone: the newest says why.
        check_done();
        if (const auto off = put_off_.find(*newest); off != put_off_.end()) {
            settle(State::failed, newest, off->second.why);
            return;
        }
        trouble_ = "SeventhSlide " + newest->text() + " is not a published release.";
        settle(State::unknown, {});
        return;
    }
    if (check_due_ || !found_ || found_->version != *target) {
        find(*target);
        return;
    }
    target_ = target;
    if (!settings_.automatic && asked_ != target) {
        set_state(State::available);
    } else if (staged_ == target) {
        install(*target);
    } else {
        fetch(*found_);
    }
}

void MachineUpdater::check_done()
{
    if (check_due_) {
        check_due_ = false;
        trouble_.clear();
        checked_ = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    }
}

void MachineUpdater::find(const update::Version& version)
{
    working_ = version;
    check_due_ = true;
    checking_ = true;
    tell();
    fetch_sums(version, [this, version](Sums sums) { found(version, std::move(sums)); });
}

void MachineUpdater::found(const update::Version& version, Sums sums)
{
    working_.reset();
    checking_ = false;
    const bool known = found_ && found_->version == version;
    if (!sums.trouble.empty()) {
        check_due_ = false;
        trouble_ = sums.trouble;
        qCWarning(lc_updater).noquote() << QString::fromStdString(trouble_);
        if (known) {
            look();
            return;
        }
        hold_.start(options_.retry_ms);
        set_state(target_ ? state_ : State::unknown, target_ ? why_ : std::string());
        return;
    }
    check_done();
    if (sums.found) {
        found_ = std::move(sums.found);
    } else {
        unpublished_.insert(version);
        look_for_again_.start(options_.retry_ms);
        if (known) {
            found_.reset();
        }
        if (asked_ == version) {
            asked_.reset();
        }
    }
    look();
}

void MachineUpdater::fetch(const Found& release)
{
    const auto version = release.version;
    working_ = version;
    staged_.reset();
    set_state(State::downloading);
    sweep(version);
    stage(release, [this, version] {
        fetch_sums(options_.running, [this, version](Sums sums) {
            if (!sums.trouble.empty()) {
                fetch_failed(sums.trouble);
            } else if (sums.found) {
                stage(*sums.found, [this, version] { staged(version, true); });
            } else {
                staged(version, false);
            }
        });
    });
}

void MachineUpdater::staged(const update::Version& version, bool running_too)
{
    working_.reset();
    staged_ = version;
    staged_running_ = running_too;
    look();
}

void MachineUpdater::install(const update::Version& next)
{
    if (options_.busy && options_.busy()) {
        set_state(State::waiting, "A program is arriving.");
        return;
    }
    const auto now = options_.clock();
    if (settings_.hours && asked_ != next && !settings_.hours->contain(now.hour() * 60 + now.minute())) {
        set_state(State::waiting);
        return;
    }
    working_ = next;
    update::UpdateRequest request{next, {}};
    if (staged_running_) {
        request.replaces = options_.running;
    }
    if (!util::write_file_atomically(options_.installer->staging() / update::k_staged_request, request.to_text())) {
        fetch_failed("The update could not be kept on this machine: its disk may be full.");
        return;
    }
    qCInfo(lc_updater).noquote() << "Installing SeventhSlide" << QString::fromStdString(next.text());
    set_state(State::installing);
    emit install_began();
    options_.installer->install([this, next](const std::string& why) {
        // Still working: nothing more is done by a program about to end.
        if (why.empty()) {
            emit installed();
            return;
        }
        install_failed(next, why);
        emit not_installed();
    });
}

void MachineUpdater::install_failed(const update::Version& version, const std::string& why)
{
    qCWarning(lc_updater).noquote() << QString::fromStdString(why);
    working_.reset();
    asked_.reset();
    // What is here of it is fetched only if it is not whole.
    staged_.reset();
    const int install = ++installs_failed_;
    put_off_[version] = {why, install};
    QTimer::singleShot(options_.install_again_ms, this, [this, version, install] {
        // Unless Update Now tried it since.
        if (const auto off = put_off_.find(version); off != put_off_.end() && off->second.install == install) {
            put_off_.erase(off);
            look();
        }
    });
    look();
}

void MachineUpdater::fetch_sums(const update::Version& version, std::function<void(Sums)> done)
{
    fetch_ = new app::SignedReleaseFetch(network_,
                                         {.signature = options_.file_url(version, update::k_sums_signature_file),
                                          .sums = options_.file_url(version, update::k_sums_file),
                                          .version = version,
                                          // NOLINTNEXTLINE(bugprone-unchecked-optional-access): look() asked
                                          .key = *options_.key},
                                         this);
    connect(fetch_, &app::SignedReleaseFetch::finished, this,
            [this, version, done = std::move(done)](app::SignedReleaseFetch::Outcome outcome, const QString& detail) {
                using Outcome = app::SignedReleaseFetch::Outcome;
                auto* fetched = fetch_.data();
                fetched->deleteLater();
                if (outcome == Outcome::failed) {
                    done({{}, could_not_reach(detail)});
                    return;
                }
                const auto digest = fetched->checksums().find(options_.package_file);
                if (outcome != Outcome::signed_release || digest == fetched->checksums().end()) {
                    done({});
                    return;
                }
                done({Found{version, fetched->sums(), fetched->signature(), digest->second}, {}});
            });
    fetch_->start();
}

void MachineUpdater::stage(const Found& release, std::function<void()> done)
{
    const auto folder = options_.installer->staging() / release.version.text();
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (!util::write_file_atomically(folder / update::k_sums_file, release.sums)
        || !util::write_file_atomically(folder / update::k_sums_signature_file, release.signature)) {
        fetch_failed("The update could not be kept on this machine: its disk may be full.");
        return;
    }
    const auto file = folder / options_.package_file;
    // Fetched before, the version this machine runs among them: not again.
    link::run_off_thread(
        this, hashing_, [file] { return crypto::sha256_hex_of_file(file); },
        [this, version = release.version, sha256 = release.sha256, file,
         done = std::move(done)](const std::optional<std::string>& here) {
            if (here == sha256) {
                done();
                return;
            }
            app::VerifiedDownload::Spec spec;
            spec.request = app::github_request(options_.file_url(version, options_.package_file));
            spec.part = file;
            spec.part += ".part";
            spec.target = file;
            spec.sha256 = sha256;
            spec.max_bytes = k_max_package_bytes;
            spec.timeout = k_package_timeout;
            download_ = new app::VerifiedDownload(network_, std::move(spec), this);
            connect(download_, &app::VerifiedDownload::finished, this,
                    [this, done](app::VerifiedDownload::Outcome outcome, const QString& detail) {
                        using Outcome = app::VerifiedDownload::Outcome;
                        download_->deleteLater();
                        switch (outcome) {
                        case Outcome::saved:
                            done();
                            return;
                        case Outcome::mismatch:
                            fetch_failed("The download did not match the checksum signed for it.");
                            return;
                        case Outcome::not_saved:
                        case Outcome::not_placed:
                            fetch_failed("The update could not be kept on this machine: its disk may be full.");
                            return;
                        case Outcome::cancelled:
                        case Outcome::stopped:
                        case Outcome::timed_out:
                            fetch_failed("The download stopped: " + detail.toStdString());
                            return;
                        }
                    });
            download_->start();
        });
}

void MachineUpdater::fetch_failed(const std::string& why)
{
    qCWarning(lc_updater).noquote() << QString::fromStdString(why);
    working_.reset();
    // What is here of it is fetched only if it is not whole, and its checksums
    // again: what failed may have been them.
    staged_.reset();
    check_due_ = true;
    hold_.start(options_.retry_ms);
    set_state(State::failed, why);
}

void MachineUpdater::sweep(const update::Version& next) const
{
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(options_.installer->staging(), ec)) {
        const auto name = entry.path().filename().string();
        if (name != next.text() && name != options_.running.text()) {
            std::error_code gone;
            fs::remove_all(entry.path(), gone);
        }
    }
}

std::string update_said(const json& status)
{
    using seventhslide::json::str_or;
    const auto state = str_or(status, "state");
    const auto version = str_or(status, "version");
    const auto why = str_or(status, "why");
    if (state == "ahead") {
        return "This machine runs a newer SeventhSlide than the computers here. Update them.";
    }
    if (state == "available") {
        return "SeventhSlide " + version + " is available. Install it from a computer, in Settings › Signage.";
    }
    if (state == "downloading") {
        return "Downloading SeventhSlide " + version + ".";
    }
    if (state == "waiting") {
        return "SeventhSlide " + version + " is downloaded. "
               + (why.empty() ? "It is installed at " + str_or(status, "from") + "." : why);
    }
    if (state == "installing") {
        return "Installing SeventhSlide " + version + ".";
    }
    if (state == "failed" || state == "cannot") {
        return "SeventhSlide " + version + " was not installed: " + why;
    }
    if (state == "unknown") {
        const auto trouble = str_or(status, "trouble");
        return trouble.empty() ? "No computer on this network has been heard yet, to check for updates." : trouble;
    }
    return "SeventhSlide is up to date.";
}

}  // namespace seventhslide::machine
