#include "shipped_bibles.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/util/strings.hpp>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <exception>
#include <optional>
#include <string_view>
#include <utility>

namespace seventhslide::app {
namespace {

[[nodiscard]] QStringList shipped_files(const QString& dir)
{
    return QDir(dir).entryList({QStringLiteral("*.xml")}, QDir::Files, QDir::Name);
}

constexpr int k_sqlite_busy = 5;
/// How long the worker's connection waits for another writer before it
/// looks whether the take was closed.
constexpr int k_busy_step_ms = 100;
/// How long it waits for another writer (sync's) in all, as one take.
constexpr auto k_longest_wait = std::chrono::seconds(60);

/// Begin a write on ``db`` into ``tx``, waiting for another writer in short
/// steps: false, nothing begun, once ``take`` is closed. Throws once the
/// other writer has held the library too long.
[[nodiscard]] bool begin_write(db::Database& db, const BibleWrite& take,
                               std::optional<db::Transaction>& tx)
{
    const auto until = std::chrono::steady_clock::now() + k_longest_wait;
    while (!take.closed()) {
        try {
            tx.emplace(db);
            return true;
        } catch (const db::DatabaseError& ex) {
            if (ex.code() != k_sqlite_busy || std::chrono::steady_clock::now() >= until) {
                throw;
            }
        }
    }
    return false;
}

/// Copy what ``db`` committed into the library's file, waiting for no one.
/// Left to the next commit that checkpoints, on any connection, if it fails.
void checkpoint(db::Database& db)
{
    try {
        db.exec("PRAGMA wal_checkpoint(PASSIVE)");
    } catch (const std::exception& ex) {
        qWarning("SeventhSlide: could not checkpoint the shipped Bibles: %s", ex.what());
    }
}

[[nodiscard]] bool holds_named(db::BibleRepository& repo, const std::string& name)
{
    const auto lower = util::to_lower(name);
    return std::ranges::any_of(repo.list_all(), [&lower](const model::Bible& bible) {
        return util::to_lower(bible.name) == lower;
    });
}

}  // namespace

void BibleWrite::close()
{
    const std::lock_guard lock(mutex_);
    closed_ = true;
}

void BibleWrite::stop()
{
    std::unique_lock lock(mutex_);
    closed_ = true;
    let_go_.wait(lock, [this] { return !holding_; });
}

bool BibleWrite::hold()
{
    const std::lock_guard lock(mutex_);
    if (closed_) {
        return false;
    }
    holding_ = true;
    return true;
}

bool BibleWrite::holding() const
{
    const std::lock_guard lock(mutex_);
    return holding_;
}

void BibleWrite::let_go()
{
    {
        const std::lock_guard lock(mutex_);
        holding_ = false;
    }
    let_go_.notify_all();
}

bool BibleWrite::commit(db::Transaction& tx)
{
    const std::lock_guard lock(mutex_);
    if (closed_) {
        return false;
    }
    tx.commit();
    return true;
}

std::vector<std::string> shipped_bible_abbreviations(const QString& dir)
{
    std::vector<std::string> out;
    for (const auto& name : shipped_files(dir)) {
        out.push_back(QFileInfo(name).completeBaseName().toStdString());
    }
    return out;
}

std::vector<ShippedBible> read_shipped_bibles(const QString& dir)
{
    std::vector<ShippedBible> out;
    for (const auto& name : shipped_files(dir)) {
        QFile file(QDir(dir).filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            qWarning("SeventhSlide: could not open the shipped Bible %s", qPrintable(name));
            continue;
        }
        const auto bytes = file.readAll();
        try {
            auto bible = parse::parse_bible_bytes(
                std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
            if (bible.verses.empty()) {
                qWarning("SeventhSlide: the shipped Bible %s has no verses", qPrintable(name));
                continue;
            }
            out.push_back(ShippedBible{
                .abbreviation = QFileInfo(name).completeBaseName().toStdString(),
                .bible = std::move(bible),
            });
        } catch (const std::exception& ex) {
            qWarning("SeventhSlide: could not read the shipped Bible %s: %s", qPrintable(name),
                     ex.what());
        }
    }
    return out;
}

bool take_shipped_bibles_into(const std::filesystem::path& database,
                              const std::vector<ShippedBible>& bibles,
                              BibleWrite& take,
                              const std::function<void()>& took_one)
{
    if (!take.hold()) {
        return false;
    }
    // However this ends, once the connection below has closed: the take is
    // over (the window's thread reads a closed one as no longer running), and
    // then the library is let go of.
    const auto done = qScopeGuard([&take] {
        take.close();
        take.let_go();
    });
    try {
        auto db = db::Database::open_file(database);
        // It waits for another writer in short steps, so it sees the take
        // closed (begin_write); and it checkpoints after its own commits,
        // outside the take's lock, rather than in them.
        db.exec("PRAGMA busy_timeout = " + std::to_string(k_busy_step_ms));
        db.exec("PRAGMA wal_autocheckpoint = 0");
        db::BibleRepository repo(db);
        const auto keep_going = [&take] { return !take.closed(); };
        // One step for the note alone when none read.
        const auto steps = std::max<std::size_t>(bibles.size(), 1);
        for (std::size_t i = 0; i < steps; ++i) {
            std::optional<db::Transaction> tx;
            // (begin_write said whether tx holds one; clang-tidy cannot see it.)
            if (!begin_write(db, take, tx) || !tx) {
                return false;
            }
            // A sync may have brought the note since the last step.
            if (repo.bundled_taken()) {
                return true;
            }
            bool took = false;
            if (i < bibles.size() && !holds_named(repo, bibles[i].bible.name)) {
                const auto& shipped = bibles[i];
                const auto id = repo.import_bible(shipped.bible.name, shipped.bible.copyright,
                                                  shipped.bible.verses, keep_going);
                (void)repo.set_abbreviation(id, shipped.abbreviation);
                took = true;
            }
            if (i + 1 == steps) {
                repo.note_bundled_taken();
            }
            if (!take.commit(*tx)) {
                return false;
            }
            checkpoint(db);
            if (took && took_one) {
                took_one();
            }
        }
        return true;
    } catch (const db::ImportStopped&) {
        return false;
    } catch (const std::exception& ex) {
        // Those taken stay, and are not taken again; the rest are tried the
        // next time the library opens.
        qWarning("SeventhSlide: could not copy the shipped Bibles in: %s", ex.what());
        return false;
    }
}

std::optional<std::int64_t> import_bible_into(const std::filesystem::path& database,
                                              const parse::ParsedBible& bible,
                                              BibleWrite& take)
{
    if (!take.hold()) {
        return std::nullopt;
    }
    const auto done = qScopeGuard([&take] {
        take.close();
        take.let_go();
    });
    try {
        auto db = db::Database::open_file(database);
        db.exec("PRAGMA busy_timeout = " + std::to_string(k_busy_step_ms));
        db.exec("PRAGMA wal_autocheckpoint = 0");
        db::BibleRepository repo(db);
        std::optional<db::Transaction> tx;
        if (!begin_write(db, take, tx) || !tx) {
            return std::nullopt;
        }
        const auto id = repo.import_bible(bible.name, bible.copyright, bible.verses,
                                          [&take] { return !take.closed(); });
        if (!take.commit(*tx)) {
            return std::nullopt;
        }
        checkpoint(db);
        return id;
    } catch (const db::ImportStopped&) {
        return std::nullopt;
    }
}

}  // namespace seventhslide::app
