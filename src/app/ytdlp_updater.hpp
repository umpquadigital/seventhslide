#pragma once

// The app's own copy of yt-dlp: installed into the tools folder and updated
// from yt-dlp's releases, so a site that changes does not wait for a new
// SeventhSlide.
//
// It is yt-dlp's official standalone build for this platform (no Python
// needed), from the latest release. A check fetches the release's
// SHA2-256SUMS and compares the digest listed for that build with the copy
// the app has; the same digest means up to date, and no other request is
// made. A new build is downloaded beside the old one (VerifiedDownload),
// checked against that digest, and only then renamed over it, so a damaged,
// cut-short or unfinished download never replaces a working copy. A request
// that gets no answer for a while is given up, and a download larger than
// any yt-dlp build is stopped.
//
// The digest comes from the same release as the build, so it says nothing
// of who published them: whoever can publish one of yt-dlp's releases can
// publish both. yt-dlp's own OpenPGP signature of the list is not checked.
//
// ``check`` only asks: it reads the checksums and says whether a newer build
// is out (``available``, and ``latestVersion`` when the release's address
// names it), downloading nothing. Nothing is ever installed or replaced but
// by ``update``, which Settings calls when asked. With ``autoCheck`` (on by
// default, kept on this computer) and the app's own copy installed,
// ``start`` checks soon after the app starts and again once a day; a newer
// build found waits for the operator, as a notice in the bottom bar. What a
// check found is kept until the next one, an update or an uninstall. A
// yt-dlp the system installed (pip, a package manager) is used when the app
// has none of its own, and never checked or updated by the app.
//
// ``uninstall`` deletes the app's own copy; downloads then use a yt-dlp the
// system has, if any. It refuses while anything runs that copy, since
// Windows will not delete a program that is running.
//
// ToolsController owns one: `session.tools.ytdlp`.
//
// Seam: Qt Core + Qt Network. Call on the GUI thread.

#include "verified_download.hpp"

#include <QtQml/qqmlregistration.h>
#include <QDateTime>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

class QNetworkAccessManager;

namespace seventhslide::app {

class ToolsController;

class YtdlpUpdater : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session keeps yt-dlp: session.tools.ytdlp")

    /// A check or a download is running.
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    /// What ``status`` is about: "check", "update" (an install too) or
    /// "uninstall"; empty with no status.
    Q_PROPERTY(QString action READ action NOTIFY changed)
    /// What a check, install or update is doing now; or what the last one,
    /// or an uninstall, came to, when that says more than ``installed`` and
    /// ``available`` do (updated, why it failed). Empty otherwise.
    Q_PROPERTY(QString status READ status NOTIFY changed)
    /// The last check, install, update or uninstall failed; ``status`` says
    /// why.
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    /// The app's own copy is installed.
    Q_PROPERTY(bool installed READ installed NOTIFY changed)
    /// The last check found a newer build than the app's own copy.
    Q_PROPERTY(bool available READ available NOTIFY changed)
    /// The newer build's version (its release's tag), when ``available``
    /// and the release's address named it; else empty.
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY changed)
    /// When a check last got an answer; invalid before the first.
    Q_PROPERTY(QDateTime lastChecked READ lastChecked NOTIFY changed)
    /// Check for a newer build soon after the app starts and once a day.
    /// Kept on this computer.
    Q_PROPERTY(bool autoCheck READ autoCheck WRITE setAutoCheck NOTIFY changed)

