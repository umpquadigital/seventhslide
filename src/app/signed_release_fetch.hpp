#pragma once

// A release's checksums (SHA2-256SUMS) and their signature, fetched from
// GitHub and taken only when the release key signed them for that release's
// version (update/signed_release.hpp). The app's own updates and a signage
// machine's are both found so, from GitHub's list of releases, which both ask
// for alike (``get_release_list``).
//
// The owner deletes one with deleteLater, never in a slot of its own
// ``finished``. Seam: Qt Core + Qt Network. Call on the GUI thread.

#include <seventhslide/crypto/minisign.hpp>
#include <seventhslide/update/releases.hpp>

#include <QNetworkRequest>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

#include <chrono>
#include <map>
#include <string>

class QNetworkAccessManager;
class QNetworkReply;

namespace seventhslide::app {

/// The request every call to GitHub makes: GitHub refuses one without a
/// User-Agent.
[[nodiscard]] QNetworkRequest github_request(const QUrl& url);

/// The request a call to GitHub's API makes: answered from where it was
/// asked, never sent on.
[[nodiscard]] QNetworkRequest github_api_request(const QUrl& url);

/// GET GitHub's list of releases at ``url``: given up when nothing arrives
/// for ``timeout``. The caller reads it with ``update::parse_releases``.
[[nodiscard]] QNetworkReply* get_release_list(QNetworkAccessManager& network, const QUrl& url,
                                              std::chrono::milliseconds timeout);

/// GitHub answered ``reply`` as it answers a network that asks too often
/// (60 times an hour, without signing in): 403 or 429.
[[nodiscard]] bool github_limited(const QNetworkReply& reply);

class SignedReleaseFetch : public QObject {
    Q_OBJECT

public:
    struct Spec {
        QUrl signature;
        QUrl sums;
        update::Version version;
        crypto::MinisignKey key;
        /// Given up when nothing arrives for this long.
        std::chrono::milliseconds timeout{30'000};
    };

    enum class Outcome {
        /// Signed: ``checksums``, ``sums`` and ``signature`` hold it.
        signed_release,
        /// Both files are there, and are not the key's for this version.
        not_signed,
        /// One of them is not there (404).
        not_there,
        /// The network failed. ``detail`` says how, as for ``not_there``.
        failed,
    };
    Q_ENUM(Outcome)

    SignedReleaseFetch(QNetworkAccessManager& network, Spec spec, QObject* parent = nullptr);
    /// One still running is stopped.
    ~SignedReleaseFetch() override;

    SignedReleaseFetch(const SignedReleaseFetch&) = delete;
    SignedReleaseFetch& operator=(const SignedReleaseFetch&) = delete;
    SignedReleaseFetch(SignedReleaseFetch&&) = delete;
    SignedReleaseFetch& operator=(SignedReleaseFetch&&) = delete;

    void start();

    /// File name to lower-case hex digest, once signed.
    [[nodiscard]] const std::map<std::string, std::string>& checksums() const noexcept { return checksums_; }
    /// The two files as they came, once signed.
    [[nodiscard]] const std::string& sums() const noexcept { return sums_; }
    [[nodiscard]] const std::string& signature() const noexcept { return signature_; }

signals:
    void finished(seventhslide::app::SignedReleaseFetch::Outcome outcome, const QString& detail);

private:
    /// Fetch ``url`` into ``into``, then do ``then``.
    void fetch(const QUrl& url, std::string& into, void (SignedReleaseFetch::*then)());
    void fetch_sums();
    void check();

    QNetworkAccessManager& network_;
    Spec spec_;
    QPointer<QNetworkReply> reply_;
    std::string signature_;
    std::string sums_;
    std::map<std::string, std::string> checksums_;
};

}  // namespace seventhslide::app
