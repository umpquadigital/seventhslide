// The library's Bibles (see the header).

#include "bible_library_controller.hpp"

#include "bible_reference.hpp"
#include "entry_error.hpp"
#include "local_file_path.hpp"
#include "refusals.hpp"

#include <seventhslide/db/bible_lookup.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/parse/bible.hpp>

#include <QMetaObject>
#include <QScopeGuard>
#include <QSettings>
#include <QVariant>
#include <QVariantList>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace {

/// This computer's setting for the Bible last used in the library ``db``
/// holds: its uid.
QString last_bible_setting(db::Database& db)
{
    return QStringLiteral("library/bible/") + QString::fromStdString(db::library_uid(db));
}

}  // namespace

void BibleLibraryController::attach(db::Database& db)
{
    stop_taking_bibles();
    db_ = &db;
    bible_repo_ = std::make_unique<db::BibleRepository>(db);
    ++generation_;
    // Once the open has settled, so whether this computer only views the
    // library, or joined it, is known.
    QMetaObject::invokeMethod(
        this,
        [this, generation = generation_] {
            if (generation == generation_) {
                take_shipped_bibles();
            }
        },
        Qt::QueuedConnection);
}

void BibleLibraryController::detach()
{
    stop_taking_bibles();
    ++generation_;
    bible_repo_.reset();
    db_ = nullptr;
    selected_bible_id_.reset();
    selected_bible_name_.clear();
    selected_bible_abbreviation_.clear();
    selected_bible_book_.clear();
    selected_bible_chapter_ = 0;
}

BibleLibraryController::BibleLibraryController(QObject* parent)
    : QObject(parent)
    , bible_model_(this)
    , enabled_bible_model_(this)
    , bible_verses_model_(this)
{
    workers_.setMaxThreadCount(1);
    bible_imports_pool_.setMaxThreadCount(1);
}

BibleLibraryController::~BibleLibraryController()
{
    // A copy still running posts to this object: it is done before it goes.
    stop_taking_bibles();
    workers_.waitForDone();
    bible_imports_pool_.waitForDone();
}

void BibleLibraryController::refresh_bibles()
{
    if (!bible_repo_) {
        bible_model_.set_bibles({});
        enabled_bible_model_.set_bibles({});
        return;
    }
    auto all = bible_repo_->list_all();
    std::vector<model::Bible> enabled;
    std::ranges::copy_if(all, std::back_inserter(enabled),
                         [](const model::Bible& b) { return b.enabled && b.id; });
    const auto selected = std::ranges::find_if(enabled, [this](const model::Bible& b) {
        return selected_bible_id_ && b.id == selected_bible_id_;
    });
    if (selected != enabled.end()) {
        // Still offered: its name or abbreviation may have changed.
        selected_bible_name_ = QString::fromStdString(selected->name);
        selected_bible_abbreviation_ = QString::fromStdString(selected->abbreviation);
        emit bibleBrowseChanged();
    } else if (!enabled.empty()) {
        // None yet, or the selected one was deleted or switched off.
        const auto uid = QSettings().value(last_bible_setting(*db_)).toString().toStdString();
        const auto last = std::ranges::find(enabled, uid, &model::Bible::uid);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): enabled holds only Bibles with an id.
        selectBible(*(last != enabled.end() ? *last : enabled.front()).id);
    } else if (selected_bible_id_) {
        selectBible(-1);
    }
    bible_model_.set_bibles(std::move(all));
    enabled_bible_model_.set_bibles(std::move(enabled));
}

