#include "song_list_model.hpp"
#include "list_model_replace.hpp"
#include "qml_ids.hpp"

#include <seventhslide/db/search_text.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/song_key.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/util/strings.hpp>

#include <QCollator>
#include <QRegularExpression>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace seventhslide::app {
namespace {

QString authors_joined(const model::Song& song)
{
    return QString::fromStdString(model::join_author_names(song.authors));
}

/// What the search reads of songbook ``book``: its label and its tune.
QString songbook_searched(const model::SongbookEntry& book)
{
    auto text = QString::fromStdString(model::songbook_label(book));
    if (!book.tune.empty()) {
        text += QLatin1Char(' ') + QString::fromStdString(book.tune);
    }
    return text;
}

/// The lines of ``lyrics`` as the operator reads them: no section headers,
/// chords, markup or forced breaks, and no blank lines.
QStringList lyric_lines(const std::string& lyrics)
{
    QStringList lines;
    for (const auto& verse : parse::labelled_verses(lyrics)) {
        const auto content = QString::fromStdString(verse.content);
        for (const auto& line : content.split(QLatin1Char('\n'))) {
            const std::string raw = line.toStdString();
            if (model::is_forced_split_marker(util::trim_view(raw))) {
                continue;
            }
            const auto plain = QString::fromStdString(
                                   model::strip_markup_tags(layout::lyric_without_chords(raw)))
                                   .simplified();
            if (!plain.isEmpty()) {
                lines.push_back(plain);
            }
        }
    }
    return lines;
}

/// ``key`` as the search compares it: lower case, ``♭`` and ``♯`` as ``b``
/// and ``#``, no spaces. "B♭ m" and "bbm" compare alike.
QString key_form(QString key)
{
    key = key.toLower();
    key.replace(QChar(0x266D), QLatin1Char('b'));
    key.replace(QChar(0x266F), QLatin1Char('#'));
    key.remove(QLatin1Char(' '));
    return key;
}

/// Whether ``a`` is key ``b`` by sound: A# is B-flat.
bool same_key(const std::optional<music::Key>& a, const music::Key& b)
{
    return a && music::same_sounding_key(*a, b);
}

/// Whether ``hay`` holds ``needle`` with a number in it whole: "45" is in
/// "hymnal 45" and "45a" but not in "145" or "450".
bool contains_whole_numbers(const QString& hay, const QString& needle)
{
    if (needle.isEmpty()) {
        return false;
    }
    const bool digit_first = needle.front().isDigit();
    const bool digit_last = needle.back().isDigit();
    for (qsizetype at = hay.indexOf(needle); at >= 0; at = hay.indexOf(needle, at + 1)) {
        const qsizetype end = at + needle.size();
        if (digit_first && at > 0 && hay.at(at - 1).isDigit()) {
            continue;
        }
        if (digit_last && end < hay.size() && hay.at(end).isDigit()) {
            continue;
        }
        return true;
    }
    return false;
}

} // namespace

SongListModel::SongListModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int SongListModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(visible_.size());
}

const SongListModel::Entry* SongListModel::entry_at(int row) const
{
    if (row < 0 || static_cast<std::size_t>(row) >= visible_.size()) {
        return nullptr;
    }
    return visible_[static_cast<std::size_t>(row)].entry.get();
}

QVariant SongListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid()) {
        return {};
    }
    const auto* entry = entry_at(index.row());
    if (!entry) {
        return {};
    }
    switch (role) {
    case SongIdRole:
        return qml_id(entry->id);
    case TitleRole:
        return entry->title;
    case AuthorsRole:
        return entry->authors;
    case MatchedLineRole: {
        const int line = visible_[static_cast<std::size_t>(index.row())].line;
        return line >= 0 ? entry->lyric_lines.at(line) : QString();
    }
    default:
        return {};
    }
}

QHash<int, QByteArray> SongListModel::roleNames() const
{
    return {
        {SongIdRole, "songId"},
        {TitleRole, "title"},
        {AuthorsRole, "authors"},
        {MatchedLineRole, "matchedLine"},
    };
}

