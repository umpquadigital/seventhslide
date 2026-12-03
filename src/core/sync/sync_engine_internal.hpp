#pragma once

// What the sync_engine*.cpp files share: the engine's log, where a table
// comes in the order records are written, a record's fields and name, the
// media files a record owns, and RecordWriter, which writes records in the
// order a snapshot holds them. Not part of the public API.
// Seam: db (the records and their tables); Qt Core for the log.

#include "seventhslide/sync/sync_engine.hpp"

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/util/error_text.hpp"

#include <QLoggingCategory>

#include <algorithm>
#include <cctype>
#include <iterator>
#include <optional>
#include <stdexcept>

namespace seventhslide::sync {

Q_DECLARE_LOGGING_CATEGORY(lc_engine)

using nlohmann::json;

/// Where ``table`` comes in ``db::record_tables_in_order``: records sorted by
/// it come after every record they refer to.
inline std::ptrdiff_t table_rank(std::string_view table)
{
    static const auto order = db::record_tables_in_order();
    return std::ranges::find(order, table) - order.begin();
}

/// The last change file applied from ``machine``; 0 before any.
inline std::int64_t applied_from(const std::map<std::string, std::int64_t>& applied,
                                 const std::string& machine)
{
    const auto it = applied.find(machine);
    return it != applied.end() ? it->second : 0;
}

/// ``doc``'s ``field``, null when it has none.
inline const json& field_of(const json& doc, const std::string& field)
{
    static const json none;
    if (!doc.is_object()) {
        return none;
    }
    const auto it = doc.find(field);
    return it == doc.end() ? none : *it;
}

inline std::string record_name(std::string_view table, std::string_view key)
{
    return std::string(table) + " " + std::string(key);
}

/// Whether ``ex`` is this computer's failing and not what was being written:
/// the database busy, read-only, full, failing or damaged, refused access, or
/// out of memory.
/// SQLite may have rolled the whole transaction back for one of these.
inline bool about_this_computer(const db::DatabaseError& ex)
{
    switch (ex.code()) {
    case 3:   // SQLITE_PERM
    case 4:   // SQLITE_ABORT
    case 5:   // SQLITE_BUSY
    case 6:   // SQLITE_LOCKED
    case 7:   // SQLITE_NOMEM
    case 8:   // SQLITE_READONLY
    case 9:   // SQLITE_INTERRUPT
    case 10:  // SQLITE_IOERR
    case 11:  // SQLITE_CORRUPT
    case 13:  // SQLITE_FULL
    case 14:  // SQLITE_CANTOPEN
    case 15:  // SQLITE_PROTOCOL
    case 17:  // SQLITE_SCHEMA
    case 22:  // SQLITE_NOLFS
    case 23:  // SQLITE_AUTH
    case 26:  // SQLITE_NOTADB
        return true;
    default:
        return false;
    }
}

/// Run ``step``, in a transaction or savepoint of its caller's that is rolled
/// back when it throws. Nothing when it went through; why not when it threw
/// for what it was given: a field its table has not, a write the database
/// refuses for what it holds. What is this computer's failing and not what
/// it was given (``about_this_computer``) is thrown on.
template <typename Step>
std::optional<NotApplied> not_applicable(Step&& step)
{
    try {
        step();
        return std::nullopt;
    } catch (const db::DatabaseError& ex) {
        if (about_this_computer(ex)) {
            throw;
        }
        return NotApplied{{}, 0, util::message_for_people(ex), ex.what()};
    } catch (const std::invalid_argument& ex) {
        return NotApplied{{}, 0, ex.what(), ex.what()};
    } catch (const std::runtime_error& ex) {
        return NotApplied{{}, 0, util::message_for_people(ex), ex.what()};
    }
}

/// ``change``, of a library of an earlier schema, as this one has its
/// records: the fields this schema has not (dropped since) left out. False,
/// leaving it be, when its table is one this schema has not.
bool as_this_schema(db::Database& db, Change& change);

/// Whether ``shared`` says its record was deleted: it holds none, and who
/// deleted it. One with no versions (``catch_up``) says nothing of it.
inline bool is_tombstone(const db::SharedCopy& shared)
{
    return !shared.document && !shared.versions.empty();
}

/// A table whose records others point at by their key, which they hold: a
/// uid, or a file's name. Pointing at one counts as using it, which wins over
/// a delete.
inline bool named_by_others(std::string_view table)
{
    return db::syncs_by_uid(table) || db::is_file_table(table);
}

/// The media files ``table``'s record ``key``, holding ``document``, owns
/// (``db::k_sync_files``): paths under the media folder, "images/<name>".
inline std::vector<std::string> files_of(std::string_view table, std::string_view key,
                                         const json& document)
{
    std::vector<std::string> out;
    for (const auto& f : db::k_sync_files) {
        if (f.table != table) {
            continue;
        }
        const std::string folder(f.folder);
        if (f.in == db::FileIn::Key) {
            if (db::is_media_file_name(key)) {
                out.push_back(folder + "/" + std::string(key));
            }
            continue;
        }
        // Each URL "/static/<folder>/<name>" in it (".../<owner>/<name>" for
        // a folder of owners), each part running to the first character no
        // file name here has (a quote, a backslash).
        const auto text = document.dump();
        const auto prefix = "/static/" + folder + "/";
        const auto part_end = [&text](std::size_t from) {
            while (from < text.size()
                   && ((text[from] >= 'a' && text[from] <= 'z') || (text[from] >= 'A' && text[from] <= 'Z')
                       || (text[from] >= '0' && text[from] <= '9') || text[from] == '.'
                       || text[from] == '_' || text[from] == '-')) {
                ++from;
            }
            return from;
        };
        for (auto at = text.find(prefix); at != std::string::npos; at = text.find(prefix, at)) {
            at += prefix.size();
            auto end = part_end(at);
            if (f.per_owner) {
                if (end >= text.size() || text[end] != '/'
                    || !db::is_media_file_name(text.substr(at, end - at))) {
                    continue;
                }
                end = part_end(end + 1);
            }
            if (const auto name = text.substr(at, end - at); db::is_sync_media_path(folder + "/" + name)) {
                out.push_back(folder + "/" + name);
            }
        }
    }
    std::ranges::sort(out);
    const auto [first, last] = std::ranges::unique(out);
    out.erase(first, last);
    return out;
}

/// ``a`` without what is also in ``b``; both sorted.
inline std::vector<std::string> without(const std::vector<std::string>& a,
                                        const std::vector<std::string>& b)
{
    std::vector<std::string> out;
    std::ranges::set_difference(a, b, std::back_inserter(out));
    return out;
}

/// Writes a snapshot's records in the order its parts hold them, a part at a
/// time, each with its shared copy. What a record points at in a table before
/// its own came before it; one of its own table may come after it (a folder's
/// parent, a service item another plays after), across parts too. A record
/// that cannot be without such a one waits, and one pointing at such a one is
/// written again, each once its table is done, its document held till then.
/// Keys are random, so that is about half the records naming one of their
/// own table: folders and service items, which are small.
///
/// A snapshot's record may name one deleted since (``is_tombstone``), as its
/// shared copy does everywhere: nothing marks a record for a reference inside
/// its JSON, nor the entries a folder takes with it. It is taken without it,
/// its shared copy as given: with nothing in that reference's place, as it
/// reads where the delete was applied, or not at all when it cannot be
/// without it (a folder's entry), as it went there. A folder in one deleted
/// is taken at the top, though it went with it there. Naming one that was
/// never deleted, and is not in the snapshot, it is not written whole
/// (``write_waiting``).
class RecordWriter {
public:
    /// ``what`` begins what a record it cannot write throws: of a snapshot,
    /// ``UnusableSnapshot`` (no computer can take it); otherwise
    /// ``std::runtime_error``.
    RecordWriter(db::Database& db, db::SyncBookkeeping& book, std::string what, bool of_snapshot)
        : db_(db), book_(book), what_(std::move(what)), of_snapshot_(of_snapshot)
    {
    }