void BibleLibraryController::take_shipped_bibles()
{
    if (!bible_repo_ || db_ == nullptr || db_->is_memory() || !may_write() || !may_take_shipped()
        || (bible_take_ && !bible_take_->closed())
        || shipped_bible_abbreviations(shipped_bibles_dir_).empty()) {
        return;
    }
    try {
        if (bible_repo_->bundled_taken()) {
            return;
        }
    } catch (const std::exception& ex) {
        qWarning("SeventhSlide: could not read whether the shipped Bibles were copied in: %s",
                 ex.what());
        return;
    }
    auto take = std::make_shared<BibleWrite>();
    bible_take_ = take;
    // The checks above hold while the take is open: attach and detach stop
    // it, and so does recheck_taking_bibles once they no longer hold.
    workers_.start([this, take, database = db_->path(), dir = shipped_bibles_dir_,
                    generation = generation_] {
        const auto took = [this, generation] {
            QMetaObject::invokeMethod(
                this, [this, generation] { took_shipped_bible(generation); },
                Qt::QueuedConnection);
        };
        if (!take->closed()) {
            (void)take_shipped_bibles_into(database, read_shipped_bibles(dir), *take, took);
        }
        took();
    });
}

void BibleLibraryController::recheck_taking_bibles()
{
    if (bible_take_ && !bible_take_->closed() && (!may_write() || !may_take_shipped())) {
        bible_take_->stop();
    }
    if (!may_write()) {
        for (const auto& write : bible_imports_) {
            write->stop();
        }
    }
}

void BibleLibraryController::stop_taking_bibles()
{
    if (bible_take_) {
        bible_take_->stop();
    }
    for (const auto& write : bible_imports_) {
        write->stop();
    }
    bible_imports_.clear();
}

bool BibleLibraryController::taking_bibles() const
{
    return (bible_take_ && bible_take_->holding())
           || std::ranges::any_of(bible_imports_,
                                  [](const auto& write) { return write->holding(); });
}

void BibleLibraryController::took_shipped_bible(std::uint64_t generation)
{
    // For a library that has gone: the next one reads its own.
    if (generation != generation_) {
        return;
    }
    refresh_bibles();
    recheck_taking_bibles();
}