std::vector<SongListModel::Hit> SongListModel::visible_rows(const Entries& entries, const QString& filter)
{
    const db::SearchQuery search(filter);
    const QString& query = search.typed();
    const QString& folded_query = search.folded();
    // "G", "key G", "key: bb".
    QString key_query = key_form(query);
    if (key_query.startsWith(QLatin1String("key"))) {
        key_query = key_query.mid(3);
        if (key_query.startsWith(QLatin1Char(':'))) {
            key_query = key_query.mid(1);
        }
    }
    const auto has = [&](const QString& field, const QString& field_folded) {
        return search.matches(field, field_folded);
    };

    // A search that reads as a key ("G", "Bb", "F#m") lists the songs
    // played in it first, then those written in it though played in another,
    // before the titles that merely hold the letter.
    static const QRegularExpression key_shape(QStringLiteral("^[a-g][#b]?m?$"));
    bool key_search = false;
    music::Key searched_key{};
    if (key_shape.match(key_query).hasMatch()) {
        if (const auto key = music::parse_key(key_query.toStdString())) {
            searched_key = *key;
            key_search = true;
        }
    }

    // tier: 0 title, 1 authors / songbooks / topics / the Key field's text,
    // 2 lyrics only; when the search reads as a key, -2 the key played and
    // -1 the key written.
    struct Ranked {
        Hit hit;
        int tier = 0;
    };
    std::vector<Ranked> ranked;
    ranked.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const Entry& e = *entries[i];
        if (key_search && same_key(e.played, searched_key)) {
            ranked.push_back({{i, -1}, -2});
            continue;
        }
        if (key_search && same_key(e.written, searched_key)) {
            ranked.push_back({{i, -1}, -1});
            continue;
        }
        if (query.isEmpty() || has(e.title, e.title_folded)) {
            ranked.push_back({{i, -1}, 0});
            continue;
        }
        bool in_topics = false;
        for (qsizetype t = 0; t < e.topics.size() && !in_topics; ++t) {
            in_topics = has(e.topics.at(t), e.topics_folded.at(t));
        }
        // A songbook number whole: "45" is not hymn 145.
        const bool in_songbooks = std::ranges::any_of(e.songbooks_folded, [&](const QString& book) {
            return contains_whole_numbers(book, folded_query);
        });
        if (in_topics || in_songbooks || has(e.authors, e.authors_folded)
            || (!e.key.isEmpty() && e.key == key_query)) {
            ranked.push_back({{i, -1}, 1});
            continue;
        }
        if (folded_query.isEmpty()) {
            continue;
        }
        const qsizetype at = e.lyrics_folded.indexOf(folded_query);
        if (at < 0) {
            continue;
        }
        const auto line = std::ranges::upper_bound(e.line_starts, static_cast<int>(at));
        ranked.push_back({{i, static_cast<int>(line - e.line_starts.begin()) - 1}, 2});
    }

    const QCollator& c = db::name_collator();
    std::ranges::stable_sort(ranked, [&](const Ranked& x, const Ranked& y) {
        if (x.tier != y.tier) {
            return x.tier < y.tier;
        }
        const Entry& a = *entries[x.hit.entry];
        const Entry& b = *entries[y.hit.entry];
        const int t = c.compare(a.title, b.title);
        if (t != 0) {
            return t < 0;
        }
        return a.id.value_or(-1) < b.id.value_or(-1);
    });

    std::vector<Hit> rows;
    rows.reserve(ranked.size());
    for (const auto& r : ranked) {
        rows.push_back(r.hit);
    }
    return rows;
}

std::vector<SongListModel::Found> SongListModel::search(const QString& query) const
{
    std::vector<Found> found;
    for (const Hit& hit : visible_rows(songs_, query)) {
        const Entry& e = *songs_[hit.entry];
        if (!e.id) {
            continue;
        }
        found.push_back({*e.id, e.title, e.authors,
                         hit.line >= 0 ? e.lyric_lines.at(hit.line) : QString()});
    }
    return found;
}

std::vector<SongListModel::Row> SongListModel::rows_of(const Entries& entries, const QString& filter)
{
    std::vector<Row> rows;
    for (const Hit& hit : visible_rows(entries, filter)) {
        const auto& entry = entries[hit.entry];
        rows.push_back({entry->id.value_or(-1), entry, hit.line});
    }
    return rows;
}

