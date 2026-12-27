#pragma once

// What goes live. QML: ``show.live``.
//
// Putting content on the stacks (playSong, playBible, playImage,
// playImageFolder, playVideo, playAudio, playFreeform, playWebPage,
// playLiveSource, selectServiceItem): each lands in its stack's Preview when
// it has one, or with ``live`` straight on the outputs (the operator's
// Shift+double-click). Each also takes a ``stack_id`` (a row dropped on a
// stack's tab): empty, the content's own stack; one the session does not
// have refuses. The library tabs make what plays; this plays it. Blank and
// freeze of the outputs are here too (a stack's own are StackController's).
// What a well shows of the focused stack, and moving within it, is SideView's
// (``show.program``). The stage message is here too; it shows where a theme or
// a Freeform slide has its token. Each change announces liveChanged; the
// application reloads what follows and repaints. The web remote drives the
// same calls (session_remote_bridge.cpp), inside ShowConsole::run_in_view.

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>

#include <QObject>
#include <QString>

#include <functional>
#include <optional>
#include <string>

namespace seventhslide::app {

class BibleLibraryController;
class FreeformLibraryController;
class LibraryController;
class LiveLibraryController;
class MediaController;
class WebLibraryController;

class LiveController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    /// The stage message up; empty for none.
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)

public:
    LiveController(session::Session& session,
                   const LibraryController& library,
                   const BibleLibraryController& bibles,
                   FreeformLibraryController& freeform_library,
                   const MediaController& media,
                   const WebLibraryController& web_library,
                   const LiveLibraryController& live_library,
                   QObject* parent = nullptr);

    /// Every output not exempt is blank (frozen): what the web remote's
    /// Blank and Freeze show.
    [[nodiscard]] bool global_blank() const { return session_.global_blank(); }
    [[nodiscard]] bool global_freeze() const { return session_.global_freeze(); }
    /// The live rundown row; -1 for none.
    [[nodiscard]] int service_item_index() const noexcept { return session_.service_item_index(); }
    /// What ``st`` is showing, as the remote names a stack.
    [[nodiscard]] QString title_of_stack(const session::StackRuntime& st) const;
    /// Test seam: what the focused stack is showing (under ``run_in_view``,
    /// the view's).
    [[nodiscard]] QString current_title() const
    {
        return title_of_stack(session_.focused_stack().program);
    }

    /// Play a rundown row, from ``line``.
    Q_INVOKABLE bool selectServiceItem(int index,
                                       bool live = false,
                                       const QString& stack_id = QString(),
                                       int line = 0);
    /// Rundown plan: item pin, then type default. Ignores the armed target button.
    Q_INVOKABLE QString resolvePlannedStack(const QString& item_type,
                                            const QString& item_override = QString()) const;

    /// Blank or freeze every output not exempt, or, when every one already
    /// is, lift it from all of them.
    Q_INVOKABLE void toggleGlobalBlank();
    Q_INVOKABLE void toggleGlobalFreeze();
    /// Set them, whatever they are now.
    void set_global_blank(bool on);
    void set_global_freeze(bool on);
    /// Blank or freeze the output ``output_id``.
    Q_INVOKABLE bool toggleOutputBlank(const QString& output_id);
    Q_INVOKABLE bool toggleOutputFreeze(const QString& output_id);
    /// Lift every blank and freeze, of every output and every stack.
    Q_INVOKABLE void clearBlankFreeze();

    [[nodiscard]] QString message() const;
    /// Put ``text`` up as the stage message, its lines run into one; one with
    /// no words takes down the message up.
    Q_INVOKABLE void sendMessage(const QString& text);

    /// Standalone live Freeform from the library (Play).
    Q_INVOKABLE bool playFreeform(qint64 freeform_id,
                                  bool live = false,
                                  const QString& stack_id = QString());
    /// Standalone live song from the library.
    Q_INVOKABLE bool playSong(qint64 song_id, bool live = false, const QString& stack_id = QString());
    /// Standalone live image from the library.
    Q_INVOKABLE bool playImage(const QString& filename,
                               bool live = false,
                               const QString& stack_id = QString());
    /// Image folder ``folder_id`` from the library, from picture
    /// ``start_index`` (0: its first).
    Q_INVOKABLE bool playImageFolder(qint64 folder_id,
                                     int start_index = 0,
                                     bool live = false,
                                     const QString& stack_id = QString());
    /// Play a library video live. No open service required.
    Q_INVOKABLE bool playVideo(const QString& filename,
                               bool loop = false,
                               bool live = false,
                               const QString& stack_id = QString());
    /// Play a library audio file live, on the audio stack. No open service required.
    Q_INVOKABLE bool playAudio(const QString& filename,
                               bool loop = false,
                               bool live = false,
                               const QString& stack_id = QString());
    /// Web page ``page_id`` from the library.
    Q_INVOKABLE bool playWebPage(qint64 page_id, bool live = false, const QString& stack_id = QString());
    /// Live source ``name`` of ``kind``; a stream's ``name`` is its address.
    Q_INVOKABLE bool playLiveSource(const QString& kind,
                                    const QString& name,
                                    bool live = false,
                                    const QString& stack_id = QString());
    /// Standalone live bible from the current browse selection.
    Q_INVOKABLE bool playBible(int verse_start,
                               int verse_end,
                               bool live = false,
                               const QString& stack_id = QString());
    /// Live bible from explicit coordinates, independent of the browse
    /// selection. playBible() forwards here; the web remote calls it directly so
    /// a phone picking a passage cannot move the operator's browse state.
    bool play_bible_ref(qint64 bible_id,
                        const QString& book_name,
                        int chapter,
                        int verse_start,
                        int verse_end,
                        session::Land land = session::Land::Cue,
                        std::string stack_id = {});
    /// C++ / tests: play a standalone song (not exposed to QML).
    void play_song(model::Song song,
                   session::Land land = session::Land::Cue,
                   std::string stack_id = {});

signals:
    /// Live content moved. ``rebuildModels``: rows were added or removed.
    void liveChanged(bool rebuildModels);
    void messageChanged();
    /// See entry_error.hpp.
    void errorOccurred(const QString& message);

private:
    /// ``playImage`` / ``playVideo`` / ``playAudio``. ``loop`` is for video and audio.
    bool play_media_file(const char* entry,
                         db::MediaKind kind,
                         const QString& filename,
                         bool loop,
                         bool live,
                         const QString& stack_id);
    /// Play what ``data`` gives, called once there is a stack for it. ``entry``
    /// is the caller's name, for the error report.
    bool play_item(const char* entry,
                   model::ContentKind kind,
                   bool live,
                   const QString& stack_id,
                   const std::function<std::optional<nlohmann::json>()>& data,
                   int start_index = 0);
    /// Announce a change of what is live.
    void changed(bool rebuild_models) { emit liveChanged(rebuild_models); }

    session::Session& session_;
    const LibraryController& library_;
    const BibleLibraryController& bibles_;
    FreeformLibraryController& freeform_library_;
    /// Titles the library files played from it.
    const MediaController& media_;
    const WebLibraryController& web_library_;
    const LiveLibraryController& live_library_;
};

}  // namespace seventhslide::app
