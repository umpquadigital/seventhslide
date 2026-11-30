#include "seventhslide/db/song_repository.hpp"

#include "seventhslide/db/query.hpp"

#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/db/service_repository.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/music/key.hpp"
#include "seventhslide/music/transpose.hpp"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <utility>

#include <QSqlQuery>
#include <QStringList>
#include <QVariant>

namespace seventhslide::db {
namespace {

/// What a listing reads of each song: everything, or (for the library's
/// search) everything but the operator's comments, or (for a summary) neither
/// the comments nor the lyrics. A column left out reads as ``''``, so every
/// listing has the columns where ``song_from_query`` looks for them.
enum class Reads : std::uint8_t { All, Searchable, Summary };

struct SongColumn {
    QLatin1StringView name;
    /// The least a listing must read to read this column.
    Reads read_by = Reads::Summary;
};

/// The song columns, in the order ``bind_song_columns`` binds them and (after
/// ``id``) ``song_from_query`` reads them. Every statement below is built from
/// this list, so a column is added here and in those two functions alone.
constexpr std::array k_song_columns{
    SongColumn{QLatin1StringView("title")},
    SongColumn{QLatin1StringView("lyrics"), Reads::Searchable},
    SongColumn{QLatin1StringView("verse_order")},
    SongColumn{QLatin1StringView("authors")},
    SongColumn{QLatin1StringView("songbooks")},
    SongColumn{QLatin1StringView("theme_map")},
    SongColumn{QLatin1StringView("copyright")},
    SongColumn{QLatin1StringView("ccli_song_number")},
    SongColumn{QLatin1StringView("show_copyright")},
    SongColumn{QLatin1StringView("key")},
    SongColumn{QLatin1StringView("transpose")},
    SongColumn{QLatin1StringView("capo")},
    SongColumn{QLatin1StringView("play_spelling")},
    SongColumn{QLatin1StringView("meter")},
    SongColumn{QLatin1StringView("topics")},
    SongColumn{QLatin1StringView("comments"), Reads::All},
};

/// ``id`` and every column, as ``reads`` reads them.
QString select_columns(Reads reads)
{
    QString out = QStringLiteral("id");
    for (const auto& column : k_song_columns) {
        out += QStringLiteral(", ");
        // Reads is ordered most to least: a column is read by any listing
        // that reads at least as much as it needs.
        out += reads <= column.read_by ? QString(column.name) : QStringLiteral("''");
    }
    return out;
}

/// The columns' names, comma separated (an insert's list).
QString column_names()
{
    QStringList names;
    for (const auto& column : k_song_columns) {
        names.push_back(QString(column.name));
    }
    return names.join(QStringLiteral(", "));
}

/// ``?`` once per column, comma separated (an insert's values).
QString column_marks()
{
    QStringList marks;
    for (std::size_t i = 0; i < k_song_columns.size(); ++i) {
        marks.push_back(QStringLiteral("?"));
    }
    return marks.join(QStringLiteral(", "));
}

/// ``column=?`` for every column (an update's SET).
QString column_assignments()
{
    QStringList sets;
    for (const auto& column : k_song_columns) {
        sets.push_back(QString(column.name) + QStringLiteral("=?"));
    }
    return sets.join(QStringLiteral(", "));
}

model::Song song_from_query(QSqlQuery& q)
{
    // A NULL column reads as an empty string, and so does one a listing
    // leaves out.
    int at = 0;
    const auto next = [&q, &at] { return q.value(at++).toString(); };
    model::Song song;
    song.id = q.value(at++).toLongLong();
    song.title = next().toStdString();
    song.lyrics = next().toStdString();
    song.verse_order = next().toStdString();
    song.authors = model::authors_from_json(parse_json_text(next(), nlohmann::json::array()));
    song.songbooks =
        model::songbooks_from_json(parse_json_text(next(), nlohmann::json::array()));
    song.theme_map = parse_json_text(next(), nlohmann::json::object());
    if (!song.theme_map.is_object()) {
        song.theme_map = nlohmann::json::object();
    }
    song.copyright = next().toStdString();
    song.ccli_song_number = next().toStdString();
    song.show_copyright = q.value(at++).toInt() != 0;
    song.key = next().toStdString();
    // Kept as a song keeps them, whatever a computer it synced with wrote.
    song.transpose = music::transpose_amount(q.value(at++).toInt());
    song.capo = music::capo_fret(q.value(at++).toInt());
    song.play_spelling = music::play_spelling_for(song.transpose, music::spelling_named(next().toStdString()));
    song.meter = next().toStdString();
    const auto topics = parse_json_text(next(), nlohmann::json::array());
    song.topics = model::normalize_song_topics(json::strings_in(topics));
    song.comments = next().toStdString();
    return song;
}

void bind_song_columns(QSqlQuery& q, const model::Song& song)
{
    q.addBindValue(QString::fromStdString(song.title));
    q.addBindValue(QString::fromStdString(song.lyrics));
    q.addBindValue(QString::fromStdString(song.verse_order));
    q.addBindValue(json_to_qstring(model::authors_to_json(song.authors)));
    q.addBindValue(json_to_qstring(model::songbooks_to_json(song.songbooks)));
    q.addBindValue(json_to_qstring(song.theme_map.is_object() ? song.theme_map
                                                              : nlohmann::json::object()));
    q.addBindValue(QString::fromStdString(song.copyright));
    q.addBindValue(QString::fromStdString(song.ccli_song_number));
    q.addBindValue(song.show_copyright ? 1 : 0);
    q.addBindValue(QString::fromStdString(song.key));
    q.addBindValue(music::transpose_amount(song.transpose));
    q.addBindValue(music::capo_fret(song.capo));
    q.addBindValue(QString::fromUtf8(
        music::spelling_name(music::play_spelling_for(song.transpose, song.play_spelling))));
    q.addBindValue(QString::fromStdString(song.meter));
    q.addBindValue(json_to_qstring(nlohmann::json(model::normalize_song_topics(song.topics))));
    q.addBindValue(QString::fromStdString(song.comments));
}

}  // namespace

std::int64_t SongRepository::insert(model::Song& song)
{
    const QString sql = QStringLiteral("INSERT INTO songs (") + column_names()
                        + QStringLiteral(") VALUES (") + column_marks() + QStringLiteral(")");
    auto q = prepare(db_, sql, "insert song");
    bind_song_columns(q, song);
    exec(q, {}, "insert song");
    const auto id = db_.last_insert_id();
    song.id = id;
    return id;
}

void SongRepository::update(const model::Song& song)
{
    if (!song.id) {
        throw std::invalid_argument("SongRepository::update requires song.id");
    }
    const QString sql = QStringLiteral("UPDATE songs SET ") + column_assignments()
                        + QStringLiteral(" WHERE id=?");
    auto q = prepare(db_, sql, "update song");
    bind_song_columns(q, song);
    q.addBindValue(static_cast<qint64>(*song.id));
    exec(q, {}, "update song");
}

std::optional<model::Song> SongRepository::get(std::int64_t id)
{
    const QString sql = QStringLiteral("SELECT ") + select_columns(Reads::All)
                        + QStringLiteral(" FROM songs WHERE id = ?");
    auto q = exec(db_, sql, {static_cast<qint64>(id)}, "get song");
    if (!q.next()) {
        return std::nullopt;
    }
    return song_from_query(q);
}

std::vector<model::Song> SongRepository::list_summaries()
{
    // ``lyrics`` and ``comments`` are the long columns and no summary reads
    // them.
    const QString sql = QStringLiteral("SELECT ") + select_columns(Reads::Summary)
                        + QStringLiteral(" FROM songs ORDER BY title COLLATE NOCASE ASC, id ASC");
    auto q = exec(db_, sql, {}, "list song summaries");
    std::vector<model::Song> out;
    while (q.next()) {
        out.push_back(song_from_query(q));
    }
    return out;
}

std::vector<model::Song> SongRepository::list_searchable()
{
    const QString sql = QStringLiteral("SELECT ") + select_columns(Reads::Searchable)
                        + QStringLiteral(" FROM songs ORDER BY title COLLATE NOCASE ASC, id ASC");
    auto q = exec(db_, sql, {}, "list searchable songs");
    std::vector<model::Song> out;
    while (q.next()) {
        out.push_back(song_from_query(q));
    }
    return out;
}

std::vector<model::Song> SongRepository::list_searchable(const std::set<std::string>& uids)
{
    // One indexed lookup each, prepared once.
    auto q = prepare(db_,
                     QStringLiteral("SELECT ") + select_columns(Reads::Searchable)
                         + QStringLiteral(" FROM songs WHERE uid = ?"),
                     "list searchable songs by uid");
    std::vector<model::Song> out;
    for (const auto& uid : uids) {
        exec(q, {QString::fromStdString(uid)}, "list searchable songs by uid");
        if (q.next()) {
            out.push_back(song_from_query(q));
        }
    }
    return out;
}

std::vector<std::int64_t> SongRepository::list_ids()
{
    auto q = exec(db_, QStringLiteral("SELECT id FROM songs ORDER BY id"), {}, "list song ids");
    std::vector<std::int64_t> out;
    while (q.next()) {
        out.push_back(q.value(0).toLongLong());
    }
    return out;
}

bool SongRepository::remove(std::int64_t id)
{
    Transaction tx(db_);
    ServiceRepository services(db_);
    services.detach_songs({id});

    auto q = exec(db_, QStringLiteral("DELETE FROM songs WHERE id = ?"),
                  {static_cast<qint64>(id)}, "delete song");
    const bool removed = q.numRowsAffected() > 0;
    tx.commit();
    return removed;

}

void SongRepository::set_theme_maps(
    const std::vector<std::pair<std::int64_t, nlohmann::json>>& maps)
{
    if (maps.empty()) {
        return;
    }
    Transaction tx(db_);
    // Prepared once: the statement is the same for every row.
    auto q = prepare(db_, QStringLiteral("UPDATE songs SET theme_map = ? WHERE id = ?"),
                     "set theme map");
    for (const auto& [id, tm] : maps) {
        exec(q, {json_to_qstring(tm.is_object() ? tm : nlohmann::json::object()),
                 static_cast<qint64>(id)},
             "set theme map");
    }
    tx.commit();

}

void SongRepository::set_verse_orders(
    const std::vector<std::pair<std::int64_t, std::string>>& orders)
{
    if (orders.empty()) {
        return;
    }
    Transaction tx(db_);
    auto q = prepare(db_, QStringLiteral("UPDATE songs SET verse_order = ? WHERE id = ?"),
                     "set verse order");
    for (const auto& [id, order] : orders) {
        exec(q, {QString::fromStdString(order), static_cast<qint64>(id)}, "set verse order");
    }
    tx.commit();

}

}  // namespace seventhslide::db
