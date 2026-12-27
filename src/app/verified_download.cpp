#include "verified_download.hpp"

#include <seventhslide/util/atomic_file.hpp>

#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>

#include <string_view>
#include <utility>

namespace seventhslide::app {

VerifiedDownload::VerifiedDownload(QNetworkAccessManager& network, Spec spec, QObject* parent)
    : QObject(parent)
    , network_(network)
    , spec_(std::move(spec))
{
}

VerifiedDownload::~VerifiedDownload()
{
    drop_reply(reply_, this);
    if (part_.isOpen()) {
        part_.remove();
    }
}

void VerifiedDownload::start()
{
    part_.setFileName(spec_.part);
    // Unbuffered: a write the disk refuses fails at once, not unseen at close.
    if (!part_.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Unbuffered)) {
        const QString why = part_.errorString();
        QMetaObject::invokeMethod(
            this, [this, why] { report(Outcome::not_saved, why); }, Qt::QueuedConnection);
        return;
    }
    QNetworkRequest request = spec_.request;
    request.setTransferTimeout(spec_.timeout);
    QNetworkReply* reply = network_.get(request);
    reply_ = reply;
    connect(reply, &QNetworkReply::readyRead, this, &VerifiedDownload::on_data);
    connect(reply, &QNetworkReply::downloadProgress, this, &VerifiedDownload::progress);
    connect(reply, &QNetworkReply::finished, this, &VerifiedDownload::on_done);
}

void VerifiedDownload::cancel()
{
    if (!reply_) {
        return;
    }
    stopped_by_us_ = Outcome::cancelled;
    reply_->abort();
}

void VerifiedDownload::on_data()
{
    // Data queued before this side stopped it arrives after, on a shut reply.
    if (!reply_ || stopped_by_us_ || !reply_->isOpen()) {
        return;
    }
    take(reply_->readAll());
    if (stopped_by_us_) {
        reply_->abort();
    }
}

void VerifiedDownload::take(const QByteArray& chunk)
{
    received_ += chunk.size();
    if (spec_.max_bytes > 0 && received_ > spec_.max_bytes) {
        stopped_by_us_ = Outcome::mismatch;
        return;
    }
    hash_.update(std::string_view(chunk.constData(), static_cast<std::size_t>(chunk.size())));
    if (part_.write(chunk) != chunk.size()) {
        stopped_by_us_ = Outcome::not_saved;
        detail_ = part_.errorString();
    }
}

void VerifiedDownload::on_done()
{
    QNetworkReply* reply = reply_;
    if (reply == nullptr) {
        return;
    }
    reply_ = nullptr;
    // Stopped from its own readyRead, it still tells the progress of that read.
    reply->disconnect(this);
    reply->deleteLater();
    // What arrived after the last readyRead.
    if (!stopped_by_us_ && reply->error() == QNetworkReply::NoError && reply->bytesAvailable() > 0) {
        take(reply->readAll());
    }
    if (stopped_by_us_) {
        report(*stopped_by_us_, detail_);
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        // A transfer timeout aborts the reply; this side's own stops are
        // known above.
        const bool quiet = reply->error() == QNetworkReply::OperationCanceledError
                           || reply->error() == QNetworkReply::TimeoutError;
        report(quiet ? Outcome::timed_out : Outcome::stopped, reply->errorString());
        return;
    }
    part_.close();
    if (part_.error() != QFileDevice::NoError) {
        report(Outcome::not_saved, part_.errorString());
        return;
    }
    if (hash_.finish_hex() != spec_.sha256) {
        report(Outcome::mismatch, {});
        return;
    }
    if (spec_.permissions && !part_.setPermissions(*spec_.permissions)) {
        report(Outcome::not_saved, part_.errorString());
        return;
    }
    if (!util::move_file_durably(spec_.part, spec_.target)) {
        report(Outcome::not_placed, {});
        return;
    }
    report(Outcome::saved, {});
}

void VerifiedDownload::report(Outcome outcome, const QString& detail)
{
    if (outcome != Outcome::saved) {
        part_.remove();
    }
    emit finished(outcome, detail);
}

QNetworkReply* get_small(QNetworkAccessManager& network,
                         QNetworkRequest request,
                         qint64 max_bytes,
                         std::chrono::milliseconds timeout)
{
    request.setTransferTimeout(timeout);
    QNetworkReply* reply = network.get(request);
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply,
                     [reply, max_bytes](qint64 received, qint64) {
                         if (received > max_bytes) {
                             reply->abort();
                         }
                     });
    return reply;
}

void drop_reply(QPointer<QNetworkReply>& reply, const QObject* receiver)
{
    if (reply) {
        reply->disconnect(receiver);
        reply->abort();
        reply->deleteLater();
        reply = nullptr;
    }
}

} // namespace seventhslide::app