    /// Write ``document`` as ``table``'s record ``key``, taking ``id_here``
    /// if free, then ``shared`` as its shared copy (with the id the record
    /// has here, when it has none), now or once it can be.
    void write(const std::string& table, const std::string& key, json document, std::optional<std::int64_t> id_here,
               std::optional<db::SharedCopy> shared)
    {
        if (table != table_) {
            table_done();
            table_ = table;
        }
        Waiting w{table, key, std::move(document), id_here, std::move(shared)};
        if (!try_write(w)) {
            waiting_.push_back(std::move(w));
        }
    }

    /// Write what waits. Returns "table key" of each not written whole: one
    /// that needs a record not here.
    std::vector<std::string> write_waiting()
    {
        table_done();
        std::vector<std::string> broken;
        for (const auto* list : {&waiting_, &again_}) {
            for (const auto& w : *list) {
                broken.push_back(record_name(w.table, w.key));
            }
        }
        waiting_.clear();
        again_.clear();
        return broken;
    }

    /// Write what waits. Throws, after ``what``, for a record this library
    /// cannot take, or one that names a record the snapshot lacks, not deleted.
    void finish()
    {
        if (const auto broken = write_waiting(); !broken.empty()) {
            refuse(what_ + ": " + broken.front() + " needs a record it does not hold");
        }
    }

private:
    struct Waiting {
        std::string table;
        std::string key;
        json document;
        std::optional<std::int64_t> id_here;
        std::optional<db::SharedCopy> shared;
        /// What it named that was not here when last tried.
        std::set<std::pair<std::string, std::string>> missing = {};
    };

