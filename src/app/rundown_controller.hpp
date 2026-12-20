#pragma once

// A show's rundown: the rows it plays through, and every edit of them.
//
// Its rows are kept where IRundownRows keeps them, and its session plays
// them: each edit is kept there and the session reads the rows again. What
// is live stays live through an edit; only an edited row that is live is
// shown again in place. What holds the rows names the rundown and sets its
// theme picks and audio fades (IRundownRows::header). It has two forms:
// - the service open in the library show (ServiceRows): opening, closing and
//   following a service are that form's;
// - a signage program's schedule (SignageEntryRows), open as long as its
//   show is. Its rows are entries: no dividers and no Also play, and how
//   each plays (its stack aside) is ScheduleController's.
//
// Each row carries a copy of what it plays, made by the library tab that
// holds it: a song (LibraryController), a Bible passage
// (BibleLibraryController), a picture, video, sound or image folder
// (MediaController), a Freeform item
// (FreeformLibraryController), a web page (WebLibraryController) or a live
// source (LiveLibraryController). The rundown adds the row; the tab only
// makes its data. Each change announces liveChanged, and the application
// reloads what follows the rundown and repaints.
//
// Each show's ShowConsole owns one, and exposes it as `show.rundown`.

#include "rundown_rows.hpp"
#include "service_item_model.hpp"

#include <seventhslide/session/session.hpp>

#include <nlohmann/json.hpp>

#include <QtQml/qqmlregistration.h>
#include <QJSValue>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

class BibleLibraryController;
class FreeformLibraryController;
class LibraryController;
class LiveLibraryController;
class MediaController;
class WebLibraryController;

class RundownController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// The rows, as the service panel lists them.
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
    /// The rundown ``session`` plays, of ``library``'s services, its rows
    /// made by the library tabs.
    RundownController(session::Session& session,
                      const LibraryController& library,
                      const BibleLibraryController& bibles,
                      const MediaController& media,
                      const FreeformLibraryController& freeform,
                      const WebLibraryController& web,
                      const LiveLibraryController& live,
                      QObject* parent = nullptr);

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
    /// What holds the open rundown changed (its name, theme picks or audio
    /// fades): what shows them follows.
    void follow_header();
    /// Service ``service_id`` was deleted: when it is the one open, it closes.
    void service_deleted(std::int64_t service_id);
    /// The library is closing: no service is open, and the stacks are
    /// cleared. What follows is the closing's to announce.
    void clear();
    /// Make ``rows`` the rundown open, named ``id`` in the session (a
    /// service's id, or a program's for its schedule; none, and no rows:
    /// close it), with the name, theme picks and audio fades its header
    /// gives. ``openService`` opens a service's own rows.
    void open_rundown(std::optional<std::int64_t> id, std::unique_ptr<IRundownRows> rows);
    /// Read the rows again after a change to what they show. Nothing goes
    /// live and live stacks stay where they are; ``edited_item_id``, if it is
    /// live, is shown again in place. False when no rundown is open.
    bool reload(std::optional<std::int64_t> edited_item_id = std::nullopt);

    // --- adding rows ---
    // ``at_index`` < 0 adds at the end; >= 0 inserts at that place. Each
    // returns false when no rundown is open or the item is gone.

    /// Call ``add``, which calls the adds below, and keep the rows they make
    /// as one change, in order from ``at_index`` (their own are ignored).
    /// True when any row was added. If the rundown refuses one, each add goes
    /// in by itself and each refusal is said.
    Q_INVOKABLE bool addTogether(const QJSValue& add, int at_index = -1);
    Q_INVOKABLE bool addSong(qint64 song_id, int at_index = -1);
    /// A passage of the Bible browse selection, its verses copied in.
    Q_INVOKABLE bool addBible(int verse_start, int verse_end, int at_index = -1);
    /// The same from explicit coordinates, apart from the browse selection
    /// (the web remote's).
    bool add_bible_ref(qint64 bible_id,
                       const QString& book_name,
                       int chapter,
                       int verse_start,
                       int verse_end,
                       int at_index = -1);
    /// A labelled section divider. Empty title -> "Section". ``section`` is
    /// how its section plays (``divider``'s ``advanceMs`` and ``loop``);
    /// what it leaves out is the default.
    Q_INVOKABLE bool addDivider(const QString& title = QString(),
                                int at_index = -1,
                                const QVariantMap& section = {});
    Q_INVOKABLE bool addImage(const QString& filename, int at_index = -1);
    Q_INVOKABLE bool addImageFolder(qint64 folder_id, int at_index = -1);
    Q_INVOKABLE bool addVideo(const QString& filename, int at_index = -1);
    /// A row for each file of the folder.
    Q_INVOKABLE bool addVideoFolder(qint64 folder_id, int at_index = -1);
    Q_INVOKABLE bool addAudio(const QString& filename, int at_index = -1);
    /// A row for each file of the folder.
    Q_INVOKABLE bool addAudioFolder(qint64 folder_id, int at_index = -1);
    Q_INVOKABLE bool addFreeform(qint64 freeform_id, int at_index = -1);
    /// A row for each item directly in the folder.
    Q_INVOKABLE bool addFreeformFolder(qint64 folder_id, int at_index = -1);
    Q_INVOKABLE bool addWebPage(qint64 page_id, int at_index = -1);
    /// A row for each page of the folder, in order.
    Q_INVOKABLE bool addWebFolder(qint64 folder_id, int at_index = -1);
    /// Live source ``name`` of ``kind``; a stream's ``name`` is its address.
    Q_INVOKABLE bool addLiveSource(const QString& kind, const QString& name, int at_index = -1);

    // --- editing rows ---
    /// Divider ``item_id``: its ``title``, and its section's ``advanceMs``
    /// and ``loop``. For an id that is no divider of the open service (-1), a
    /// new divider's section, with no ``title``.
    Q_INVOKABLE [[nodiscard]] QVariantMap divider(qint64 item_id) const;
    /// Set divider ``item_id``'s title and its section, as ``divider`` gives
    /// them; what ``section`` leaves out is kept. Empty return = ok.
    Q_INVOKABLE QString setDivider(qint64 item_id, const QString& title, const QVariantMap& section);
    /// Take row ``item_id`` out: the web remote's. A view takes rows out
    /// with removeItems.
    bool remove_item(qint64 item_id);
    /// Take these rows out, all or none. Empty return = ok.
    Q_INVOKABLE QString removeItems(const QVariantList& item_ids);
    /// Move the row at ``from_index`` to ``to_index`` (absolute, for drag-drop).
    Q_INVOKABLE bool moveItemTo(int from_index, int to_index);
    /// Full reorder by durable item ids (must list every row).
    Q_INVOKABLE bool reorderItems(const QVariantList& ordered_item_ids);
    /// Song row ``item_id``'s copy for the song editor, with ``themeMap``
    /// (``{outputId: {text?, bg?}}``). Empty when the row is gone or no song.
    Q_INVOKABLE QVariantMap songItem(qint64 item_id);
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
    /// Pin row ``item_id`` to stack ``stack_id`` (empty: its type's). Empty
    /// return = ok. The web remote's; a view pins rows with setItemsStack.
    QString set_item_stack(qint64 item_id, const QString& stack_id);
    /// Pin these rows to stack ``stack_id`` (empty: their type's), all or
    /// none. Empty return = ok.
    Q_INVOKABLE QString setItemsStack(const QVariantList& item_ids, const QString& stack_id);
    /// Replace row ``item_id``'s Also-play list. An empty list clears it. The
    /// web remote's; the console links rows with linkItems.
    QString set_item_also_play(qint64 item_id, const QVariantList& companion_ids);
    /// Make these rows play together. A row that is already linked brings its
    /// whole set along, so the result is one set. Empty return = ok.
    Q_INVOKABLE QString linkItems(const QVariantList& item_ids);
    /// Take this one row out of its Also-play set, whichever row holds the
    /// link. A set left with a single row is dissolved. Empty return = ok.
    Q_INVOKABLE QString unlinkItem(qint64 item_id);

