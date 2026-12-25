// The app's own copy of yt-dlp; see ytdlp_updater.hpp.

#include "ytdlp_updater.hpp"

#include "off_gui.hpp"
#include "tools_controller.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/media/ytdlp.hpp>
#include <seventhslide/platform/tools.hpp>
#include <seventhslide/util/atomic_file.hpp>

#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>

#include <system_error>
#include <utility>

namespace seventhslide::app {

namespace {

const QString k_auto_key = QStringLiteral("tools/ytdlpAutoCheck");
const QString k_checked_key = QStringLiteral("tools/ytdlpChecked");
/// The digest of the newer build the last check found, and its version.
const QString k_newer_key = QStringLiteral("tools/ytdlpNewer");
const QString k_newer_version_key = QStringLiteral("tools/ytdlpNewerVersion");

/// Keep what a check found: a newer build (``digest``, ``version``), or none
/// (both empty).
void remember(const std::string& digest, const QString& version)
{
    QSettings settings;
    settings.setValue(k_checked_key, QDateTime::currentDateTimeUtc());
    if (digest.empty()) {
        settings.remove(k_newer_key);
        settings.remove(k_newer_version_key);
    } else {
        settings.setValue(k_newer_key, QString::fromStdString(digest));
        settings.setValue(k_newer_version_key, version);
    }
}

/// The release's tag in an address that /releases/latest/download/ leads
/// to: /<owner>/<repo>/releases/download/<tag>/<file>.
QString release_tag(const QUrl& url)
{
    static const QRegularExpression k_tag(QStringLiteral("/releases/download/([^/]+)/"));
    const QRegularExpressionMatch match = k_tag.match(url.path());
    return match.hasMatch() ? match.captured(1) : QString{};
}

} // namespace

YtdlpUpdater::YtdlpUpdater(ToolsController& tools)
    : tools_(tools)
    , network_(new QNetworkAccessManager(this))
    , base_(QString::fromLatin1(k_release_base))
{
    connect(&timer_, &QTimer::timeout, this, &YtdlpUpdater::on_timer);
}

YtdlpUpdater::~YtdlpUpdater()
{
    drop_reply(reply_, this);
    // A build still downloading is stopped by its own destructor, as a child.
}

void YtdlpUpdater::set_release_base(const QUrl& base)
{
    base_ = base;
}

void YtdlpUpdater::set_transfer_timeout(std::chrono::milliseconds timeout)
{
    sums_timeout_ = timeout;
    build_timeout_ = timeout;
}

std::string YtdlpUpdater::release_asset() const
{
    return media::ytdlp_release_asset(tools_.search().platform_id,
                                      QSysInfo::currentCpuArchitecture().toStdString());
}

std::filesystem::path YtdlpUpdater::managed_path() const
{
    return tools_.search().tools_dir
           / platform::tool_file_name(platform::k_tool_ytdlp, tools_.search().platform_id);
}

bool YtdlpUpdater::installed() const
{
    return platform::is_executable_file(managed_path(), tools_.search().platform_id);
}

bool YtdlpUpdater::available() const
{
    return installed() && !QSettings().value(k_newer_key).toString().isEmpty();
}

QString YtdlpUpdater::latestVersion() const
{
    return available() ? QSettings().value(k_newer_version_key).toString() : QString{};
}

bool YtdlpUpdater::autoCheck() const
{
    return QSettings().value(k_auto_key, true).toBool();
}

void YtdlpUpdater::setAutoCheck(bool on)
{
    if (on == autoCheck()) {
        return;
    }
    QSettings().setValue(k_auto_key, on);
    emit changed();
}

QDateTime YtdlpUpdater::lastChecked() const
{
    return QSettings().value(k_checked_key).toDateTime();
}

QUrl YtdlpUpdater::url_of(const QString& name) const
{
    return base_.resolved(QUrl(name));
}

void YtdlpUpdater::start(std::chrono::milliseconds first)
{
    QTimer::singleShot(first, this, [this] {
        on_timer();
        timer_.start(std::chrono::hours(1));
    });
}

void YtdlpUpdater::on_timer()
{
    const QDateTime last = lastChecked();
    const bool due = !last.isValid()
                     || last.secsTo(QDateTime::currentDateTimeUtc()) >= k_check_every_s;
    if (autoCheck() && installed() && due) {
        fetch_sums(false);
    }
}

void YtdlpUpdater::check()
{
    fetch_sums(false);
}

void YtdlpUpdater::update()
{
    fetch_sums(true);
}

QString YtdlpUpdater::uninstall()
{
    if (busy()) {
        // ``status`` is the check's progress, and stays so.
        return tr("yt-dlp is being checked or installed. Try again once that is done.");
    }
    const std::filesystem::path path = managed_path();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && !ec) {
        clearStatus();
        return {};
    }
    // Windows will not delete a program that is running, and a download or
    // a look-up would lose the program under it anywhere.
    if (tools_.jobs().has_jobs(platform::k_tool_ytdlp)) {
        return refuse_uninstall(tr("yt-dlp is downloading or looking up a link. Try again once "
                                   "that is done."));
    }
    if (tools_.jobs().has_jobs(ToolsController::version_lane(platform::k_tool_ytdlp))) {
        return refuse_uninstall(tr("yt-dlp’s version is still being read. Try again in a "
                                   "moment."));
    }
    // remove_file waits a moment for a reader (a virus scanner) to let go.
    if (!util::remove_file(path)) {
        qWarning("SeventhSlide: could not remove %s",
                 qUtf8Printable(QString::fromStdU16String(path.u16string())));
        return refuse_uninstall(tr("Could not remove yt-dlp. Something may still be using it: "
                                   "try again in a moment."));
    }
    QSettings settings;
    settings.remove(k_checked_key);
    settings.remove(k_newer_key);
    settings.remove(k_newer_version_key);
    action_.clear();
    status_.clear();
    failed_ = false;
    // Found again before ``changed``, so the page reads what downloads use now.
    tools_.refresh();
    emit changed();
    return {};
}

