#pragma once

// A show's rundown: the rows it plays through, and every edit of them.
//
// IRundownRows keeps the rows, and the show's session plays them. What is live
// stays live through an edit; at most the edited row is shown again, in place.

#include "library_tabs.hpp"
#include "rundown_rows.hpp"
#include "service_item_model.hpp"

#include <seventhslide/model/action.hpp>
#include <seventhslide/session/session.hpp>

#include <nlohmann/json.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace seventhslide::app {

struct SentWords;

class RundownController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    Q_PROPERTY(seventhslide::app::ServiceItemModel* items READ items CONSTANT)
    /// The open rundown's name; empty when none is open.
    Q_PROPERTY(QString name READ name NOTIFY nameChanged)
    /// A rundown is open: rows can be added.
    Q_PROPERTY(bool open READ is_open NOTIFY serviceOpened)
    /// The rundown open is a signage program's schedule.
    Q_PROPERTY(bool schedule READ schedule NOTIFY serviceOpened)
    /// The open service's id; -1 when none is open, as in a schedule.
    Q_PROPERTY(qint64 serviceId READ serviceId NOTIFY serviceOpened)

public:
    RundownController(session::Session& session, LibraryTabs tabs, QObject* parent = nullptr);

    [[nodiscard]] ServiceItemModel* items() noexcept { return &items_; }
    [[nodiscard]] QString name() const { return name_; }
    [[nodiscard]] bool is_open() const noexcept { return rows_ != nullptr; }
    [[nodiscard]] bool schedule() const noexcept { return schedule_; }
    /// The service open; none when none is, or the rundown is a schedule.
    [[nodiscard]] std::optional<std::int64_t> service_id() const noexcept
    {
        return schedule_ ? std::nullopt : session_.service_id();
    }
    [[nodiscard]] qint64 serviceId() const noexcept { return service_id().value_or(-1); }

    // --- the service open ---
    Q_INVOKABLE bool openService(qint64 service_id);
    /// Close the open service: no service open, so no rundown, and every
    /// stack cleared, as opening another service clears them. The service
    /// stays in the library. Empty = ok.
    Q_INVOKABLE QString closeService();
    /// Service ``service_id`` changed in the library (its name, theme picks
    /// or audio fades): when it is the one open, what shows them follows.
    void service_changed(std::int64_t service_id);
    /// A sync may have changed the open service, now ``service_id`` (one taken
    /// out and brought back has another id): its rows, name, theme picks and
    /// audio fades are read again. What is live, or cued, stays as it was sent.
    void service_synced(std::int64_t service_id);
    /// What holds the open rundown changed (its name, theme picks or audio
    /// fades): what shows them follows.
    void follow_header();
    /// Service ``service_id`` was deleted: when it is the one open, it closes.
    void service_deleted(std::int64_t service_id);
    /// No rundown is open, and the stacks are cleared. ``liveChanged`` is the
    /// caller's to announce.
    void clear();
    /// Make ``rows`` the rundown open, named ``id`` in the session (a
    /// service's id, or a program's for its schedule), with the name, theme
    /// picks and audio fades its header gives. ``openService`` opens a
    /// service's own rows.
    void open_rundown(std::int64_t id, std::unique_ptr<IRundownRows> rows);
    /// Read the rows again after a change to what they show. Nothing goes
    /// live and live stacks stay where they are; ``edited_item_id``, if it is
    /// live, is shown again in place. False when no rundown is open.
    bool reload(std::optional<std::int64_t> edited_item_id = std::nullopt);

    // --- adding rows ---
    // ``at_index`` < 0 adds at the end; >= 0 inserts at that place.

    /// The ids of the rows the last add below to return true added, in order.
    [[nodiscard]] const std::vector<std::int64_t>& added() const noexcept { return added_; }

    /// Add what a library add or drop names (``kind`` and what that kind
    /// reads, or a ``batch`` of ``items``), as one change in order from
    /// ``at_index``. True when any row was added. If the rundown refuses one
    /// item, each goes in by itself and each refusal is said. A ``bible``
    /// payload may name its ``bibleId``, ``book`` and ``chapter``; each it
    /// leaves out is what the Bibles tab has picked.
    Q_INVOKABLE bool addPayload(const QVariantMap& payload, int at_index = -1);
    /// A labelled section divider. Empty title -> "Section". ``section`` is
    /// how its section plays (``divider``'s ``advanceMs``, ``loop`` and
    /// ``playNext``); what it leaves out is the default. False when no
    /// rundown is open.
    Q_INVOKABLE bool addDivider(const QString& title = QString(),
                                int at_index = -1,
                                const QVariantMap& section = {});

    // --- editing rows ---
    /// Divider ``item_id``: its ``title``, and its section's ``advanceMs``,
    /// ``loop`` and ``playNext``. For an id that is no divider of the open
    /// service (-1), a new divider's section, with no ``title``.
    Q_INVOKABLE [[nodiscard]] QVariantMap divider(qint64 item_id) const;
    /// Set divider ``item_id``'s title and its section, as ``divider`` gives
    /// them; what ``section`` leaves out is kept. Empty return = ok.
    Q_INVOKABLE QString setDivider(qint64 item_id, const QString& title, const QVariantMap& section);
    /// Take these rows out, all or none. Empty return = ok.
    Q_INVOKABLE QString removeItems(const QVariantList& item_ids);
    /// Move the row at ``from_index`` to ``to_index`` (absolute, for drag-drop).
    Q_INVOKABLE bool moveItemTo(int from_index, int to_index);
    /// Full reorder by durable item ids (must list every row).
    Q_INVOKABLE bool reorderItems(const QVariantList& ordered_item_ids);
    /// Song row ``item_id``'s copy for the song editor, with ``themeMap``
    /// (as theme::SongThemeMap stores it) and the row's ``uid``. Empty when
    /// the row is gone or no song.
    Q_INVOKABLE QVariantMap songItem(qint64 item_id);
    /// The id now of the row of uid ``uid``; 0, which no row has, when it is
    /// gone.
    Q_INVOKABLE qint64 itemIdFor(const QString& uid);
    /// Keep title, lyrics and verse order on song row ``item_id``'s copy
    /// (never the library's song). A valid ``theme_map`` (``{}`` included)
    /// replaces its theme picks; an invalid one leaves them. A valid
    /// ``play`` (``{transpose?, capo?, playSpelling?}``) sets how this row
    /// plays it; an invalid one leaves that. Empty = ok.
    Q_INVOKABLE QString updateSongItem(qint64 item_id,
                                       const QString& title,
                                       const QString& lyrics,
                                       const QString& verse_order,
                                       const QVariant& theme_map = QVariant(),
                                       const QVariant& play = QVariant());
    /// As ``updateSongItem``, with the words that were sent alone.
    QString update_song_item(std::int64_t item_id,
                             const SentWords& sent,
                             const QVariant& theme_map,
                             const QVariant& play);
    /// Audio row ``item_id``'s copy for the audio file dialog: the
    /// ``filename`` it plays, its title's ``stem`` and ``extension``, the
    /// ``fades`` it sets (``{key: ms}``) and the row's ``uid``. Empty when
    /// the row is gone or is not audio.
    Q_INVOKABLE QVariantMap audioItem(qint64 item_id);
    /// Name audio row ``item_id`` ``stem`` (its extension is kept) and give it
    /// ``fades`` in place of its own. The library's file is not changed.
    /// Empty = ok.
    Q_INVOKABLE QString setAudioItem(qint64 item_id, const QString& stem, const QVariantMap& fades);
    /// Pin these rows to stack ``stack_id`` (empty: their type's), all or
    /// none. Empty return = ok.
    Q_INVOKABLE QString setItemsStack(const QVariantList& item_ids, const QString& stack_id);
    /// Row ``item_id``'s ``actions`` (``[{type, kind, target, headerOnly}]``),
    /// whether it is a ``section``, whose alone can be ``headerOnly``, and what
    /// they can name. Empty when there is no such row. By type, the kinds and what
    /// the target is an ``id`` of:
    /// - "item": "play"; ``rows`` (``[{id, number, title, itemType}]``)
    /// - "stack": "clear", "blank", "unblank", "freeze", "unfreeze"; ``stacks``
    ///   (``[{id, name, icon, own}]``), but one that is the row's ``own`` cannot
    ///   be cleared or frozen
    /// - "output": the same but "clear", and ``model::k_output_works``;
    ///   ``outputs`` (``[{id, name, icon}]``). One of those has ``shown`` too: the
    ///   id of any of ``stacks``, or a content type
    /// - "all", every output: as "output"; no target
    /// - "timer": ``model::k_timer_works``; ``timers`` (``[{id, name, ofService}]``)
    /// - "message": "send", the target its text, and "clear"
    /// - "media": ``model::k_media_works`` and "skip_forward" and "skip_back" for
    ///   a skip; ``stacks``, but the row's ``own``. One that goes to a time or
    ///   skips has its ``seconds`` too, 0 or more
    /// - "mixer": "level", with its ``gainDb`` too, "mute" and "unmute";
    ///   ``strips`` (``[{id, name, icon, ofOutput}]``), the stacks' and then the
    ///   outputs': ids start ``stack:`` or ``output:``, as a stack and an output
    ///   can share one
    Q_INVOKABLE [[nodiscard]] QVariantMap itemActions(qint64 item_id) const;
    /// Give row ``item_id`` ``actions``, as ``itemActions`` lists them.
    /// Empty return = ok.
    Q_INVOKABLE QString setItemActions(qint64 item_id, const QVariantList& actions);
    QString set_item_actions(std::int64_t item_id, const std::vector<model::Action>& actions);
    /// ``text`` as seconds, a time in a video or audio: "90", "1:30" or
    /// "1:15:00". -1 for anything else.
    Q_INVOKABLE [[nodiscard]] int parseMediaTime(const QString& text) const;
    /// ``seconds`` as that reads: "1:30".
    Q_INVOKABLE [[nodiscard]] QString mediaTimeText(int seconds) const;

