#pragma once

// A signage program's schedule, as the operator works it beside its rows:
// how each entry plays, and Run schedule.
//
// The schedule is the program show's rundown (RundownController over
// SignageEntryRows): entries are added from the library tabs, reordered,
// removed and their copies edited there, and clicked through by hand as a
// service's rows are, whatever their speeds and times say. This holds the
// rest:
// - each entry's settings: its stack, its speed and when it starts and ends,
//   refused as typed when they cannot be (``signage/schedule.hpp``);
// - what the schedule says of each entry (``entries``): its speed and times
//   as people read them, an entry that can never play because one before it
//   holds its stack forever, one whose stack is gone (it plays on its
//   content's), and, while the schedule runs, what is playing, an entry
//   passed over because its files are not here, and one that failed;
// - **Run schedule**: the show plays exactly as a signage machine would at
//   this moment (SchedulePlayer), until it is switched off. Times are read
//   in the program's time zone (signage_time.hpp); a zone this computer does
//   not know refuses it. A live source plays with this computer's own
//   sources. The plan is carried out when a change is due, when a stack
//   steps, when a video or sound ends, when a page or a source changes (what
//   its show tells it: ``stepped``, ``playing_changed``), when files arrive,
//   and when the schedule is edited (``edited``), which alone reads the
//   schedule again;
// - the Freeform editor over an entry's copy (IFreeformDocumentStore): the
//   files brought into it are the entry's own (freeform/own_media.hpp).
//
// A program's ShowConsole makes it, holds it (`show.schedule`) and tells it
// what happens in the show.
//
// Seam: Qt Core + Qt Sql through db/. Call on the GUI thread.

#include "freeform_document_store.hpp"
#include "schedule_player.hpp"
#include "signage_entry_rows.hpp"

#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/signage/runner.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QTimeZone>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::app {

class FreeformLibraryController;
class OpenLibrary;
class RundownController;
class ThemeController;

class ScheduleController : public QObject, public IFreeformDocumentStore {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("A program's show has its schedule: show.schedule")

    /// What the schedule says of each entry, by its row's item id (as a
    /// string): ``{pace, speedMs, startsAt, endsAt, speedText, timesText,
    /// neverReached, stackGone, problem}``. ``pace`` is ``steps``, ``hold``
    /// or ``media`` (``signage::Pace``); ``problem`` is empty, or why the
    /// entry did not play, or stopped.
    Q_PROPERTY(QVariantMap entries READ entries NOTIFY entriesChanged)
    /// Run schedule is on.
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    /// The program's time zone (an IANA name), which its times are in, as the
    /// program keeps it.
    Q_PROPERTY(QString timeZone READ timeZone NOTIFY entriesChanged)

public:
    /// What of its show the schedule works.
    struct Show {
        session::Session& session;
        /// What times the show's steps (its AdvanceTimer).
        signage::IStepTimer& timer;
        RundownController& rundown;
        ThemeController& themes;
        /// What stack ``stack_id`` plays is in trouble
        /// (ShowEngine::program_in_trouble).
        std::function<bool(std::string_view stack_id)> in_trouble;
    };

    /// What the schedule borrows of the library.
    struct Sources {
        OpenLibrary& library;
        /// Makes an entry's Freeform document name only its own files.
        FreeformLibraryController& freeform;
        SignageEntryRows::LibraryOutputs library_outputs;
        SignageEntryRows::FileFades file_fades;
        /// Every file of font ``family`` is here.
        std::function<bool(const std::string& family)> font_here;
    };

    /// The schedule of program ``program_id``, played by ``show``, whose
    /// parts outlive it.
    ScheduleController(Show show, std::int64_t program_id, Sources sources, QObject* parent = nullptr);
    ~ScheduleController() override;

    ScheduleController(const ScheduleController&) = delete;
    ScheduleController& operator=(const ScheduleController&) = delete;
    ScheduleController(ScheduleController&&) = delete;
    ScheduleController& operator=(ScheduleController&&) = delete;

    [[nodiscard]] std::int64_t program_id() const noexcept { return program_id_; }
    [[nodiscard]] ThemeController* themes() const noexcept { return &show_.themes; }
    [[nodiscard]] QVariantMap entries() const { return entries_; }
    [[nodiscard]] bool running() const noexcept { return player_.playing(); }
    [[nodiscard]] QString timeZone() const;

    /// Open the schedule as the show's rundown.
    void open();
    /// The program changed in the library (from another computer, or its
    /// settings): its name, time zone, stacks and entries are read again.
    void program_changed();
    /// Files arrived or went: an entry that names them may be ready now, or
    /// no longer.
    void files_changed();