bool BibleLibraryController::selectBible(qint64 bible_id)
try {
    selected_bible_id_.reset();
    selected_bible_name_.clear();
    selected_bible_abbreviation_.clear();
    selected_bible_book_.clear();
    selected_bible_chapter_ = 0;
    bible_verses_model_.clear();
    if (!bible_repo_ || bible_id < 0) {
        emit bibleBrowseChanged();
        return false;
    }
    selected_bible_id_ = bible_id;
    if (const auto bible = bible_repo_->get(*selected_bible_id_)) {
        selected_bible_name_ = QString::fromStdString(bible->name);
        selected_bible_abbreviation_ = QString::fromStdString(bible->abbreviation);
        QSettings().setValue(last_bible_setting(*db_), QString::fromStdString(bible->uid));
    }
    emit bibleBrowseChanged();
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

QVariantMap BibleLibraryController::resolveBibleRef(const QString& reference)
try {
    QVariantMap out;
    out.insert(QStringLiteral("success"), false);

    auto fail = [&](const QString& message) -> QVariantMap {
        bible_verses_model_.clear();
        out.insert(QStringLiteral("message"), message);
        return out;
    };

    if (!bible_repo_ || !selected_bible_id_) {
        return fail(refusal::no_bible_chosen());
    }

    const auto found = db::resolve_reference(*bible_repo_, *selected_bible_id_,
                                             reference.toStdString());
    if (!found.ok) {
        return fail(QString::fromStdString(found.message));
    }

    // Align the browse selection, so playBible and the rundown's Bible add
    // work on it afterwards.
    selected_bible_book_ = QString::fromStdString(found.book);
    selected_bible_chapter_ = found.chapter;
    bible_verses_model_.set_verses(found.verses);

    QVariantList verse_rows;
    verse_rows.reserve(static_cast<int>(found.verses.size()));
    for (const auto& v : found.verses) {
        QVariantMap row;
        row.insert(QStringLiteral("verse_num"), v.verse_num);
        row.insert(QStringLiteral("text"), QString::fromStdString(v.text));
        verse_rows.push_back(row);
    }

    out.insert(QStringLiteral("success"), true);
    out.insert(QStringLiteral("bible_id"), static_cast<qint64>(*selected_bible_id_));
    out.insert(QStringLiteral("book"), selected_bible_book_);
    out.insert(QStringLiteral("chapter"), found.chapter);
    out.insert(QStringLiteral("verse_start"), found.verse_start);
    out.insert(QStringLiteral("verse_end"), found.verse_end);
    out.insert(QStringLiteral("ref"), QString::fromStdString(found.ref));
    out.insert(QStringLiteral("verses"), verse_rows);
    emit bibleBrowseChanged();
    return out;
} catch (const std::exception& ex) {
    // Runs on every keystroke of the search field, which answers a reference
    // that does not resolve with books to choose from, not with its
    // "message". A library that cannot be read is not such a reference, so
    // the shell says so, once; the field carries on as for one that did not
    // resolve.
    bible_verses_model_.clear();
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {{QStringLiteral("success"), false}};
}

QStringList BibleLibraryController::suggestBibleBooks(const QString& text)
try {
    if (!bible_repo_ || !selected_bible_id_ || text.trimmed().isEmpty()) {
        return {};
    }
    return bible_book_suggestions(bible_repo_->list_books(*selected_bible_id_), text);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

QString BibleLibraryController::withBibleBook(const QString& text, const QString& book)
{
    return with_bible_book(text, book);
}

QString BibleLibraryController::renameBible(qint64 bible_id, const QString& name)
try {
    if (!bible_repo_) {
        return refusal::no_library();
    }
    if (bible_id < 0) {
        return refusal::bible_gone();
    }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return refusal::name_required();
    }
    if (!bible_repo_->rename(bible_id, trimmed.toStdString())) {
        return refusal::bible_gone();
    }
    refresh_bibles();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString BibleLibraryController::setBibleAbbreviation(qint64 bible_id, const QString& abbreviation)
try {
    if (!bible_repo_) {
        return refusal::no_library();
    }
    if (bible_id < 0 || !bible_repo_->set_abbreviation(bible_id, abbreviation.toStdString())) {
        return refusal::bible_gone();
    }
    refresh_bibles();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString BibleLibraryController::setBibleEnabled(qint64 bible_id, bool enabled)
try {
    if (!bible_repo_) {
        return refusal::no_library();
    }
    if (bible_id < 0 || !bible_repo_->set_enabled(bible_id, enabled)) {
        return refusal::bible_gone();
    }
    refresh_bibles();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString BibleLibraryController::deleteBible(qint64 bible_id)
try {
    if (!bible_repo_) {
        return refusal::no_library();
    }
    if (bible_id < 0) {
        return refusal::bible_gone();
    }
    if (!bible_repo_->remove(bible_id)) {
        return refusal::bible_gone();
    }
    if (selected_bible_id_ && *selected_bible_id_ == bible_id) {
        selectBible(-1);
    }
    refresh_bibles();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

namespace {

/// The Bible in the file at ``path``.
parse::ParsedBible read_bible_file(const std::filesystem::path& path)
{
    SEVENTHSLIDE_EXPECT_OFF_GUI("Reading a Bible file");
    return parse::parse_bible_file(path);
}

/// What ``importBible`` tells of a Bible written off the window's thread.
struct BibleImported {
    /// None when the file has no verse, or the write was stopped.
    std::optional<std::int64_t> id;
    std::string name;
    int verses = 0;
};

[[nodiscard]] QVariantMap import_failed(const QString& why)
{
    return {{QStringLiteral("error"), why}};
}

[[nodiscard]] QString no_verses()
{
    return BibleLibraryController::tr("That file has no verses SeventhSlide can read.");
}

/// The library an import was asked for has closed, or another opened.
[[nodiscard]] QString library_changed()
{
    return BibleLibraryController::tr("The library changed before the import was done.");
}

}  // namespace

qint64 BibleLibraryController::importBible(const QString& local_path)
{
    const qint64 id = ++last_request_;
    if (!bible_repo_ || db_ == nullptr) {
        return refuse_bible(id, refusal::no_library());
    }
    if (!may_write()) {
        return refuse_bible(id, refusal::view_only());
    }
    const auto path = local_path_from_qml(local_path);
    if (db_->is_memory()) {
        // No other connection can open it: read there, written here.
        run_off_gui(this, bible_imports_pool_, [path] { return read_bible_file(path); },
                    [this, id, generation = generation_](const OffGui<parse::ParsedBible>& bible) {
                        emit bibleImported(id, insert_bible(bible, generation));
                    });
        return id;
    }
    std::erase_if(bible_imports_, [](const auto& write) { return write->closed(); });
    auto write = std::make_shared<BibleWrite>();
    bible_imports_.push_back(write);
    run_off_gui(
        this, bible_imports_pool_,
        [path, write, database = db_->path()] {
            // However it ends, the write is over: it is let go of.
            const auto over = qScopeGuard([&write] { write->close(); });
            const auto bible = read_bible_file(path);
            BibleImported out{.name = bible.name, .verses = static_cast<int>(bible.verses.size())};
            if (!bible.verses.empty()) {
                out.id = import_bible_into(database, bible, *write);
            }
            return out;
        },
        [this, id, generation = generation_](const OffGui<BibleImported>& imported) {
            if (imported.error) {
                emit bibleImported(id, import_failed(imported.error_text("importBible")));
                return;
            }
            if (generation != generation_) {
                emit bibleImported(id, import_failed(library_changed()));
                return;
            }
            const auto& done = *imported.value;
            if (done.verses == 0) {
                emit bibleImported(id, import_failed(no_verses()));
                return;
            }
            if (!done.id) {
                // Stopped: the library may no longer be written here.
                emit bibleImported(id, import_failed(may_write() ? library_changed()
                                                                 : refusal::view_only()));
                return;
            }
            try {
                refresh_bibles();
            } catch (const std::exception& ex) {
                // It is in: told so, whatever the list says.
                (void)report_entry_error("importBible", ex);
            }
            emit bibleImported(id, {{QStringLiteral("id"), static_cast<qint64>(*done.id)},
                                    {QStringLiteral("name"), QString::fromStdString(done.name)},
                                    {QStringLiteral("verseCount"), done.verses}});
        });
    return id;
}

qint64 BibleLibraryController::refuse_bible(qint64 id, const QString& why)
{
    // After the caller has its id.
    QMetaObject::invokeMethod(
        this, [this, id, why] { emit bibleImported(id, import_failed(why)); },
        Qt::QueuedConnection);
    return id;
}

QVariantMap BibleLibraryController::insert_bible(const OffGui<parse::ParsedBible>& bible,
                                                 std::uint64_t generation)
try {
    if (bible.error) {
        return import_failed(bible.error_text("importBible"));
    }
    if (generation != generation_ || !bible_repo_ || !bible.value) {
        return import_failed(library_changed());
    }
    const auto& parsed = *bible.value;
    if (parsed.verses.empty()) {
        return import_failed(no_verses());
    }
    const auto id = bible_repo_->import_bible(parsed.name, parsed.copyright, parsed.verses);
    refresh_bibles();
    return {{QStringLiteral("id"), static_cast<qint64>(id)},
            {QStringLiteral("name"), QString::fromStdString(parsed.name)},
            {QStringLiteral("verseCount"), static_cast<int>(parsed.verses.size())}};
} catch (const std::exception& ex) {
    return import_failed(app::report_entry_error("importBible", ex));
}

std::optional<model::BiblePassage> BibleLibraryController::bible_passage(qint64 bible_id,
                                                                        const QString& book_name,
                                                                        int chapter,
                                                                        int verse_start,
                                                                        int verse_end) const
{
    if (!bible_repo_ || bible_id < 0) {
        return std::nullopt;
    }
    return bible_repo_->passage(bible_id, book_name.toStdString(), chapter, verse_start,
                                verse_end);
}

} // namespace seventhslide::app
