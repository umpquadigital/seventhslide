#pragma once

// Song library summaries for the Songs tab.
// Filter is applied in the model so ListView spacing only exists between hits.
// The search finds a song by its title, authors, a songbook's name, number or
// tune, one of its topics, its key, or a line of its lyrics; titles that match come
// first, then the other fields, then lyrics, each by title (a search that
// reads as a key, "G" or "key Bb", lists the songs played in that key before
// all of them, then those written in it though played in another; a key of
// two names is found by either). A song found only by its lyrics names the
// line in ``matchedLine``.

#include <seventhslide/model/content.hpp>
#include <seventhslide/music/key.hpp>

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace seventhslide::app {

class SongListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session owns its list models; QML reads their roles by name")
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)

public:
    enum Roles {
        SongIdRole = Qt::UserRole + 1,
        TitleRole,
        AuthorsRole,
        /// The lyric line the search found, when nothing else matched; else "".
        MatchedLineRole,
    };
    Q_ENUM(Roles)

    explicit SongListModel(QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    /// The library's songs, with their lyrics (for the search) where loaded.
    void set_songs(std::vector<model::Song> songs);
    /// Some songs changed: each of ``changed`` takes the place of the one
    /// with its id, or is added; those with an id in ``gone`` go. Only these
    /// are read for the search again, and only their rows change when the
    /// list stays in the same order.
    void change_songs(const std::vector<model::Song>& changed, const std::vector<std::int64_t>& gone);
    /// The id of every song held, in no order.
    [[nodiscard]] std::vector<std::int64_t> song_ids() const;

    [[nodiscard]] QString filter() const { return filter_; }
    void setFilter(const QString& filter);

    /// A song a search found: what a list of them shows, and the lyric line
    /// that found it ("" when another field did).
    struct Found {
        std::int64_t id = -1;
        QString title;
        QString authors;
        QString matched_line;
    };
    /// Every song ``query`` finds, in the order the list shows them, by the
    /// list's own rules; the list's filter stays as it is (the web remote
    /// searches with this).
    [[nodiscard]] std::vector<Found> search(const QString& query) const;

    /// The name of every songbook a song is in, each once whatever its case
    /// (as the first song held spells it), in alphabetical order: what a
    /// theme's tokens can name.
    Q_INVOKABLE QStringList songbookNames() const;

signals:
    void filterChanged();

private:
    /// A song with the strings the list shows and searches, built once.
    struct Entry {
        std::optional<std::int64_t> id;
        QString title;
        QString authors;
        /// The song's topics: searched, not shown.
        QStringList topics;
        /// The fields above folded for the search; a topic at a time, so a
        /// search cannot match across two of them.
        QString title_folded;
        QString authors_folded;
        QStringList topics_folded;
        /// Each songbook's name, number and tune, folded (one at a time, as
        /// the topics are): searched, not shown.
        QStringList songbooks_folded;
        /// The names of the songbooks it is in, as written.
        QStringList songbook_names;
        /// The Key field as the search compares it as text (``bb``, ``f#m``),
        /// or "": what finds a Key that names no key.
        QString key;
        /// The key it is written in (its Key field), and played in
        /// (``layout::playing_key``), where the Key field names one.
        std::optional<music::Key> written;
        std::optional<music::Key> played;
        /// The lyric lines as shown (no section headers, chords or markup).
        QStringList lyric_lines;
        /// ``lyric_lines`` folded and joined by spaces, and where each line
        /// starts in it.
        QString lyrics_folded;
        std::vector<int> line_starts;
    };

    friend struct RowSteps;

    /// A song a search finds: its position in the list searched, and the
    /// lyric line that found it (or -1).
    struct Hit {
        std::size_t entry = 0;
        int line = -1;
    };
    /// A row the view shows: the song (shared with ``songs_``; a song read
    /// again is another), its id (-1 for none), and the lyric line that found
    /// it (or -1).
    struct Row {
        qint64 id = -1;
        std::shared_ptr<const Entry> entry;
        int line = -1;

        [[nodiscard]] bool operator==(const Row&) const = default;
    };

    using Entries = std::vector<std::shared_ptr<const Entry>>;

    [[nodiscard]] static std::shared_ptr<const Entry> make_entry(const model::Song& song);
    /// Show ``songs`` from now on. Only the rows whose song is another (read
    /// again) or found by another line change.
    void replace(Entries songs);
    [[nodiscard]] const Entry* entry_at(int row) const;
    /// The positions in ``entries`` that search ``filter`` lets through, in
    /// the order the view shows them.
    [[nodiscard]] static std::vector<Hit> visible_rows(const Entries& entries, const QString& filter);
    /// The rows of ``entries`` that search ``filter`` lets through.
    [[nodiscard]] static std::vector<Row> rows_of(const Entries& entries, const QString& filter);

    Entries songs_;
    /// The rows the view shows, by song id.
    std::vector<Row> visible_;
    QString filter_;
};

} // namespace seventhslide::app
