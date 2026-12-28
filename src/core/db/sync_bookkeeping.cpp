#include "seventhslide/db/sync_bookkeeping.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/state_tables.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"

namespace seventhslide::db {
namespace {

/// A ``sync_media`` row from ``SELECT path, size, sha256, counter, machine``
/// (``sha256`` holds the root: a SHA-256, of the pieces' hashes).
MediaDigest media_row(const QSqlQuery& q)
{
    return MediaDigest{q.value(0).toString().toStdString(), q.value(1).toLongLong(),
                       q.value(2).toString().toStdString(),
                       SyncVersion{q.value(3).toLongLong(), q.value(4).toString().toStdString()}};
}

}  // namespace

std::optional<std::string> SyncBookkeeping::state(std::string_view key)
{
    auto q = exec(db_, QStringLiteral("SELECT value FROM sync_state WHERE key = ?"),
                  {sql_text(key)}, "read sync state");
    if (!q.next()) {
        return std::nullopt;
    }
    return q.value(0).toString().toStdString();
}

void SyncBookkeeping::set_state(std::string_view key, const std::string& value)
{
    exec(db_,
         QStringLiteral("INSERT INTO sync_state (key, value) VALUES (?, ?) "
                        "ON CONFLICT (key) DO UPDATE SET value = excluded.value"),
         {sql_text(key), sql_text(value)}, "write sync state");
}

std::optional<MediaDigest> SyncBookkeeping::media_digest(std::string_view path)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT path, size, sha256, counter, machine FROM sync_media "
                                 "WHERE path = ?"),
                  {sql_text(path)}, "read a media file's digest");
    if (!q.next()) {
        return std::nullopt;
    }
    return media_row(q);
}

void SyncBookkeeping::set_media_digest(const MediaDigest& digest)
{
    // The first declaration's bytes stand. Its version is the earliest any
    // declaration gives, so every computer comes to the same one, whatever
    // order the declarations reached it in.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): value() throws, as documented.
    const SyncVersion& version = digest.version.value();
    exec(db_,
         QStringLiteral("INSERT INTO sync_media (path, size, sha256, counter, machine) "
                        "VALUES (?, ?, ?, ?, ?) "
                        "ON CONFLICT (path) DO UPDATE SET counter = excluded.counter, "
                        "machine = excluded.machine "
                        "WHERE excluded.counter < sync_media.counter "
                        "OR (excluded.counter = sync_media.counter "
                        "AND excluded.machine < sync_media.machine)"),
         {sql_text(digest.path), static_cast<qint64>(digest.size), sql_text(digest.root),
          static_cast<qint64>(version.counter), sql_text(version.machine)},
         "write a media file's digest");
}

std::vector<MediaDigest> SyncBookkeeping::media_digests()
{
    auto q = exec(db_,
                  QStringLiteral("SELECT path, size, sha256, counter, machine FROM sync_media "
                                 "ORDER BY path"),
                  {}, "list media digests");
    std::vector<MediaDigest> out;
    while (q.next()) {
        out.push_back(media_row(q));
    }
    return out;
}

void SyncBookkeeping::for_each_media(const std::function<void(MediaDigest)>& take)
{
    auto q = prepare_forward_only(db_,
                                  QStringLiteral("SELECT path, size, sha256, counter, machine FROM sync_media "
                                                 "ORDER BY path"),
                                  "list media digests");
    exec(q, {}, "list media digests");
    while (q.next()) {
        take(media_row(q));
    }
}

void SyncBookkeeping::mark_everything()
{
    Transaction tx(db_);
    auto mark = prepare(db_,
                        QStringLiteral("INSERT OR IGNORE INTO sync_outbox (record_table, "
                                       "record_key) VALUES (?, ?)"),
                        "mark every record");
    for (const auto table : record_tables_in_order()) {
        for (const auto& key : record_keys(db_, table)) {
            exec(mark, {sql_text(table), sql_text(key)}, "mark every record");
        }
    }
    tx.commit();
}

void SyncBookkeeping::clear_marks()
{
    db_.exec("DELETE FROM sync_outbox");
}

void SyncBookkeeping::leave_synced_library()
{
    Transaction tx(db_);
    exec(db_, QStringLiteral("UPDATE library_meta SET value = lower(hex(randomblob(16))) WHERE key = ?"),
         {sql_text(k_library_uid_key)}, "give the library a uid of its own");
    for (const char* table : {"sync_shared", "sync_applied", "sync_state", "sync_held", "sync_outbox"}) {
        db_.exec(std::string("DELETE FROM ") + table);
    }
    drop_state_tables(db_);
    tx.commit();
}

bool SyncBookkeeping::synced_before()
{
    if (has_state_tables(db_)) {
        return true;
    }
    for (const char* table : {"sync_shared", "sync_applied", "sync_held", "sync_media"}) {
        if (db_.query_int64(std::string("SELECT EXISTS (SELECT 1 FROM ") + table + ")") != 0) {
            return true;
        }
    }
    return false;
}

void SyncBookkeeping::start_afresh()
{
    Transaction tx(db_);
    leave_synced_library();
    db_.exec("DELETE FROM sync_media");
    tx.commit();
}

}  // namespace seventhslide::db
