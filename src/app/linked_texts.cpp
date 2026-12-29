#include "linked_texts.hpp"

#include "off_gui.hpp"
#include "verified_download.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {
namespace {

using namespace std::chrono_literals;
using Items = std::vector<parse::FeedItem>;

constexpr qint64 k_max_file_bytes = 64 * 1024;
constexpr qint64 k_max_feed_bytes = 4 * 1024 * 1024;
/// How soon a file that changed is read again.
constexpr std::chrono::milliseconds k_settle = 100ms;
/// How long a feed that goes on arriving is waited for.
constexpr std::chrono::milliseconds k_feed_patience = 60s;

struct TextFile {
    QByteArray bytes;
    Items items;
    /// Why there are none, for the log; empty when there are.
    QString for_log;
};

[[nodiscard]] TextFile read_text_file(const QString& path)
{
    SEVENTHSLIDE_EXPECT_OFF_GUI("read_text_file");
    const QFileInfo info(path);
    if (!info.isAbsolute() || info.suffix().compare(QLatin1StringView("txt"), Qt::CaseInsensitive) != 0) {
        return {.for_log = QStringLiteral("not a .txt file")};
    }
    if (!info.isFile()) {
        return {.for_log = QStringLiteral("the file is not on this computer")};
    }
    QFile file(path);
    QByteArray bytes;
    if (file.open(QIODevice::ReadOnly)) {
        bytes = file.read(k_max_file_bytes + 1);
    }
    if (file.error() != QFileDevice::NoError) {
        return {.for_log = file.errorString()};
    }
    if (bytes.size() > k_max_file_bytes) {
        return {.for_log = QStringLiteral("the file is larger than 64 KB")};
    }
    auto items = canvas::text_file_items(bytes.toStdString());
    return {.bytes = std::move(bytes), .items = std::move(items)};
}

[[nodiscard]] Items read_feed(const QByteArray& bytes)
{
    SEVENTHSLIDE_EXPECT_OFF_GUI("read_feed");
    return parse::parse_feed({bytes.constData(), static_cast<std::size_t>(bytes.size())},
                             static_cast<std::size_t>(canvas::k_link_items_range.max));
}

}  // namespace

/// Reads one link, over and over.
class LinkedTexts::Reader final : public QObject {
public:
    Reader(LinkedTexts& owner, canvas::LinkKey link, int seconds)
        : owner_(owner)
        , link_(std::move(link))
        , address_(QString::fromStdString(link_.second).trimmed())
        , seconds_(seconds)
    {
        next_.setSingleShot(true);
        connect(&next_, &QTimer::timeout, this, [this] { read(); });
    }
    ~Reader() override { drop_reply(reply_, this); }

    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    void set_seconds(int seconds)
    {
        if (std::exchange(seconds_, seconds) != seconds && link_.first == canvas::LinkSource::Feed
            && next_.isActive() && !asking_) {
            wait_for_feed();
        }
    }

    void read()
    {
        if (address_.isEmpty()) {
            return;
        }
        if (link_.first == canvas::LinkSource::File) {
            read_file();
        } else {
            ask_feed();
        }
    }

private:
    void read_file()
    {
        run_off_gui(
            this, owner_.pool_, [path = address_] { return read_text_file(path); },
            [this](OffGui<TextFile> read) {
                next_.start(owner_.pace_.file);
                note(read.value ? read.value->for_log : read.error_text("linked_file"));
                if (!problem_.isEmpty()) {
                    return;
                }
                // Another program may be half way through writing it: after the
                // first, new bytes are taken once they are read the same twice.
                const bool settled = !bytes_ || *bytes_ == read.value->bytes;
                bytes_ = std::move(read.value->bytes);
                if (settled) {
                    owner_.set_words(link_, std::move(read.value->items));
                } else {
                    next_.start(std::min(owner_.pace_.file, k_settle));
                }
            });
    }

    /// From when the feed was last asked for, however often the seconds change.
    void wait_for_feed()
    {
        std::chrono::milliseconds wait = seconds_ * owner_.pace_.second;
        if (!problem_.isEmpty()) {
            wait = std::min(wait, owner_.pace_.retry);
        }
        asking_ = false;
        next_.start(std::max(wait - std::chrono::milliseconds(asked_.elapsed()), 0ms));
    }