QString YtdlpUpdater::refuse_uninstall(const QString& why)
{
    action_ = QStringLiteral("uninstall");
    status_ = why;
    failed_ = true;
    emit changed();
    return why;
}

void YtdlpUpdater::clearStatus()
{
    if (busy() || (status_.isEmpty() && !failed_)) {
        return;
    }
    action_.clear();
    status_.clear();
    failed_ = false;
    emit changed();
}

void YtdlpUpdater::when_ready(QObject* context, std::function<void()> then)
{
    if (busy() && installing_) {
        connect(this, &YtdlpUpdater::finished, context, std::move(then),
                Qt::SingleShotConnection);
        return;
    }
    QMetaObject::invokeMethod(context, std::move(then), Qt::QueuedConnection);
}

void YtdlpUpdater::fetch_sums(bool installing)
{
    if (busy()) {
        return;
    }
    installing_ = installing;
    action_ = installing ? QStringLiteral("update") : QStringLiteral("check");
    if (release_asset().empty()) {
        // Reported from the event loop, as every other outcome is.
        QMetaObject::invokeMethod(
            this,
            [this] {
                done(false, tr("yt-dlp has no build of its own for this computer."));
            },
            Qt::QueuedConnection);
        return;
    }
    status_ = tr("Checking for updates…");
    failed_ = false;
    // A list of a few dozen lines.
    constexpr qint64 k_max_sums_bytes = 1024 * 1024;
    tag_.clear();
    reply_ = get_small(*network_, QNetworkRequest(url_of(QString::fromLatin1(k_sums_name))),
                       k_max_sums_bytes, sums_timeout_);
    // latest/download/ leads to the release's own folder, named for its tag,
    // and on from there to where GitHub keeps the file.
    connect(reply_, &QNetworkReply::redirected, this, [this](const QUrl& to) {
        if (tag_.isEmpty()) {
            tag_ = release_tag(to);
        }
    });
    connect(reply_, &QNetworkReply::finished, this, &YtdlpUpdater::on_sums);
    emit changed();
}