QStringList SongListModel::songbookNames() const
{
    // One spelling of each, whatever its case, in the library's name order.
    QStringList names;
    std::unordered_set<QString> seen;
    for (const auto& entry : songs_) {
        for (const auto& name : entry->songbook_names) {
            if (seen.insert(name.toCaseFolded()).second) {
                names.push_back(name);
            }
        }
    }
    const QCollator& c = db::name_collator();
    std::ranges::sort(names, [&](const QString& a, const QString& b) { return c.compare(a, b) < 0; });
    return names;
}

std::shared_ptr<const SongListModel::Entry> SongListModel::make_entry(const model::Song& song)
{
    auto made = std::make_shared<Entry>();
    Entry& entry = *made;
    entry.id = song.id;
    entry.title = QString::fromStdString(song.title);
    entry.authors = authors_joined(song);
    for (const auto& book : song.songbooks) {
        entry.songbooks_folded.push_back(db::search_fold(songbook_searched(book)));
        if (!book.name.empty()) {
            entry.songbook_names.push_back(QString::fromStdString(book.name));
        }
    }
    for (const auto& topic : song.topics) {
        entry.topics.push_back(QString::fromStdString(topic));
        entry.topics_folded.push_back(db::search_fold(entry.topics.back()));
    }
    entry.title_folded = db::search_fold(entry.title);
    entry.authors_folded = db::search_fold(entry.authors);
    entry.key = key_form(QString::fromStdString(song.key).trimmed());
    entry.written = music::parse_key(song.key);
    entry.played = layout::playing_key(song);
    entry.lyric_lines = lyric_lines(song.lyrics);
    for (const auto& line : entry.lyric_lines) {
        if (!entry.lyrics_folded.isEmpty()) {
            entry.lyrics_folded.append(QLatin1Char(' '));
        }
        entry.line_starts.push_back(static_cast<int>(entry.lyrics_folded.size()));
        entry.lyrics_folded.append(db::search_fold(line));
    }
    return made;
}

void SongListModel::set_songs(std::vector<model::Song> song_list)
{
    Entries songs;
    songs.reserve(song_list.size());
    for (const auto& song : song_list) {
        songs.push_back(make_entry(song));
    }
    replace(std::move(songs));
}

void SongListModel::change_songs(const std::vector<model::Song>& changed,
                                 const std::vector<std::int64_t>& gone)
{
    if (changed.empty() && gone.empty()) {
        return;
    }
    // The songs that did not change stay the same, shared with their rows.
    auto songs = songs_;
    if (!gone.empty()) {
        const std::unordered_set<std::int64_t> going(gone.begin(), gone.end());
        std::erase_if(songs, [&](const auto& e) { return e->id && going.contains(*e->id); });
    }
    std::unordered_map<std::int64_t, std::size_t> at;
    for (std::size_t i = 0; i < songs.size(); ++i) {
        if (const auto& id = songs[i]->id) {
            at.emplace(*id, i);
        }
    }
    for (const auto& song : changed) {
        auto entry = make_entry(song);
        const auto it = entry->id ? at.find(*entry->id) : at.end();
        if (it != at.end()) {
            songs[it->second] = std::move(entry);
            continue;
        }
        if (entry->id) {
            at.emplace(*entry->id, songs.size());
        }
        songs.push_back(std::move(entry));
    }
    replace(std::move(songs));
}

std::vector<std::int64_t> SongListModel::song_ids() const
{
    std::vector<std::int64_t> ids;
    ids.reserve(songs_.size());
    for (const auto& e : songs_) {
        if (e->id) {
            ids.push_back(*e->id);
        }
    }
    return ids;
}

void SongListModel::replace(Entries songs)
{
    auto next = rows_of(songs, filter_);
    // The rows hold their own songs: the view reads them, not songs_.
    songs_ = std::move(songs);
    RowSteps::replace(*this, visible_, std::move(next), &Row::id);
}

void SongListModel::setFilter(const QString& filter)
{
    if (filter_ == filter) {
        return;
    }
    beginResetModel();
    filter_ = filter;
    visible_ = rows_of(songs_, filter_);
    endResetModel();
    emit filterChanged();
}

} // namespace seventhslide::app
