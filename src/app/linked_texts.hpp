#pragma once

// Reads the text files and news feeds that text boxes are linked to, for as
// long as a show follows them, and reads them again as they change.
//
// The GUI thread's; files are read and feeds taken apart on its own pool.

#include <seventhslide/canvas/text_link.hpp>

#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QThreadPool>

#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <vector>

namespace seventhslide::app {

class LinkedTexts final : public QObject {
    Q_OBJECT

public:
    /// The most links read at once: an item from elsewhere may name any number.
    static constexpr std::size_t k_most_links = 32;

    /// How long after one reading the next is.
    struct Pace {
        std::chrono::milliseconds file{1000};
        /// What a feed's box counts them in.
        std::chrono::milliseconds second{1000};
        /// The most, for a feed that could not be read.
        std::chrono::milliseconds retry{30 * 1000};
    };

    LinkedTexts();
    explicit LinkedTexts(Pace pace);
    ~LinkedTexts() override;

    /// Read ``links`` for ``follower``, and no longer what it followed before
    /// unless another does. A follower that goes follows nothing.
    void follow(const QObject* follower, canvas::Links links);

    /// What was last read of each link followed; another object each time the
    /// words change. A link not read yet is not in it, and one that can no
    /// longer be read keeps what it had. Never null.
    [[nodiscard]] std::shared_ptr<const canvas::LinkedWords> words() const { return words_; }

signals:
    /// ``words`` changed.
    void changed();

private:
    class Reader;

    void set_words(const canvas::LinkKey& link, std::vector<parse::FeedItem> items);

    Pace pace_;
    QNetworkAccessManager network_;
    std::map<const QObject*, canvas::Links> followers_;
    std::shared_ptr<const canvas::LinkedWords> words_ = std::make_shared<canvas::LinkedWords>();
    QThreadPool pool_;
    std::map<canvas::LinkKey, std::unique_ptr<Reader>> readers_;
};

}  // namespace seventhslide::app