    void ask_feed()
    {
        drop_reply(reply_, this);
        static const QRegularExpression scheme(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]*://"));
        const QUrl url(address_.contains(scheme) ? address_ : QStringLiteral("https://") + address_);
        if (url.host().isEmpty()
            || (url.scheme() != QLatin1StringView("http") && url.scheme() != QLatin1StringView("https"))) {
            note(QStringLiteral("not a web address"));
            return;
        }
        asking_ = true;
        asked_.start();
        next_.start(k_feed_patience);
        auto* reply = get_small(owner_.network_, QNetworkRequest(url), k_max_feed_bytes, 15s);
        reply_ = reply;
        connect(reply, &QNetworkReply::finished, this, [this, reply] { on_reply(reply); });
    }

    void on_reply(QNetworkReply* reply)
    {
        reply->deleteLater();
        reply_ = nullptr;
        if (reply->error() != QNetworkReply::NoError) {
            // By its name: the whole message holds the address, which may be
            // a private one.
            note(QVariant::fromValue(reply->error()).toString());
            wait_for_feed();
            return;
        }
        run_off_gui(
            this, owner_.pool_, [bytes = reply->readAll()] { return read_feed(bytes); },
            [this](OffGui<Items> read) {
                note(read.value ? QString() : QStringLiteral("not an RSS or Atom feed"));
                wait_for_feed();
                if (read.value) {
                    owner_.set_words(link_, std::move(*read.value));
                }
            });
    }

    /// Why it could not be read, empty when it was: into the log once.
    void note(const QString& problem)
    {
        if (problem != problem_ && !problem.isEmpty()) {
            qWarning("SeventhSlide: a linked file or feed could not be read: %s", qUtf8Printable(problem));
        }
        problem_ = problem;
    }

    LinkedTexts& owner_;
    const canvas::LinkKey link_;
    const QString address_;
    int seconds_;
    QTimer next_;
    QElapsedTimer asked_;
    /// Asked for, and not yet read.
    bool asking_ = false;
    QPointer<QNetworkReply> reply_;
    /// The file's, as last read.
    std::optional<QByteArray> bytes_;
    QString problem_;
};

LinkedTexts::LinkedTexts() : LinkedTexts(Pace{}) {}

LinkedTexts::LinkedTexts(Pace pace) : pace_(pace) {}

LinkedTexts::~LinkedTexts() = default;

void LinkedTexts::follow(const QObject* follower, canvas::Links links)
{
    auto it = followers_.find(follower);
    if (it == followers_.end()) {
        if (links.empty()) {
            return;
        }
        it = followers_.emplace(follower, canvas::Links()).first;
        connect(follower, &QObject::destroyed, this, [this, follower] {
            follow(follower, {});
            followers_.erase(follower);
        });
    }
    if (it->second == links) {
        return;
    }
    it->second = std::move(links);

    canvas::Links wanted;
    for (const auto& [who, theirs] : followers_) {
        for (const auto& [link, seconds] : theirs) {
            canvas::add_link(wanted, link, seconds);
        }
    }
    std::erase_if(readers_, [&](const auto& reader) { return !wanted.contains(reader.first); });
    if (std::ranges::any_of(*words_, [&](const auto& read) { return !wanted.contains(read.first); })) {
        auto kept = std::make_shared<canvas::LinkedWords>(*words_);
        std::erase_if(*kept, [&](const auto& read) { return !wanted.contains(read.first); });
        words_ = std::move(kept);
    }
    for (const auto& [link, seconds] : wanted) {
        if (const auto reader = readers_.find(link); reader != readers_.end()) {
            reader->second->set_seconds(seconds);
        } else if (readers_.size() < k_most_links) {
            readers_.emplace(link, std::make_unique<Reader>(*this, link, seconds)).first->second->read();
        }
    }
}

void LinkedTexts::set_words(const canvas::LinkKey& link, Items items)
{
    const auto it = words_->find(link);
    if (it != words_->end() && it->second == items) {
        return;
    }
    auto words = std::make_shared<canvas::LinkedWords>(*words_);
    words->insert_or_assign(link, std::move(items));
    words_ = std::move(words);
    emit changed();
}

}  // namespace seventhslide::app