    db::RecordWrite write_record(const Waiting& w, std::optional<std::int64_t> id_here)
    {
        try {
            return db::write_record(db_, w.table, w.key, w.document, id_here);
        } catch (const std::invalid_argument& ex) {
            refuse(what_ + ": a record in it is not one this library can take (" + ex.what() + ")");
        }
    }

    /// Whether ``w`` was written; one pointing at a record not here yet goes
    /// on to be written again.
    bool try_write(Waiting& w)
    {
        auto written = write_record(w, w.id_here);
        w.missing = std::move(written.missing);
        if (!written.written) {
            return false;
        }
        if (w.shared) {
            if (!w.shared->id_here) {
                w.shared->id_here = db::record_id(db_, w.table, w.key);
            }
            book_.set_shared(w.table, w.key, *w.shared);
            w.shared.reset();
        }
        if (!written.unresolved.empty()) {
            again_.push_back(std::move(w));
        }
        return true;
    }

    /// The last table's records are all here: what waited for one of them.
    void table_done()
    {
        for (bool progress = true; progress && !waiting_.empty();) {
            progress = false;
            std::vector<Waiting> still;
            for (auto& w : waiting_) {
                if (try_write(w)) {
                    progress = true;
                } else {
                    still.push_back(std::move(w));
                }
            }
            waiting_ = std::move(still);
        }
        std::vector<Waiting> again;
        for (auto& w : again_) {
            auto written = write_record(w, std::nullopt);
            if (!written.unresolved.empty()) {
                w.missing = std::move(written.missing);
                again.push_back(std::move(w));
            }
        }
        again_ = std::move(again);
        if (of_snapshot_) {
            std::erase_if(waiting_, [&](const Waiting& w) { return take_without(w); });
            std::erase_if(again_, [&](const Waiting& w) { return take_without(w); });
        }
    }

    /// Whether all that ``w`` still names that is not here was deleted: then
    /// it is as it stays, with its shared copy.
    bool take_without(const Waiting& w)
    {
        const bool all_deleted = !w.missing.empty() && std::ranges::all_of(w.missing, [&](const auto& record) {
            const auto shared = book_.shared(record.first, record.second);
            return shared && is_tombstone(*shared);
        });
        if (all_deleted && w.shared) {
            book_.set_shared(w.table, w.key, *w.shared);
        }
        return all_deleted;
    }

    db::Database& db_;
    db::SyncBookkeeping& book_;
    [[noreturn]] void refuse(const std::string& why) const
    {
        if (of_snapshot_) {
            throw UnusableSnapshot(why);
        }
        throw std::runtime_error(why);
    }

    std::string what_;
    bool of_snapshot_;
    std::string table_;
    std::vector<Waiting> waiting_;
    std::vector<Waiting> again_;
};

}  // namespace seventhslide::sync
