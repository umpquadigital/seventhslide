// One release's notes; see release_notes.hpp.

#include "release_notes.hpp"

#include "app_updater.hpp"
#include "signed_release_fetch.hpp"
#include "verified_download.hpp"

#include <seventhslide/version.hpp>

#include <QVariantMap>

#include <chrono>
#include <string>

namespace seventhslide::app {

QVariantList notes_list(std::string_view markdown)
{
    QVariantList out;
    for (const auto& block : update::notes_blocks(markdown, AppUpdater::repository())) {
        const char* kind = "paragraph";
        switch (block.kind) {
        case update::NotesBlock::Kind::heading:
            kind = "heading";
            break;
        case update::NotesBlock::Kind::item:
            kind = "item";
            break;
        case update::NotesBlock::Kind::code:
            kind = "code";
            break;
        case update::NotesBlock::Kind::paragraph:
            break;
        }
        out.append(QVariantMap{{QStringLiteral("kind"), QString::fromLatin1(kind)},
                               {QStringLiteral("text"), QString::fromStdString(block.text)},
                               {QStringLiteral("marker"), QString::fromStdString(block.marker)},
                               {QStringLiteral("depth"), block.depth}});
    }
    return out;
}

ReleaseNotes::ReleaseNotes(QObject* parent) : QObject(parent), asks_(update_check_enabled())
{
    const auto repo = AppUpdater::repository();
    base_ = QUrl(QStringLiteral("https://api.github.com/repos/%1/%2/releases/tags/")
                     .arg(QString::fromStdString(repo.owner), QString::fromStdString(repo.name)));
}

ReleaseNotes::~ReleaseNotes()
{
    stop();
}

void ReleaseNotes::set_base(const QUrl& base)
{
    base_ = base;
    asks_ = true;
}

void ReleaseNotes::stop()
{
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_ = nullptr;
    }
}

void ReleaseNotes::setVersion(const QString& version)
{
    if (version == version_) {
        return;
    }
    stop();
    version_ = version;
    emit changed();
    // What a machine says it may update to is a version and no more.
    const auto release = update::parse_version(version.toStdString());
    if (!release || kept_.contains(version) || !asks_) {
        return;
    }
    // One release and its notes; far less than this.
    constexpr qint64 k_max_bytes = 2LL * 1024 * 1024;
    const auto url = base_.resolved(QUrl(QStringLiteral("v") + QString::fromStdString(release->text())));
    auto* reply = get_small(network_, github_api_request(url), k_max_bytes, std::chrono::seconds(30));
    reply_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, version] { on_reply(reply, version); });
}

void ReleaseNotes::on_reply(QNetworkReply* reply, const QString& version)
{
    reply->deleteLater();
    reply_ = nullptr;
    if (reply->error() != QNetworkReply::NoError) {
        return;
    }
    const auto release = update::parse_release(reply->readAll().toStdString(), AppUpdater::repository());
    if (!release || release->version != update::parse_version(version.toStdString())) {
        return;
    }
    kept_.insert(version, notes_list(release->notes));
    emit changed();
}

QString ReleaseNotes::pageUrl() const
{
    const auto version = update::parse_version(version_.toStdString());
    return version ? QString::fromStdString(update::release_page_url(AppUpdater::repository(), *version)) : QString();
}

} // namespace seventhslide::app
