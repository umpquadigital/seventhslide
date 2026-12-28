#include "seventhslide/db/song_repository.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_records.hpp"

#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/music/key.hpp"
#include "seventhslide/music/transpose.hpp"
#include "seventhslide/parse/song_sections.hpp"
#include "seventhslide/util/word_list.hpp"

#include <cstdint>
#include <stdexcept>
#include <utility>

#include <QSqlQuery>
#include <QStringList>

namespace seventhslide::db {
namespace {

/// The song columns, in the order ``bind_song_columns`` binds them and (after
/// ``id``) ``song_from_query`` reads them. Every statement below is built from
/// this list, so a column is added here and in those two functions alone.
QStringList column_names()
{
    return QStringLiteral("title lyrics verse_order authors songbooks theme_map copyright "
                          "ccli_song_number show_copyright key transpose capo play_spelling "
                          "meter topics comments")
        .split(QLatin1Char(' '));
}

/// ``id`` and every column. A ``summary`` reads ``''`` for the lyrics, so that
/// every other column stays where ``song_from_query`` looks for it.
QString select_columns(bool summary = false)
{
    auto names = column_names();
    if (summary) {
        names.replace(names.indexOf(QLatin1String("lyrics")), QStringLiteral("''"));
    }
    return QStringLiteral("id, ") + names.join(QStringLiteral(", "));
}

model::Song song_from_query(QSqlQuery& q)
{
    // A NULL column reads as an empty string.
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
    song.theme_map = parse_json_object(next());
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
    song.topics = util::normalize_word_list(json::strings_in(topics));
    song.comments = next().toStdString();
    parse::fill_verse_order(song.lyrics, song.verse_order);
    return song;
}

void bind_song_columns(QSqlQuery& q, const model::Song& song)
{
    q.addBindValue(QString::fromStdString(song.title));
    q.addBindValue(QString::fromStdString(song.lyrics));
    q.addBindValue(QString::fromStdString(song.verse_order));
    q.addBindValue(json_to_qstring(model::authors_to_json(song.authors)));
    q.addBindValue(json_to_qstring(model::songbooks_to_json(song.songbooks)));
    q.addBindValue(json_to_qstring(json::as_object(song.theme_map)));
    q.addBindValue(QString::fromStdString(song.copyright));
    q.addBindValue(QString::fromStdString(song.ccli_song_number));
    q.addBindValue(song.show_copyright ? 1 : 0);
    q.addBindValue(QString::fromStdString(song.key));
    q.addBindValue(music::transpose_amount(song.transpose));
    q.addBindValue(music::capo_fret(song.capo));
    q.addBindValue(QString::fromUtf8(
        music::spelling_name(music::play_spelling_for(song.transpose, song.play_spelling))));
    q.addBindValue(QString::fromStdString(song.meter));
    q.addBindValue(json_to_qstring(nlohmann::json(util::normalize_word_list(song.topics))));
    q.addBindValue(QString::fromStdString(song.comments));
}

/// Every song, by title.
std::vector<model::Song> list_songs(Database& db, bool summary, std::string_view context)
{
    const QString sql = QStringLiteral("SELECT ") + select_columns(summary)
                        + QStringLiteral(" FROM songs ORDER BY title COLLATE NOCASE ASC, id ASC");
    auto q = exec(db, sql, {}, context);
    return rows_of(q, song_from_query);
}

}  // namespace

std::int64_t SongRepository::insert(model::Song& song)
{
    const auto names = column_names();
    const QStringList marks(names.size(), QStringLiteral("?"));
    const QString sql = QStringLiteral("INSERT INTO songs (") + names.join(QStringLiteral(", "))
                        + QStringLiteral(") VALUES (") + marks.join(QStringLiteral(", ")) + QStringLiteral(")");
    write_sendable(db_, "songs", std::nullopt, [&] {
        auto q = prepare(db_, sql, "insert song");
        bind_song_columns(q, song);
        exec(q, {}, "insert song");
        return q;
    });
    const auto id = db_.last_insert_id();
    song.id = id;
    return id;
}

void SongRepository::update(const model::Song& song)
{
    if (!song.id) {
        throw std::invalid_argument("SongRepository::update requires song.id");
    }
    // ``column=?`` for every column.
    const QString sql = QStringLiteral("UPDATE songs SET ") + column_names().join(QStringLiteral("=?, "))
                        + QStringLiteral("=? WHERE id=?");
    write_sendable(db_, "songs", song.id, [&] {
        auto q = prepare(db_, sql, "update song");
        bind_song_columns(q, song);
        q.addBindValue(sql_id(song.id));
        exec(q, {}, "update song");
        return q;
    });
}

std::optional<model::Song> SongRepository::get(std::int64_t id)
{
    const QString sql = QStringLiteral("SELECT ") + select_columns()
                        + QStringLiteral(" FROM songs WHERE id = ?");
    return first_row(exec(db_, sql, {sql_id(id)}, "get song"), song_from_query);
}

std::vector<model::Song> SongRepository::list_summaries()
{
    return list_songs(db_, true, "list song summaries");
}

std::vector<model::Song> SongRepository::list_searchable()
{
    return list_songs(db_, false, "list searchable songs");
}

std::vector<model::Song> SongRepository::list_searchable(const std::set<std::string>& uids)
{
    // One indexed lookup each, prepared once.
    auto q = prepare(db_,
                     QStringLiteral("SELECT ") + select_columns()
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
    return rows_of(q, row_id);
}

bool SongRepository::remove(std::int64_t id)
{
    return delete_row(db_, "songs", id, "delete song");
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
        exec(q, {json_to_qstring(json::as_object(tm)), sql_id(id)}, "set theme map");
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
        exec(q, {QString::fromStdString(order), sql_id(id)}, "set verse order");
    }
    tx.commit();
}

}  // namespace seventhslide::db