public:
    /// Where yt-dlp's latest release keeps its files.
    static constexpr const char* k_release_base =
        "https://github.com/yt-dlp/yt-dlp/releases/latest/download/";
    static constexpr const char* k_sums_name = "SHA2-256SUMS";
    /// How long a check holds before ``start``'s timer checks again.
    static constexpr qint64 k_check_every_s = 24 * 60 * 60;
    /// Far more than any build of yt-dlp.
    static constexpr qint64 k_max_build_bytes = 200LL * 1024 * 1024;

    YtdlpUpdater(ToolsController& tools, QObject* parent = nullptr);
    ~YtdlpUpdater() override;

    YtdlpUpdater(const YtdlpUpdater&) = delete;
    YtdlpUpdater& operator=(const YtdlpUpdater&) = delete;
    YtdlpUpdater(YtdlpUpdater&&) = delete;
    YtdlpUpdater& operator=(YtdlpUpdater&&) = delete;

    /// Fetch releases from ``base`` (a folder URL, ending in /) instead (tests).
    void set_release_base(const QUrl& base);
    /// The build for ``platform_id`` on ``arch`` instead of this computer's
    /// (tests).
    void set_platform(std::string platform_id, std::string arch);
    /// Give up on a request after ``timeout`` with nothing arriving, instead
    /// of 30 seconds for the checksums and a minute for a build (tests).
    void set_transfer_timeout(std::chrono::milliseconds timeout);

    /// Check ``first`` after this call (if ``autoCheck`` is on and the
    /// app's own copy is installed), and again whenever a day has passed
    /// since the last check, looking every ``every``. The app's own call
    /// uses two minutes and an hour.
    void start(std::chrono::milliseconds first = std::chrono::minutes(2),
               std::chrono::milliseconds every = std::chrono::hours(1));

    /// Ask whether a newer build is out, downloading nothing; nothing while
    /// ``busy``. ``finished`` reports once, from the event loop.
    Q_INVOKABLE void check();

    /// Install the app's own copy, or bring it up to date. ``finished``
    /// reports once, from the event loop.
    Q_INVOKABLE void update();

    /// Delete the app's own copy. Returns why it was not deleted (``status``
    /// says it too, unless a check is running), or empty once it is gone or
    /// was never there.
    Q_INVOKABLE QString uninstall();

    /// Forget what the last check, update or uninstall came to (Settings
    /// does, as its page opens). Nothing while a check runs.
    Q_INVOKABLE void clearStatus();

    /// Before a download: once an install or update under way is over, so
    /// yt-dlp is not replaced under the download. A check that only asks is
    /// not waited for. ``then`` runs once, from the event loop.
    void when_ready(std::function<void()> then);

    [[nodiscard]] bool busy() const noexcept { return reply_ != nullptr || download_ != nullptr; }
    [[nodiscard]] QString action() const { return action_; }
    [[nodiscard]] QString status() const { return status_; }
    [[nodiscard]] bool failed() const noexcept { return failed_; }
    [[nodiscard]] bool installed() const;
    [[nodiscard]] bool available() const;
    [[nodiscard]] QString latestVersion() const;
    [[nodiscard]] QDateTime lastChecked() const;
    [[nodiscard]] bool autoCheck() const;
    void setAutoCheck(bool on);

    /// Where the app's own copy is.
    [[nodiscard]] std::filesystem::path managed_path() const;

signals:
    void changed();
    void finished(bool ok, const QString& message);

private:
    /// Fetch the checksums: for ``update`` (``installing``) or ``check``.
    void fetch_sums(bool installing);
    void on_sums();
    /// The timer's look: a check when one is due.
    void on_timer();
    /// Keep what a check found: a newer build (``digest``, ``version``), or
    /// none (both empty).
    void remember(const std::string& digest, const QString& version);
    void fetch_build(const QString& asset, const std::string& digest);
    void on_build_done(VerifiedDownload::Outcome outcome, const QString& detail);
    /// The check is over: ``finished`` reports ``message``, ``status`` keeps
    /// it when it is ``news`` (more than whether yt-dlp is installed), and
    /// every waiter runs.
    void done(bool ok, const QString& message, bool news = true);
    /// ``uninstall`` refused: ``why`` is its ``status``.
    QString refuse_uninstall(const QString& why);
    [[nodiscard]] QUrl url_of(const QString& name) const;
    /// The platform set for tests, else the tools' own.
    [[nodiscard]] const std::string& platform_id() const;

    ToolsController& tools_;
    QNetworkAccessManager* network_ = nullptr;
    QUrl base_;
    /// Set for tests only; empty follows the tools' search.
    std::string platform_id_;
    std::string arch_;
    std::chrono::milliseconds sums_timeout_{30'000};
    std::chrono::milliseconds build_timeout_{60'000};
    /// The checksums being fetched, whether they are for ``update``, and
    /// the release's tag, read from where its address led.
    QPointer<QNetworkReply> reply_;
    bool installing_ = false;
    QString tag_;
    /// The build being downloaded, and whether it replaces a copy.
    QPointer<VerifiedDownload> download_;
    bool replacing_ = false;
    QString action_;
    QString status_;
    bool failed_ = false;
    QTimer timer_;
    /// Runs once the install or update in progress is over.
    std::vector<std::function<void()>> waiting_;
};

} // namespace seventhslide::app