    // --- what its show tells it ---
    /// The show's stacks took ``steps``: a turn may have ended.
    void stepped(const std::vector<session::StackAdvance>& steps);
    /// A video or sound ended, or a page or a source began or stopped
    /// showing: a turn may have ended, or be in trouble.
    void playing_changed();
    /// An entry was added, moved, removed or edited, or the show's stacks
    /// set: the schedule is read again.
    void edited();

    /// Entry ``entry_id``'s settings: ``{itemType, pace, stackId, speedMs,
    /// startsAt, endsAt, title}``, its times as stored; empty for none.
    Q_INVOKABLE [[nodiscard]] QVariantMap entry(qint64 entry_id) const;
    /// The date it is now in the program's time zone, ``yyyy-MM-dd``.
    Q_INVOKABLE [[nodiscard]] QString today() const;
    /// Keep entry ``entry_id``'s stack (one of the program's), speed
    /// (milliseconds) and times (as stored: ``yyyy-MM-ddTHH:mm:ss``, empty for
    /// Now and Forever). Empty when kept; else why not, and nothing is.
    Q_INVOKABLE QString setEntry(qint64 entry_id,
                                 const QString& stack_id,
                                 qint64 speed_ms,
                                 const QString& starts_at,
                                 const QString& ends_at);
    /// Why ``speed_ms`` cannot be an entry of ``item_type``'s; empty when it
    /// can.
    Q_INVOKABLE [[nodiscard]] QString speedRefusal(const QString& item_type, qint64 speed_ms) const;
    /// Why these cannot be an entry's times; empty when they can.
    Q_INVOKABLE [[nodiscard]] QString timesRefusal(const QString& starts_at,
                                                   const QString& ends_at) const;
    /// Switch Run schedule on or off. Off, what it played clears. Empty when
    /// done; else why not.
    Q_INVOKABLE QString setRunning(bool on);

    // --- IFreeformDocumentStore: an entry's Freeform copy ---
    [[nodiscard]] std::optional<freeform::Document> load_freeform_document(std::int64_t id) override;
    /// Kept in the entry's copy, every file it names the entry's own; what
    /// plays it shows it in place.
    [[nodiscard]] QString commit_freeform_document(std::int64_t id,
                                                   const freeform::Document& doc) override;
    /// The entry's uid.
    [[nodiscard]] std::string freeform_media_owner(std::int64_t id) override;
    void freeform_document_closed(std::int64_t id) override;

signals:
    void entriesChanged();
    void runningChanged();
    /// What is live changed, and with it the stacks' auto-advance: the show
    /// follows it (ShowConsole::after_mutation).
    void liveChanged(bool rebuildModels);
    void errorOccurred(const QString& message);

private:
    /// The program as the library has it, and its entries.
    [[nodiscard]] std::optional<model::SignageProgram> program() const;
    [[nodiscard]] std::vector<model::SignageEntry> list_entries() const;
    /// Entry ``id`` of this program; none for no such entry here.
    [[nodiscard]] std::optional<model::SignageEntry> find_entry(std::int64_t id) const;
    /// Read the schedule again: the Runner's timings, which entries are
    /// ready, and what it says of each; while running, play them.
    void follow();
    /// ``follow``, once, after what asks for it has finished.
    void follow_soon();
    /// Why the schedule's times cannot be read here; empty when they can.
    [[nodiscard]] QString zone_refusal() const;
    /// Why ``starts_at`` and ``ends_at`` cannot be an entry's times; empty
    /// when they can.
    [[nodiscard]] QString times_refusal(const std::string& starts_at, const std::string& ends_at) const;
    /// Whether every file and font ``entry`` needs is here.
    [[nodiscard]] bool ready(const model::SignageEntry& entry) const;
    /// The entries kept that are ready.
    [[nodiscard]] std::set<std::int64_t> ready_entries() const;
    /// Work out ``entries`` again, telling only if it changed.
    void refresh_entries();

    Show show_;
    std::int64_t program_id_;
    Sources sources_;
    /// The program's time zone, as kept and as this computer reads it.
    QString zone_name_;
    QTimeZone zone_;
    SchedulePlayer player_;
    std::vector<model::SignageEntry> kept_;
    std::set<std::int64_t> ready_;
    bool follow_queued_ = false;
    QVariantMap entries_;
    /// The time zone ``entriesChanged`` last told of.
    QString announced_zone_;
};

}  // namespace seventhslide::app
