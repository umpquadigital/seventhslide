#include "programs_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/theme/theme_kind.hpp>
#include <seventhslide/theme/theme_library.hpp>
#include <seventhslide/util/strings.hpp>

#include <QCoreApplication>
#include <QTimeZone>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

namespace seventhslide::app {
namespace {

[[nodiscard]] QVariantMap row_map(const db::SignageProgramRow& row)
{
    return {{QStringLiteral("id"), QVariant::fromValue<qint64>(row.id)},
            {QStringLiteral("name"), QString::fromStdString(row.name)},
            {QStringLiteral("timeZone"), QString::fromStdString(row.time_zone)},
            {QStringLiteral("autoSend"), row.auto_send},
            {QStringLiteral("createdAt"), QString::fromStdString(row.created_at)},
            {QStringLiteral("itemCount"), QVariant::fromValue<qint64>(row.entries)}};
}

/// ``name`` as a program is called: trimmed, and never empty.
[[nodiscard]] std::string program_name(const QString& name)
{
    auto out = util::trim(name.toStdString());
    return out.empty() ? QCoreApplication::translate("ProgramsController", "Program").toStdString() : out;
}

}  // namespace

ProgramsController::ProgramsController(OpenLibrary& library, QObject* parent)
    : QObject(parent)
    , library_(library)
    , copier_([] {}, this)
{
}

void ProgramsController::set_still_coming(signage::StillComing still_coming)
{
    still_coming_ = std::move(still_coming);
}

bool ProgramsController::editable() const
{
    return why_not_change().isEmpty();
}

QString ProgramsController::why_not_change() const
{
    if (library_.database() == nullptr) {
        return refusal::no_library();
    }
    if (library_.read_only()) {
        return tr("This library is view only on this computer, so its programs cannot be "
                  "changed here.");
    }
    return {};
}

QStringList ProgramsController::timeZones() const
{
    QStringList out;
    for (const auto& id : QTimeZone::availableTimeZoneIds()) {
        out.push_back(QString::fromUtf8(id));
    }
    out.sort();
    return out;
}

void ProgramsController::refresh()
{
    QVariantList next;
    if (auto* db = library_.database()) {
        try {
            for (const auto& row : db::SignageRepository(*db).list_programs()) {
                next.push_back(row_map(row));
            }
        } catch (const std::exception& ex) {
            // Unread, they are as they were: one missing here would be taken
            // for deleted.
            emit errorOccurred(report_entry_error(__func__, ex));
            next = programs_;
        }
    }
    if (next != programs_) {
        programs_ = std::move(next);
        emit programsChanged();
    }
    if (const bool now = editable(); now != notified_editable_) {
        notified_editable_ = now;
        emit editableChanged();
    }
}

void ProgramsController::library_closing()
{
    copier_.cancel_all();
}

QVariantMap ProgramsController::createProgram(const QString& name)
try {
    if (const auto why = why_not_change(); !why.isEmpty()) {
        return {{QStringLiteral("error"), why}};
    }
    db::SignageRepository repo(*library_.database());
    const auto made = repo.create_program(signage::new_program(
        program_name(name), QString::fromUtf8(QTimeZone::systemTimeZoneId()).toStdString()));
    refresh();
    return {{QStringLiteral("id"), QVariant::fromValue<qint64>(made.id)}};
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
}

QVariantMap ProgramsController::duplicateProgram(qint64 id)
try {
    if (const auto why = why_not_change(); !why.isEmpty()) {
        return {{QStringLiteral("error"), why}};
    }
    db::SignageRepository repo(*library_.database());
    const auto from = repo.get_program(id);
    if (!from) {
        return {{QStringLiteral("error"), refusal::program_gone()}};
    }
    const auto media_dir = library_.media_root();
    auto copy = signage::duplicate_program(
        *from, tr("%1 copy").arg(QString::fromStdString(from->name)).toStdString(), media_dir,
        still_coming_ ? still_coming_ : signage::StillComing([](const std::string&) { return false; }));
    if (!copy.program) {
        return {{QStringLiteral("error"), QString::fromStdString(copy.refusal)}};
    }
    std::optional<model::SignageProgram> stored;
    try {
        stored = repo.create_program(*copy.program);
    } catch (...) {
        // Not stored: none of the files made for it is anyone's.
        signage::delete_theme_files(*copy.program, media_dir);
        throw;
    }
    copy_backgrounds(stored->id, std::move(copy.copies));
    refresh();
    return {{QStringLiteral("id"), QVariant::fromValue<qint64>(stored->id)}};
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
}

QString ProgramsController::deleteProgram(qint64 id)
try {
    if (const auto why = why_not_change(); !why.isEmpty()) {
        return why;
    }
    db::SignageRepository repo(*library_.database());
    const auto program = repo.get_program(id);
    if (!program) {
        return refusal::program_gone();
    }
    emit deleting(id);
    if (!repo.delete_program(id)) {
        return refusal::program_gone();
    }
    // Its themes' files are no one's now.
    signage::delete_theme_files(*program, library_.media_root());
    refresh();
    emit deleted(QString::fromStdString(program->uid), program->auto_send);
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QVariantMap ProgramsController::program(qint64 id) const
{
    for (const auto& row : programs_) {
        if (row.toMap().value(QStringLiteral("id")).toLongLong() == id) {
            return row.toMap();
        }
    }
    return {};
}

QString ProgramsController::renameProgram(qint64 id, const QString& name)
try {
    if (const auto why = why_not_change(); !why.isEmpty()) {
        return why;
    }
    if (program(id).isEmpty()) {
        return refusal::program_gone();
    }
    db::SignageRepository(*library_.database()).rename_program(id, program_name(name));
    refresh();
    emit programEdited(id);
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ProgramsController::setTimeZone(qint64 id, const QString& zone)
try {
    if (const auto why = why_not_change(); !why.isEmpty()) {
        return why;
    }
    if (program(id).isEmpty()) {
        return refusal::program_gone();
    }
    if (!QTimeZone::isTimeZoneIdAvailable(zone.toUtf8())) {
        return tr("“%1” is not a time zone this computer knows.").arg(zone);
    }
    db::SignageRepository(*library_.database()).set_time_zone(id, zone.toStdString());
    refresh();
    emit programEdited(id);
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ProgramsController::setAutoSend(qint64 id, bool on)
try {
    if (const auto why = why_not_change(); !why.isEmpty()) {
        return why;
    }
    if (program(id).isEmpty()) {
        return refusal::program_gone();
    }
    db::SignageRepository(*library_.database()).set_auto_send(id, on);
    refresh();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

void ProgramsController::copy_backgrounds(std::int64_t program_id,
                                          std::vector<signage::ThemeFileCopy> copies)
{
    const auto media_dir = library_.media_root();
    for (auto& copy : copies) {
        ImportBatch batch;
        batch.dir = theme::theme_assets_dir(media_dir);
        ImportFile file;
        file.source = copy.copy.source;
        file.display = copy.copy.source.filename().string();
        batch.files.push_back(std::move(file));
        copier_.start(std::move(batch), [this, program_id, copy = std::move(copy)](ImportBatch done) {
            // A copy that fails leaves the theme on the shared file, as the
            // library's own duplicate does.
            try {
                own_background(program_id, copy, done);
            } catch (const std::exception& ex) {
                emit errorOccurred(report_entry_error("copy_backgrounds", ex));
            }
        });
    }
}

void ProgramsController::own_background(std::int64_t program_id,
                                        const signage::ThemeFileCopy& copy,
                                        const ImportBatch& batch)
{
    const auto& file = batch.files.front();
    std::error_code ec;
    if (!file.error.empty() || library_.database() == nullptr
        || theme::theme_assets_dir(library_.media_root()) != batch.dir) {
        std::filesystem::remove(file.staged, ec);
        return;
    }
    db::SignageRepository repo(*library_.database());
    auto outputs = repo.load_outputs(program_id);
    auto output = std::ranges::find(outputs, copy.output_id, &model::OutputConfig::id);
    model::ThemeEntry* theme = nullptr;
    for (const auto kind : theme::k_theme_kinds) {
        if (output != outputs.end() && theme == nullptr) {
            theme = theme::find_theme(*output, kind, copy.theme_id);
        }
    }
    // Gone, or the slot moved on while the file copied: not needed.
    if (theme == nullptr || theme::theme_asset_url(*theme, copy.copy.slot) != copy.copy.url) {
        std::filesystem::remove(file.staged, ec);
        return;
    }
    const auto filename = theme::new_owned_asset_name(copy.theme_id, copy.copy.slot,
                                                      file.source.extension().string());
    const auto owned = batch.dir / filename;
    std::filesystem::rename(file.staged, owned, ec);
    if (ec) {
        std::filesystem::remove(file.staged, ec);
        return;
    }
    if (!theme::set_owned_theme_asset(*theme, copy.copy.slot, filename).ok) {
        std::filesystem::remove(owned, ec);
        return;
    }
    try {
        repo.save_outputs(program_id, outputs);
    } catch (...) {
        std::filesystem::remove(owned, ec);
        throw;
    }
    emit programEdited(program_id);
}

}  // namespace seventhslide::app
