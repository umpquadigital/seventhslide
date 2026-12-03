#pragma once

// Stack list, the armed send-to target, per-stack auto-advance, and a
// Preview's take (Transition), by the theme's way or by a Cut or this
// computer's Fade.
//
// The stacks live in the session; their definitions are the show's setup
// (IShowSetup), read and kept through it. Which stacks have a Preview is
// this computer's alone, kept in the console store under the setup's key;
// how long the Fade takes is this computer's too. Auto-advance steps on the
// show's AdvanceTimer, which this tells of new settings and takes.
// liveChanged tells the application when live content moved. A show's
// ShowConsole owns one and exposes it as `show.stacks`.

#include "open_library.hpp"
#include "show_setup.hpp"

#include <seventhslide/model/stack.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/session/advance_clock.hpp>
#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::app {

class AdvanceTimer;

class StackController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// Every defined stack: ``[{id, name, icon, preview, loop}]`` in paint
    /// order, ``preview`` when it has one on this computer, ``loop`` when it
    /// loops (``loopsKept``).
    Q_PROPERTY(QVariantList all READ stacks NOTIFY stacksChanged)
    /// Stacks with something live or cued, in paint order: ``[{id, name,
    /// icon, blank, frozen, live, cued, preview}]``. ``live``: on the
    /// outputs; ``cued``: in its Preview; ``preview``: it has one.
    Q_PROPERTY(QVariantList occupied READ occupiedStacks NOTIFY occupiedStacksChanged)
    /// The stack the controller column shows and drives.
    Q_PROPERTY(QString focusedId READ focusedStackId WRITE setFocusedStackId NOTIFY
                   focusedIdChanged)
    /// Where the next "play" lands; empty = each content type's default stack.
    Q_PROPERTY(QString armedSendToId READ armedSendToId NOTIFY armedSendToChanged)
    /// More than one stack has something live or cued, so the controller
    /// shows stack tabs.
    Q_PROPERTY(bool showTabs READ showStackTabs NOTIFY occupiedStacksChanged)
    /// Ids of every stack whose auto-advance timer is running.
    Q_PROPERTY(QStringList advancingIds READ advancingStackIds NOTIFY autoAdvanceChanged)
    /// Content-type -> stack id map ({song, bible, freeform, image, video, audio}).
    Q_PROPERTY(QVariantMap typeDefaults READ stackTypeDefaults NOTIFY typeDefaultsChanged)
    /// The stack a content type goes to when no other stack takes it.
    Q_PROPERTY(QString fallbackId READ fallbackStackId NOTIFY stacksChanged)
    /// How long this computer's Fade takes, in ms (Transition's menu, which
    /// takes by a Cut or by it in place of the theme's transition).
    Q_PROPERTY(int takeFadeMs READ takeFadeMs NOTIFY takeFadeMsChanged)
    /// The show's stacks each have a Loop (a signage program's).
    Q_PROPERTY(bool loopsKept READ loopsKept CONSTANT)

