// A signage machine's own updates; see updater.hpp.

#include "seventhslide/machine/updater.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/link/off_thread.hpp>
#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/update/staged_update.hpp>
#include <seventhslide/util/atomic_file.hpp>

#include <QDateTime>
#include <QLoggingCategory>

#include <algorithm>
#include <chrono>
#include <iterator>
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
/// The list of releases, as the app waits for it.
constexpr std::chrono::milliseconds k_list_timeout{30'000};

const char* state_name(MachineUpdater::State state)
{
    using State = MachineUpdater::State;
    switch (state) {
    case State::unknown:
        return "unknown";
    case State::current:
        return "current";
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
    if (list_) {
        list_->disconnect(this);
        list_->abort();
        delete list_.data();
    }
    delete finding_.data();
    delete fetch_.data();
    delete download_.data();
    hashing_.waitForDone();
}

void MachineUpdater::check()
{
    if (checking()) {
        return;
    }
    unsigned_.clear();
    hold_.stop();
    list_due_ = true;
    look();
}

void MachineUpdater::update_now(const std::string& version)
{
    const auto to = update::parse_version(version);
    if (!to || !(*to > options_.running)) {
        return;
    }
    asked_ = to;
    put_off_.erase(*to);
    unsigned_.erase(*to);
    hold_.stop();
    look();
}

void MachineUpdater::set_settings(const update::UpdateSettings& settings)
{
    if (settings == settings_) {
        return;
    }
    const auto was = channel();
    settings_ = settings;
    if (!kept_.write(settings_.to_json())) {
        qCWarning(lc_updater) << "The update settings could not be kept on this machine's disk.";
    }
    // Another channel is taken at once, as Check now is.
    if (channel() != was) {
        hold_.stop();
    }
    emit changed();
    look();
}

json MachineUpdater::status() const
{
    json out{{"state", state_name(state_)},
             {"version", version()},
             {"why", why_},
             {"channel", std::string(update::channel_name(channel()))},
             {"checking", checking()},
             {"checked", checked_},
             {"trouble", trouble()}};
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

bool MachineUpdater::updates_at_all() const
{
    return options_.key && update::installer_for(options_.package_file) != update::Installer::none;
}

std::string MachineUpdater::why_cannot() const
{
    if (!updates_at_all()) {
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
        // Nothing more is done meanwhile, but whether it checks may have
        // changed.
        tell();
        return;
    }
    passed_over_.clear();
    if (!updates_at_all()) {
        settle(State::cannot, {}, why_cannot());
        return;
    }
    // Update Now waits for no list: the checksums signed for its version say
    // it is a release.
    if (list_due_ && !asked_) {
        list();
        return;
    }
    if (!listed_ && !asked_) {
        settle(State::unknown, {});
        return;
    }
    // The one asked for, and no other in its place, until it is installed or
    // cannot be.
    auto target = asked_;
    const update::Release* newest = nullptr;
    if (!asked_) {
        std::vector<update::Release> taken;
        std::ranges::copy_if(*listed_, std::back_inserter(taken), [this](const auto& r) { return takes(r); });
        if (const auto* release = update::release_to_offer(taken, channel(), options_.running)) {
            target = release->version;
        }
        newest = update::release_to_offer(*listed_, channel(), options_.running);
    }
    if (!target && newest == nullptr) {
        settle(State::current, {});
        return;
    }
    if (auto why = why_cannot(); !why.empty()) {
        // Nor can what Update Now asked for: checks go on without it.
        asked_.reset();
        settle(State::cannot, target ? *target : newest->version, std::move(why));
        return;
    }
    if (!target) {
        // Each one newer than this is left alone: the newest says why.
        if (const auto off = put_off_.find(newest->version); off != put_off_.end()) {
            settle(State::failed, newest->version, off->second.why);
            return;
        }
        passed_over_ = "SeventhSlide " + newest->version.text()
                       + (unsigned_.contains(newest->version) ? " is not signed with SeventhSlide's release key."
                                                              : " has no package for this machine.");
        settle(State::unknown, {});
        return;
    }
    if (!found_ || found_->version != *target) {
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

void MachineUpdater::list()
{
    if (list_) {
        return;
    }
    list_ = app::get_release_list(network_, options_.releases_url, k_list_timeout);
    connect(list_, &QNetworkReply::finished, this, [this, reply = list_.data()] { listed(reply); });
    tell();
}

void MachineUpdater::listed(QNetworkReply* reply)
{
    reply->deleteLater();
    list_ = nullptr;
    bool limited = false;
    if (reply->error() == QNetworkReply::NoError) {
        const QByteArray body = reply->readAll();
        const std::string_view text{body.constData(), static_cast<std::size_t>(body.size())};
        if (auto releases = update::parse_releases(text, options_.repository)) {
            listed_ = std::move(releases);
            list_due_ = false;
            list_trouble_.clear();
            sums_trouble_.clear();
            checked_ = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
            look();
            return;
        }
        list_trouble_ = "GitHub's list of releases could not be read.";
    } else if (app::github_limited(*reply)) {
        list_trouble_ = "GitHub is not answering checks from this network for now. "
                        "This machine will try again tomorrow.";
        limited = true;
    } else {
        list_trouble_ = could_not_reach(reply->errorString());
    }
    qCWarning(lc_updater).noquote() << QString::fromStdString(list_trouble_);
    // The list from before stands, so what was downloaded from it still
    // installs. GitHub refusing this network is not asked again before the
    // next check: machines that kept asking would keep it refused, the
    // operators' own checks too.
    if (listed_ || limited) {
        list_due_ = false;
    } else if (!asked_) {
        hold_.start(options_.retry_ms);
        settle(State::unknown, {});
        return;
    }
    look();
}

bool MachineUpdater::takes(const update::Release& release) const
{
    return release.file(update::k_sums_file) != nullptr && release.file(update::k_sums_signature_file) != nullptr
           && release.file(options_.package_file) != nullptr && !put_off_.contains(release.version)
           && !unsigned_.contains(release.version);
}

void MachineUpdater::find(const update::Version& version)
{
    working_ = version;
    fetch_sums(finding_, version, [this, version](Sums sums) { found(version, std::move(sums)); });
    tell();
}

void MachineUpdater::found(const update::Version& version, Sums sums)
{
    working_.reset();
    if (!sums.trouble.empty()) {
        sums_trouble_ = sums.trouble;
        qCWarning(lc_updater).noquote() << QString::fromStdString(sums_trouble_);
        hold_.start(options_.retry_ms);
        set_state(target_ ? state_ : State::unknown, target_ ? why_ : std::string());
        return;
    }
    sums_trouble_.clear();
    if (sums.found) {
        found_ = std::move(sums.found);
    } else {
        unsigned_.insert(version);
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
        fetch_sums(fetch_, options_.running, [this, version](Sums sums) {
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

void MachineUpdater::fetch_sums(QPointer<app::SignedReleaseFetch>& into, const update::Version& version,
                                std::function<void(Sums)> done)
{
    into = new app::SignedReleaseFetch(network_,
                                       {.signature = options_.file_url(version, update::k_sums_signature_file),
                                        .sums = options_.file_url(version, update::k_sums_file),
                                        .version = version,
                                        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): look() asked
                                        .key = *options_.key},
                                       this);
    connect(into, &app::SignedReleaseFetch::finished, this,
            [this, &into, version, done = std::move(done)](app::SignedReleaseFetch::Outcome outcome,
                                                           const QString& detail) {
                using Outcome = app::SignedReleaseFetch::Outcome;
                auto* fetched = into.data();
                into = nullptr;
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
    into->start();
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
    // again, from its release's files: what failed may have been them.
    staged_.reset();
    found_.reset();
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
    if (state == "cannot" && version.empty()) {
        return why;
    }
    if (state == "failed" || state == "cannot") {
        return "SeventhSlide " + version + " was not installed: " + why;
    }
    if (state == "unknown") {
        const auto trouble = str_or(status, "trouble");
        return trouble.empty() ? "This machine has not checked for updates yet." : trouble;
    }
    return "SeventhSlide is up to date.";
}

}  // namespace seventhslide::machine