signals:
    void nameChanged();
    /// A rundown opened or closed (a service, or a schedule), or the service
    /// open has another id (``service_synced``).
    void serviceOpened();
    /// The rundown or what is live around it changed: the application
    /// reloads what follows it and repaints (ShowConsole::after_mutation).
    void liveChanged(bool rebuildModels);
    /// See entry_error.hpp.
    void errorOccurred(const QString& message);

private:
    /// The rows of each item ``payload`` names, in order, an item's rows
    /// together. An item that cannot be read is said and left out.
    void payload_rows(const QVariantMap& payload, std::vector<std::vector<RundownRow>>& adds);
    /// Keep ``rows``, all or none. False, the refusal said, when one is refused.
    [[nodiscard]] bool keep_rows(const std::vector<RundownRow>& rows, int at_index);
    /// Keep ``adds``' rows as one change, and read the rows again once. If
    /// that is refused, each add is kept by itself and its refusal said.
    [[nodiscard]] bool keep_together(const std::vector<std::vector<RundownRow>>& adds,
                                     int at_index);
    /// Keep each row's new data, the end of ``change``, in which it was read.
    void keep_data(std::optional<db::Transaction>& change,
                   const std::vector<std::pair<std::int64_t, nlohmann::json>>& rows);
    /// ``keep_data``, and patch it in the session.
    QString persist_item_data(std::optional<db::Transaction>& change,
                              std::vector<std::pair<std::int64_t, nlohmann::json>> changed);
    void set_name(QString name);

    session::Session& session_;
    LibraryTabs tabs_;
    ServiceItemModel items_;
    /// Where the open rundown's rows are kept; null when none is open.
    std::unique_ptr<IRundownRows> rows_;
    /// The rows of the add under way, or of the last one.
    std::vector<std::int64_t> added_;
    QString name_;
    /// The rundown open is a schedule (RundownHeader::schedule).
    bool schedule_ = false;
};

}  // namespace seventhslide::app