void YtdlpUpdater::on_sums()
{
    QNetworkReply* reply = reply_;
    reply_ = nullptr;
    reply->deleteLater();
    if (reply->error() == QNetworkReply::OperationCanceledError
        || reply->error() == QNetworkReply::TimeoutError) {
        done(false, tr("yt-dlp’s releases did not answer. Try again later."));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        done(false, tr("Could not reach yt-dlp’s releases: %1").arg(reply->errorString()));
        return;
    }
    const QByteArray body = reply->readAll();
    const auto sums = crypto::parse_sha256sums(std::string_view{body.constData(),
                                                                static_cast<std::size_t>(body.size())});
    const QString asset = QString::fromStdString(release_asset());
    const auto it = sums.find(asset.toStdString());
    if (it == sums.end()) {
        done(false, tr("yt-dlp’s latest release has no %1.").arg(asset));
        return;
    }
    if (!installed()) {
        if (installing_) {
            fetch_build(asset, it->second);
        } else {
            // Nothing to compare with: only an install would tell.
            done(true, tr("Not installed"), false);
        }
        return;
    }
    // Tens of megabytes: read off the window's thread, which draws the outputs.
    hashing_ = true;
    run_off_gui(
        this, pool_,
        [path = managed_path(), digest = it->second] {
            return crypto::sha256_hex_of_file(path) == digest;
        },
        [this, asset, digest = it->second](const OffGui<bool>& same) {
            hashing_ = false;
            on_compared(asset, digest, same.value.value_or(false));
        });
}

void YtdlpUpdater::on_compared(const QString& asset, const std::string& digest, bool same)
{
    if (same) {
        remember({}, {});
        done(true, tr("Up to date"), false);
        return;
    }
    if (!installing_) {
        remember(digest, tag_);
        done(true,
             tag_.isEmpty() ? tr("A newer yt-dlp is available")
                            : tr("yt-dlp %1 is available").arg(tag_),
             false);
        return;
    }
    fetch_build(asset, digest);
}

void YtdlpUpdater::fetch_build(const QString& asset, const std::string& digest)
{
    std::error_code ec;
    std::filesystem::create_directories(tools_.search().tools_dir, ec);
    VerifiedDownload::Spec spec;
    spec.request = QNetworkRequest(url_of(asset));
    spec.part = tools_.search().tools_dir / ".yt-dlp.download";
    // In place of the old copy in one step (util::move_file_durably), which
    // on Windows waits a moment for a reader of the old copy to let go.
    spec.target = managed_path();
    spec.sha256 = digest;
    spec.max_bytes = k_max_build_bytes;
    spec.timeout = build_timeout_;
    spec.permissions = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                       | QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther
                       | QFileDevice::ExeOther;
    download_ = new VerifiedDownload(*network_, std::move(spec), this);
    replacing_ = installed();
    status_ = replacing_ ? tr("Updating…") : tr("Installing…");
    connect(download_, &VerifiedDownload::progress, this, [this](qint64 got, qint64 total) {
        if (total > 0) {
            status_ = (replacing_ ? tr("Updating… %1%") : tr("Installing… %1%"))
                          .arg(got * 100 / total);
            emit changed();
        }
    });
    connect(download_, &VerifiedDownload::finished, this, &YtdlpUpdater::on_build_done);
    emit changed();
    download_->start();
}

void YtdlpUpdater::on_build_done(VerifiedDownload::Outcome outcome, const QString& detail)
{
    if (download_) {
        download_->deleteLater();
    }
    download_ = nullptr;
    using Outcome = VerifiedDownload::Outcome;
    switch (outcome) {
    case Outcome::saved:
        break;
    case Outcome::cancelled:
    case Outcome::stopped:
        done(false, tr("The download stopped: %1").arg(detail));
        return;
    case Outcome::timed_out:
        done(false, tr("yt-dlp’s release did not answer. Try again later."));
        return;
    case Outcome::not_saved:
        done(false, tr("Could not save yt-dlp: %1").arg(detail));
        return;
    case Outcome::not_placed:
        done(false, tr("Could not put the new yt-dlp in place (is a download running?)"));
        return;
    case Outcome::mismatch:
        done(false, tr("The download did not match yt-dlp’s published checksum, so it was "
                       "not used."));
        return;
    }
    const bool had = replacing_;
    remember({}, {});
    tools_.refresh();
    // A copy just installed is news ``installed`` tells by itself.
    done(true, had ? tr("Updated") : tr("Installed"), had);
}

void YtdlpUpdater::done(bool ok, const QString& message, bool news)
{
    status_ = news ? message : QString{};
    failed_ = !ok;
    emit changed();
    emit finished(ok, message);
}

} // namespace seventhslide::app
