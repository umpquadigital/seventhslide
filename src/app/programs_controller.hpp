#pragma once

// The open library's signage programs, as Configure Programs lists and edits
// them: New, Duplicate, Delete, and Program Settings (the name, the time
// zone, and whether its changes are sent by themselves). Programs are made and edited on any computer of the library, and
// sync as services do; a viewer's library lists them and changes none.
//
// Opening a program is not this controller's: it says what it does to a
// program, and SessionFacade, which opens one as a show, follows
// (``deleting``). SessionFacade owns one and exposes it as
// `session.programs`.
//
// Seam: Qt Core + Qt Sql through db/. Call on the GUI thread.

#include "file_importer.hpp"
#include "open_library.hpp"

#include <seventhslide/signage/program.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <string>

namespace seventhslide::app {

class ProgramsController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The open library has its programs: session.programs")

    /// ``[{id, name, timeZone, autoSend, createdAt, itemCount}]`` in the
    /// order they were made: ``itemCount`` the entries of its schedule.
    Q_PROPERTY(QVariantList all READ programs NOTIFY programsChanged)
    /// Programs can be made and changed here: a library is open and this
    /// computer may write it.
    Q_PROPERTY(bool editable READ editable NOTIFY editableChanged)
    /// Every time zone a program's times may be in (IANA names), sorted.
    Q_PROPERTY(QStringList timeZones READ timeZones CONSTANT)

public:
    explicit ProgramsController(OpenLibrary& library, QObject* parent = nullptr);

    /// Whether a file under the media folder is on its way from another
    /// computer: a duplicate waits for its themes' backgrounds.
    void set_still_coming(signage::StillComing still_coming);

    [[nodiscard]] QVariantList programs() const { return programs_; }
    [[nodiscard]] bool editable() const;
    [[nodiscard]] QStringList timeZones() const;

    /// Read the list again: a library opened or closed, programs arrived by
    /// sync, or the list shows again (a schedule's items changed while a
    /// program was worked). Notifies only what changed.
    Q_INVOKABLE void refresh();
    /// The library is closing: copies under way for it stop.
    void library_closing();

    /// A new program named ``name`` (trimmed; "Program" when empty), in this
    /// computer's time zone. ``{id}``, or ``{error}``.
    Q_INVOKABLE QVariantMap createProgram(const QString& name);
    /// A copy of program ``id``, named after it (``signage::duplicate_program``).
    /// ``{id}``, or ``{error}``.
    Q_INVOKABLE QVariantMap duplicateProgram(qint64 id);
    /// Delete program ``id``, its outputs, schedule and theme files. Empty
    /// when it went; else why not.
    Q_INVOKABLE QString deleteProgram(qint64 id);
    /// Program ``id`` as ``all`` lists it; empty for no such program.
    Q_INVOKABLE [[nodiscard]] QVariantMap program(qint64 id) const;
    /// Empty when kept; else why not. A name is trimmed, and none is refused.
    Q_INVOKABLE QString renameProgram(qint64 id, const QString& name);
    /// ``zone`` is one of ``timeZones``. Empty when kept; else why not.
    Q_INVOKABLE QString setTimeZone(qint64 id, const QString& zone);
    /// Send the program's changes to the machines that play it by themselves,
    /// or no longer (``link::AutoSender``). Empty when kept; else why not.
    Q_INVOKABLE QString setAutoSend(qint64 id, bool on);

signals:
    void programsChanged();
    void editableChanged();
    void errorOccurred(const QString& message);
    /// Program ``id`` is about to be deleted: whatever has it open lets it go.
    void deleting(qint64 id);
    /// Program ``uid``, whose changes were sent by themselves if ``auto_send``,
    /// was deleted here.
    void deleted(const QString& uid, bool auto_send);
    /// Program ``id``'s settings or outputs were changed here: whatever has
    /// it open reads them again.
    void programEdited(qint64 id);

private:
    /// Why nothing can be changed here now; empty when it can.
    [[nodiscard]] QString why_not_change() const;
    /// Give each duplicated theme its own copy of a background the
    /// filesystem would not link, off the GUI thread.
    void copy_backgrounds(std::int64_t program_id, std::vector<signage::ThemeFileCopy> copies);
    /// Program ``program_id``'s theme ``copy`` names now owns ``batch``'s
    /// file, if the slot still holds what it did.
    void own_background(std::int64_t program_id, const signage::ThemeFileCopy& copy,
                        const ImportBatch& batch);

    OpenLibrary& library_;
    signage::StillComing still_coming_;
    FileImporter copier_;
    QVariantList programs_;
    bool notified_editable_ = false;
};

}  // namespace seventhslide::app