public:
    /// The stacks of ``session`` are ``setup``'s, and advance on
    /// ``advance``; ``library`` holds this computer's stores and settings.
    StackController(session::Session& session,
                    IShowSetup& setup,
                    AdvanceTimer& advance,
                    OpenLibrary& library,
                    QObject* parent = nullptr);

    [[nodiscard]] QVariantList stacks() const;
    [[nodiscard]] QVariantList occupiedStacks() const;
    [[nodiscard]] QString focusedStackId() const;
    void setFocusedStackId(const QString& id);
    [[nodiscard]] QString armedSendToId() const;
    [[nodiscard]] bool showStackTabs() const;

    /// The glyphs a stack may show, in picker order (model::k_stack_icons).
    Q_INVOKABLE [[nodiscard]] QStringList iconIds() const;
    Q_INVOKABLE void armSendTo(const QString& stack_id);
    Q_INVOKABLE [[nodiscard]] QString clearStack(const QString& stack_id);
    /// What a tab's Shift+click or middle-click clears: what is live on stack
    /// ``stack_id`` (``clearStack``), and with nothing live, what is cued in
    /// its Preview (``clearPreview``). A tab holding both takes two to close.
    Q_INVOKABLE [[nodiscard]] QString clearTab(const QString& stack_id);
    Q_INVOKABLE void clearAllStacks();
    Q_INVOKABLE [[nodiscard]] bool toggleStackBlank(const QString& stack_id);
    Q_INVOKABLE [[nodiscard]] bool toggleStackFreeze(const QString& stack_id);
    /// Blank what is cued in stack ``stack_id``'s Preview, to go live blanked
    /// (``Session::toggle_preview_blank``).
    Q_INVOKABLE [[nodiscard]] bool togglePreviewBlank(const QString& stack_id);
    Q_INVOKABLE [[nodiscard]] QString addStack(const QString& name = QString(),
                                               const QString& icon = QString());
    Q_INVOKABLE [[nodiscard]] QString removeStack(const QString& stack_id);
    Q_INVOKABLE [[nodiscard]] QString renameStack(const QString& stack_id, const QString& name);
    Q_INVOKABLE [[nodiscard]] QString setStackIcon(const QString& stack_id, const QString& icon);
    Q_INVOKABLE [[nodiscard]] QString reorderStacks(const QVariantList& ordered_ids);
    /// Give stack ``stack_id`` a Preview on this computer, or take it away
    /// with whatever is cued there. Kept in the console store, not the
    /// library, so it is neither synced nor read-only with it.
    Q_INVOKABLE [[nodiscard]] QString setStackPreview(const QString& stack_id, bool on);
    /// Whether stack ``stack_id`` has something cued in its Preview, which
    /// taking the Preview away would drop.
    Q_INVOKABLE [[nodiscard]] bool previewCued(const QString& stack_id) const;
    [[nodiscard]] bool loopsKept() const { return setup_.keeps_loops(); }
    /// Make stack ``stack_id`` loop, or not, through its schedule: after its
    /// last entry it goes on from the first. Refused for a show whose
    /// stacks have no Loop. Kept at once.
    Q_INVOKABLE [[nodiscard]] QString setStackLoop(const QString& stack_id, bool on);
    [[nodiscard]] QVariantMap stackTypeDefaults() const;
    /// Point one content type at ``stack_id``. Persists immediately, like the
    /// other stack mutators.
    Q_INVOKABLE [[nodiscard]] QString setStackTypeDefault(const QString& type_key,
                                                          const QString& stack_id);
    [[nodiscard]] QString fallbackStackId() const;
    /// Content type ``type_key`` stops playing on ``stack_id`` and goes to the
    /// fallback stack. Refused on the fallback stack itself. Persists at once.
    Q_INVOKABLE [[nodiscard]] QString releaseStackTypeDefault(const QString& type_key,
                                                              const QString& stack_id);
    /// Advance the service-driven stack one slide (the web remote's "next").
    [[nodiscard]] bool next_service_slide();

    // --- a Preview's take ---
    /// Take stack ``stack_id``'s Preview live by the theme's transition
    /// (``Session::transition``). Empty when it went; else why not.
    Q_INVOKABLE [[nodiscard]] QString transition(const QString& stack_id);
    /// The same by a transition of its own: ``type`` as the model names it
    /// (``"fade"``), ``duration_ms``, ``direction`` for one that moves and
    /// ``easing`` (empty: the model's default for either). Refused for a name
    /// the model does not know.
    Q_INVOKABLE [[nodiscard]] QString transitionWith(const QString& stack_id,
                                                     const QString& type,
                                                     int duration_ms,
                                                     const QString& direction,
                                                     const QString& easing = {});
    /// Drop what is cued in stack ``stack_id``'s Preview; what is live stays.
    Q_INVOKABLE [[nodiscard]] QString clearPreview(const QString& stack_id);

    [[nodiscard]] int takeFadeMs() const;
    /// Set how long the Fade takes, brought into its range
    /// (``model::normalize_take_fade_ms``). Kept on this computer at once,
    /// for every show: ``takeFadeEdited`` says so to the others'.
    Q_INVOKABLE [[nodiscard]] QString setTakeFadeMs(int duration_ms);
    /// Another show's controller set the Fade: this one's takes it too.
    void take_fade_edited_elsewhere() { emit takeFadeMsChanged(); }

    // --- per-stack auto-advance ---
    // Owned by Session rather than ControllerColumn.qml so the web remote can
    // both see and drive it, and so a stack keeps its timer across a focus
    // change. New settings count the interval from now. Empty return = ok.
    Q_INVOKABLE [[nodiscard]] QString setAutoAdvance(const QString& stack_id,
                                                     bool enabled,
                                                     int interval_sec,
                                                     bool loop,
                                                     bool through,
                                                     bool stop_at_dividers);
    /// {enabled, intervalSec, loop, through, stopAtDividers} for one stack,
    /// always every field: a stack with no settings of its own, or no stack,
    /// has the defaults (``session::AutoAdvanceState``).
    Q_INVOKABLE [[nodiscard]] QVariantMap autoAdvanceFor(const QString& stack_id) const;
    [[nodiscard]] QStringList advancingStackIds() const;

    /// Push the setup's stacks into the session, with this computer's
    /// Previews for them, and drop the auto-advance of removed stacks.
    void apply_settings();
    /// The session changed underneath (anything that may add, clear, focus or
    /// arm a stack): notify the properties whose values moved.
    void refresh_state();
    /// A stack's auto-advance was set by other than this controller (a
    /// schedule playing the show): what shows it follows.
    void auto_advance_changed_elsewhere() { emit autoAdvanceChanged(); }