signals:
    void nameChanged();
    /// A rundown opened or closed: a service, or a schedule.
    void serviceOpened();
    /// The rundown or what is live around it changed: the application
    /// reloads what follows it and repaints. ``rebuildModels`` is false for
    /// a change that only moved a value inside a row.
    void liveChanged(bool rebuildModels);
    /// An entry point failed and has no return value to carry the reason:
    /// the shell shows ``message`` to the operator (see entry_error.hpp).
    void errorOccurred(const QString& message);

private:
    /// Why the rundown open takes no Also play; empty when it does.
    [[nodiscard]] QString why_no_also_play() const;
    /// Add one row of ``item_type``, ``data`` as the type keeps it.
    [[nodiscard]] bool append_item(std::string_view item_type,
                                   nlohmann::json data,
                                   int at_index);
    /// Add a row of ``item_type`` for each of ``items``, all or none.
    [[nodiscard]] bool append_items(std::string_view item_type,
                                    std::vector<nlohmann::json> items,
                                    int at_index);
    /// Add ``rows``, all or none, and read the rows again once; or hold them,
    /// while ``addTogether`` runs.
    [[nodiscard]] bool append_rows(std::vector<RundownRow> rows, int at_index);
    /// Keep ``rows``, all or none. False, the refusal said, when one is refused.
    [[nodiscard]] bool keep_rows(const std::vector<RundownRow>& rows, int at_index);
    /// Keep what ``addTogether`` held, and read the rows again once.
    [[nodiscard]] bool keep_held(const std::vector<std::vector<RundownRow>>& held, int at_index);
    /// Keep each row's new data and patch it in the session.
    QString persist_item_data(std::vector<std::pair<std::int64_t, nlohmann::json>> changed);
    /// Keep each row's new Also-play list, all or none.
    QString write_also_play_lists(
        const std::vector<std::pair<std::int64_t, std::vector<std::int64_t>>>& lists);
    void set_name(QString name);

    session::Session& session_;
    const LibraryController& library_;
    const BibleLibraryController& bibles_;
    const MediaController& media_;
    const FreeformLibraryController& freeform_;
    const WebLibraryController& web_;
    const LiveLibraryController& live_;
    ServiceItemModel items_;
    /// Where the open rundown's rows are kept; null when none is open.
    std::unique_ptr<IRundownRows> rows_;
    /// While ``addTogether`` runs, the rows of each add so far.
    std::optional<std::vector<std::vector<RundownRow>>> held_;
    QString name_;
    /// The rundown open is a schedule (RundownHeader::schedule).
    bool schedule_ = false;
    /// The open rundown's theme picks and audio fades as the session has
    /// them, as its header gave them: ``follow_header`` passes on only a
    /// change.
    nlohmann::json applied_theme_map_ = nlohmann::json::object();
    nlohmann::json applied_audio_fades_ = nlohmann::json::object();
};

}  // namespace seventhslide::app
