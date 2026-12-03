#pragma once

// The notes of one release, by its version: what Configure Signage shows of
// the SeventhSlide a signage machine may update to (a machine's status says
// the version, and never what is new in it).
//
// ``version`` asks GitHub's API for that release (``update::parse_release``),
// once: what came is kept while the app runs. A request that fails leaves no
// notes, and setting the version again asks again. A build configured with
// SEVENTHSLIDE_UPDATE_CHECK off asks nothing.
//
// SessionFacade owns one: `session.releaseNotes`.
//
// Seam: Qt Core + Qt Network. Call on the GUI thread.

#include <seventhslide/update/releases.hpp>

#include <QHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <string_view>

namespace seventhslide::app {

/// Release notes (Markdown) in blocks of plain text: ``kind`` (heading, item,
/// paragraph or code), ``text``, a list item's ``marker`` (a bullet or its
/// number) and ``depth`` (how far it is nested).
[[nodiscard]] QVariantList notes_list(std::string_view markdown);

class ReleaseNotes : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session has the release notes: session.releaseNotes")

    /// The release they are of: ``1.4.0``; empty for none.
    Q_PROPERTY(QString version READ version WRITE setVersion NOTIFY changed)
    /// Its notes (``notes_list``); none until they have come.
    Q_PROPERTY(QVariantList notes READ notes NOTIFY changed)
    /// Its page on GitHub; empty for no version.
    Q_PROPERTY(QString pageUrl READ pageUrl NOTIFY changed)

public:
    explicit ReleaseNotes(QObject* parent = nullptr);
    /// A request still running is stopped.
    ~ReleaseNotes() override;

    ReleaseNotes(const ReleaseNotes&) = delete;
    ReleaseNotes& operator=(const ReleaseNotes&) = delete;
    ReleaseNotes(ReleaseNotes&&) = delete;
    ReleaseNotes& operator=(ReleaseNotes&&) = delete;

    /// For tests: read release ``v1.4.0`` from ``base`` (a folder URL, ending
    /// in /) instead of GitHub, whatever the build asks: ``<base>v1.4.0``.
    void set_base(const QUrl& base);

    [[nodiscard]] QString version() const { return version_; }
    void setVersion(const QString& version);
    [[nodiscard]] QVariantList notes() const { return kept_.value(version_); }
    [[nodiscard]] QString pageUrl() const;

signals:
    void changed();

private:
    void on_reply(QNetworkReply* reply, const QString& version);
    void stop();

    QNetworkAccessManager network_;
    QUrl base_;
    /// Off, GitHub is not asked.
    bool asks_;
    QPointer<QNetworkReply> reply_;
    QString version_;
    /// What came, by version.
    QHash<QString, QVariantList> kept_;
};

} // namespace seventhslide::app