signals:
    void stacksChanged();
    void occupiedStacksChanged();
    void armedSendToChanged();
    /// ``focusedId`` changed.
    void focusedIdChanged();
    /// ``typeDefaults`` changed.
    void typeDefaultsChanged();
    void appSettingsChanged();
    void autoAdvanceChanged();
    void takeFadeMsChanged();
    /// This controller set the Fade (``setTakeFadeMs``), which is every
    /// show's on this computer.
    void takeFadeEdited();
    /// Focus moved: everything the controller column shows changed with it.
    /// Nothing went live, so the application only follows the new focus.
    void focusedStackChanged();
    void mediaStateChanged();
    void errorOccurred(const QString& message);
    /// Live content changed (see RundownController::liveChanged); the
    /// application's reaction refreshes this controller's state too.
    void liveChanged(bool rebuildModels);
    /// A take traded stack ``stackId``'s Program and Preview. Comes just
    /// before the take's liveChanged, before anything shows the sides
    /// traded.
    void sidesSwapped(const QString& stackId);

private:
    /// Keep ``stacks`` as the show's and push them into the session. Empty
    /// when kept; otherwise why not.
    [[nodiscard]] QString persist(const ShowStacks& stacks);
    /// A stack edit's result for QML: the model's reason when it refused,
    /// else ``stacks``, as it edited them, kept (and why not, if that failed).
    [[nodiscard]] QString commit(const model::StackMutationResult& result,
                                 const ShowStacks& stacks);
    /// Give the session's stacks the Previews this computer keeps for the
    /// show, forgetting those kept for stacks it no longer has. Without a
    /// console store (an in-memory library in tests) the session's own last
    /// the run.
    void apply_previews();
    /// The show's key in the console store; empty without one.
    [[nodiscard]] std::string console_key() const;
    /// The advance timer stepped stacks: say what moved, and which ran out.
    void on_stepped(const std::vector<session::StackAdvance>& steps);
    /// The take on ``stack_id``, by ``how`` or the theme's way.
    [[nodiscard]] QString take(const QString& stack_id, std::optional<model::Transition> how);

    session::Session& session_;
    IShowSetup& setup_;
    AdvanceTimer& advance_;
    OpenLibrary& library_;
    /// The show's stacks as last applied. What shows them reads these and
    /// never the library, which may no longer have the show.
    ShowStacks applied_;
    // What the properties last notified, so refresh_state only signals change.
    QVariantList notified_stacks_;
    QVariantList notified_occupied_;
    QString notified_armed_;
    QString notified_focused_;
    QVariantMap notified_type_defaults_;
};

} // namespace seventhslide::app
