// A release's signed checksums; see signed_release_fetch.hpp.

#include "signed_release_fetch.hpp"

#include "verified_download.hpp"

#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/version.hpp>

#include <QNetworkAccessManager>
#include <QNetworkReply>

#include <utility>

namespace seventhslide::app {

QNetworkRequest github_request(const QUrl& url)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("SeventhSlide/%1").arg(QString::fromUtf8(version_string())));
    return request;
}

QNetworkRequest github_api_request(const QUrl& url)
{
    QNetworkRequest request = github_request(url);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
    return request;
}

QNetworkReply* get_release_list(QNetworkAccessManager& network, const QUrl& url, std::chrono::milliseconds timeout)
{
    // Thirty releases with their notes; far less than this.
    constexpr qint64 k_max_list_bytes = 8LL * 1024 * 1024;
    return get_small(network, github_api_request(url), k_max_list_bytes, timeout);
}

bool github_limited(const QNetworkReply& reply)
{
    const int code = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    return code == 403 || code == 429;
}

SignedReleaseFetch::SignedReleaseFetch(QNetworkAccessManager& network, Spec spec, QObject* parent)
    : QObject(parent)
    , network_(network)
    , spec_(std::move(spec))
{
}

SignedReleaseFetch::~SignedReleaseFetch()
{
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
    }
}

void SignedReleaseFetch::start()
{
    fetch(spec_.signature, signature_, &SignedReleaseFetch::fetch_sums);
}

void SignedReleaseFetch::fetch_sums()
{
    fetch(spec_.sums, sums_, &SignedReleaseFetch::check);
}

void SignedReleaseFetch::fetch(const QUrl& url, std::string& into, void (SignedReleaseFetch::*then)())
{
    // Release files are sent on from github.com to where they are kept: a
    // redirect to another host, over HTTPS still (Qt's default policy).
    constexpr qint64 k_max_bytes = 64LL * 1024;
    QNetworkReply* reply = get_small(network_, github_request(url), k_max_bytes, spec_.timeout);
    reply_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, &into, then] {
        reply->deleteLater();
        reply_ = nullptr;
        if (reply->error() != QNetworkReply::NoError) {
            emit finished(reply->error() == QNetworkReply::ContentNotFoundError ? Outcome::not_there
                                                                                : Outcome::failed,
                          reply->errorString());
            return;
        }
        into = reply->readAll().toStdString();
        (this->*then)();
    });
}

void SignedReleaseFetch::check()
{
    auto checksums = update::signed_checksums(sums_, signature_, spec_.key, spec_.version);
    if (!checksums) {
        emit finished(Outcome::not_signed, {});
        return;
    }
    checksums_ = std::move(*checksums);
    emit finished(Outcome::signed_release, {});
}

}  // namespace seventhslide::app
