#pragma once

// A file fetched over the network and kept only when it is the file
// expected: the app's own update and its own yt-dlp come this way.
//
// The file is written to a part file as it arrives and hashed as it is
// written. Only once the whole of it has arrived, every byte was written
// and its SHA-256 is the one expected is it put in place of the target, in
// one step (util::move_file_durably). Anything else (a cancel, a network
// that stops or goes quiet for ``timeout``, a disk that will not take it, a
// file longer than ``max_bytes``, another digest) removes the part file and
// leaves the target as it was. ``finished`` says which, once.
//
// The digest proves only that the file is the one it names. Where the
// digest itself comes from decides what that is worth: see the callers.
//
// ``get_small`` is the same rules for a small file read whole: a list of
// releases, a checksums file, a signature.
//
// The owner deletes one with deleteLater, never in a slot of its own
// ``finished``. Seam: Qt Core + Qt Network. Call on the GUI thread.

#include <seventhslide/crypto/sha256.hpp>

#include <QFile>
#include <QNetworkRequest>
#include <QObject>
#include <QPointer>
#include <QString>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>

class QNetworkAccessManager;
class QNetworkReply;

namespace seventhslide::app {

class VerifiedDownload : public QObject {
    Q_OBJECT

public:
    struct Spec {
        QNetworkRequest request;
        /// Where it is written as it arrives.
        std::filesystem::path part;
        /// Where it goes once it matches.
        std::filesystem::path target;
        /// Lower-case hex SHA-256 it must have.
        std::string sha256;
        /// More than this is not the file; 0 for no cap.
        qint64 max_bytes = 0;
        /// Given up when nothing arrives for this long.
        std::chrono::milliseconds timeout{60'000};
        /// Set on the file before it is put in place.
        std::optional<QFileDevice::Permissions> permissions;
    };

    enum class Outcome {
        /// In place of the target.
        saved,
        /// ``cancel`` stopped it.
        cancelled,
        /// The network stopped it; the detail says how.
        stopped,
        /// Nothing arrived for ``timeout``.
        timed_out,
        /// The part file could not be written; the detail says why.
        not_saved,
        /// The file matched, but could not replace the target.
        not_placed,
        /// Not the file: another digest, or longer than ``max_bytes``.
        mismatch,
    };
    Q_ENUM(Outcome)

    VerifiedDownload(QNetworkAccessManager& network, Spec spec, QObject* parent = nullptr);
    /// One still running is stopped, and its part file removed.
    ~VerifiedDownload() override;

    /// Begin. A part file that cannot be made is reported from the event
    /// loop, as every other outcome is (or from the network's own signals).
    void start();
    /// Stop, keep nothing, and report ``cancelled``. Nothing once finished.
    void cancel();

signals:
    void progress(qint64 received, qint64 total);
    void finished(seventhslide::app::VerifiedDownload::Outcome outcome, const QString& detail);

private:
    void on_data();
    void on_done();
    /// Write and hash ``chunk``, or say in ``stopped_by_us_`` that it is not
    /// the file or cannot be written.
    void take(const QByteArray& chunk);
    void report(Outcome outcome, const QString& detail);

    QNetworkAccessManager& network_;
    Spec spec_;
    QFile part_;
    crypto::Sha256 hash_;
    /// Null before the start, and again once the reply has finished.
    QPointer<QNetworkReply> reply_;
    qint64 received_ = 0;
    /// Why this side stops the reply, when it does.
    std::optional<Outcome> stopped_by_us_;
    QString detail_;
};

/// GET ``request`` for a small file the caller reads whole once the reply
/// finishes: given up when nothing arrives for ``timeout``, and stopped
/// (an error) once more than ``max_bytes`` has arrived.
[[nodiscard]] QNetworkReply* get_small(QNetworkAccessManager& network,
                                       QNetworkRequest request,
                                       qint64 max_bytes,
                                       std::chrono::milliseconds timeout);

/// Let go of a ``reply`` no longer wanted, if there is one: it is stopped,
/// ``receiver`` hears nothing more of it, and ``reply`` is null after.
void drop_reply(QPointer<QNetworkReply>& reply, const QObject* receiver);

} // namespace seventhslide::app
