#pragma once

// The slide editor's session, as QML sees it: one object for a Freeform item,
// a text theme or a background theme, split into the things the window reads.
//
//   session.slideEdit          the document: what is open, its name, its
//                              canvas, save and cancel, undo and redo
//   session.slideEdit.objects  the canvas: the selection, its values, every
//                              object on the stage, and the commands on them
//   session.slideEdit.slides   a Freeform item's slides: the sorter's rows,
//                              the current slide, its background
//   session.slideEdit.cues     line control, the cues and cue-linked text
//   session.slideEdit.fields   a Freeform item's fields
//   session.slideEdit.animations
//                              the current slide's animations, and a
//                              preview that plays them
//   session.slideEdit.theme    a theme's tags, settings, draft and assets
//
// Both canvas editors are core's (freeform::Editor, theme::Editor); the
// session holds one of each and drives whichever the open document uses.
// Every command is one call into core, then the change signals. Values go to
// QML by the names the property tables use (snake_case), as they paint, so a
// control reads by the name it writes.
//
// SessionFacade owns one and exposes it as `session.slideEdit`.

#include "canvas_ops_qml.hpp"
#include "freeform_document_store.hpp"
#include "freeform_editor_models.hpp"
#include "preview_job.hpp"
#include "preview_resources.hpp"

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/freeform/editor.hpp>
#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/session/timer_board.hpp>
#include <seventhslide/theme/element_editor.hpp>
#include <seventhslide/theme/theme_kind.hpp>

#include <nlohmann/json.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::render {
class ScenePresenter;
}

namespace seventhslide::app {

class BackgroundThemeCopier;
class MediaController;
class ScheduleController;

class SlideEditSession;
class ThemeController;

/// What a document is.
enum class SlideEditMode {
    None,
    Freeform,
    TextTheme,
    BackgroundTheme,
};

/// The canvas: the selection, the objects on the stage, and the commands on
/// them. Those the two editors share (picking, undo, gestures, the
/// clipboard, arranging, typed text, transitions) go through
/// canvas::EditorCommands to whichever is open.
class SlideObjectsSession final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Part of the slide editor's session: session.slideEdit")
    // What is selected, and what can be done with it. Edits change these too.
    Q_PROPERTY(QStringList selectedIds READ selectedIds NOTIFY selectionChanged)
    Q_PROPERTY(bool canRaise READ canRaise NOTIFY selectionChanged)
    Q_PROPERTY(bool canLower READ canLower NOTIFY selectionChanged)
    Q_PROPERTY(bool canGroup READ canGroup NOTIFY selectionChanged)
    Q_PROPERTY(bool canUngroup READ canUngroup NOTIFY selectionChanged)
    Q_PROPERTY(bool selectionLocked READ selectionLocked NOTIFY selectionChanged)
    /// Every word of the selected text box is superscript; a linked box's are its
    /// slide's own cues, not the lines still to come.
    Q_PROPERTY(bool selectionSuperscript READ selectionSuperscript NOTIFY selectionChanged)
    Q_PROPERTY(bool canPaste READ canPaste NOTIFY clipboardChanged)
    /// The first selected object's values, or a new object's with nothing
    /// selected: what the ribbon and the sidebar show.
    Q_PROPERTY(QVariantMap selection READ selection NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedType READ selectedType NOTIFY selectionChanged)
    /// Which controls change how the selected object paints, by
    /// theme::ObjectControls' names (runs, weight, font, color, align, fit,
    /// shape, clock, indicator, effects, fill, and ignore_blank for a theme's
    /// element), with shrink and grow for fit_type; all off with nothing
    /// selected.
    Q_PROPERTY(QVariantMap supports READ supports NOTIFY selectionChanged)
    /// The span each number property of the selection is held to, by its
    /// name in ``selection``: {min, max}, in the units ``selection`` reads
    /// (freeform::object_property_ranges, theme::element_property_ranges).
    Q_PROPERTY(QVariantMap ranges READ ranges NOTIFY selectionChanged)
    /// The room the selected text box's chord labels take over each line, in
    /// canvas px, as the output makes it (layout::chord_row_px); 0 for
    /// anything but a Freeform text box.
    Q_PROPERTY(int chordRoom READ chordRoom NOTIFY selectionChanged)
    /// What a clock can follow, for a dropdown: [{value, label}], the
    /// service's start first. It holds what the selected clock follows even
    /// when no timer is called that now.
    Q_PROPERTY(QVariantList clockTimers READ clockTimers NOTIFY clockTimersChanged)
    /// Which of them the selected clock follows.
    Q_PROPERTY(QString clockTimer READ clockTimer NOTIFY clockTimersChanged)
    /// Every object on the stage, back to front, with the text each shows.
    /// Its own signal, sent once the list is rebuilt: QML hears
    /// documentChanged before the slot that rebuilds it runs.
    Q_PROPERTY(QVariantList canvasObjects READ canvasObjects NOTIFY canvasObjectsChanged)
    /// The same, as rows kept by object id: what the stage draws from.
    Q_PROPERTY(QAbstractListModel* canvasModel READ canvasModel CONSTANT)

public:
    explicit SlideObjectsSession(SlideEditSession& owner);

    // --- selection ------------------------------------------------------
    // With no document open there is nothing to pick: these do nothing.
    Q_INVOKABLE void selectObject(const QString& object_id, bool additive = false);
    Q_INVOKABLE void selectIds(const QStringList& object_ids, bool additive = false);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void clearSelection();

    // Every edit below returns "" on success, else why it was refused; the
    // selection afterwards is ``selectedIds``.

    // --- objects --------------------------------------------------------
    /// A new object, selected. ``type``: text | image | video | shape |
    /// table | indicator | clock | message (a text box that shows the
    /// message). ``options``: shapeKind (shape); for a Freeform item filename
    /// (image, video), rows and columns (table; 3 of each when not given); for
    /// a theme binding (lyrics, bible_text, upcoming, indicator, countdown,
    /// video_area, image_area, web_area; static otherwise).
    Q_INVOKABLE QString insert(const QString& type, const QVariantMap& options = {});
    /// A shape drawn through ``points`` (each [x, y] in canvas px): a curve
    /// through them when ``smooth``, joined back to the first when
    /// ``closed``. A Freeform item's only.
    Q_INVOKABLE QString draw(const QVariantList& points, bool smooth, bool closed);
    Q_INVOKABLE QString deleteSelected();
    Q_INVOKABLE QString reorderSelected(seventhslide::app::CanvasOrderQml::Order order);
    Q_INVOKABLE QString copySelected();
    Q_INVOKABLE QString paste();

    // --- history --------------------------------------------------------
    /// Step the document back / forward one command.
    Q_INVOKABLE QString undo();
    Q_INVOKABLE QString redo();
    /// Everything between the two is one undo step (a drag, a resize).
    Q_INVOKABLE void beginGesture();
    Q_INVOKABLE void endGesture();
    /// End it and put the document back as it was when it began.
    Q_INVOKABLE void cancelGesture();

    // --- geometry and arrangement --------------------------------------
    Q_INVOKABLE QString setGeometries(const QVariantList& geometries);
    Q_INVOKABLE QString align(seventhslide::app::CanvasAlignQml::Align align);
    Q_INVOKABLE QString distribute(seventhslide::app::CanvasDistributeQml::Distribute dist);
    Q_INVOKABLE QString nudge(double dx, double dy);
    Q_INVOKABLE QString flip(seventhslide::app::CanvasFlipQml::Axis axis);
    Q_INVOKABLE QString group();
    Q_INVOKABLE QString ungroup();
    Q_INVOKABLE QString setLocked(bool locked);

    // --- properties and text --------------------------------------------
    /// Set a property of the selected object by the design ribbon's name
    /// (``font_size``, ``fill``, ``x``, ...). Empty on success, else the reason.
    Q_INVOKABLE QString setSelectedProperty(const QString& name, const QVariant& value);
    /// In-canvas typing committed: markup plus the box's B/I/U.
    Q_INVOKABLE QString setText(const QString& object_id, const QString& text, bool bold,
                                bool italic, bool underline);
    /// Whole-box run style (B/I/U, size, colour, family) on a text theme's
    /// selection; refused elsewhere.
    Q_INVOKABLE QString applyTextAttrs(const QVariantMap& attrs);
    /// ``type``: cut | fade | fade_through_black.
    Q_INVOKABLE QString setTransition(const QString& type, int duration_ms);
    /// What the clock object ``object_id`` reads now, a sample when the timer it
    /// follows shows nothing; empty when no such object is on the stage.
    Q_INVOKABLE QString clockText(const QString& object_id) const;
    /// Have the selected clock follow ``timer``, one of ``clockTimers``'
    /// values. One step to undo.
    Q_INVOKABLE QString followTimer(const QString& timer);

    // --- state ----------------------------------------------------------
    [[nodiscard]] QStringList selectedIds() const;
    [[nodiscard]] bool canRaise() const;
    [[nodiscard]] bool canLower() const;
    [[nodiscard]] bool canGroup() const;
    [[nodiscard]] bool canUngroup() const;
    [[nodiscard]] bool selectionLocked() const;
    [[nodiscard]] bool selectionSuperscript() const;
    [[nodiscard]] bool canPaste() const;
    [[nodiscard]] QVariantMap selection() const;
    [[nodiscard]] QString selectedType() const;
    [[nodiscard]] QVariantMap supports() const;
    [[nodiscard]] QVariantMap ranges() const;
    [[nodiscard]] int chordRoom() const;
    [[nodiscard]] QVariantList clockTimers() const;
    [[nodiscard]] QString clockTimer() const;
    /// The library's timers, for the clocks; null for none.
    void set_timers(std::shared_ptr<const session::TimerBoard> timers);
    [[nodiscard]] QVariantList canvasObjects() const { return canvas_objects_; }
    [[nodiscard]] QAbstractListModel* canvasModel() noexcept { return &canvas_model_; }

signals:
    /// The document or the view of it changed: an edit, undo / redo, opening
    /// or closing. ``selectionChanged`` follows, since what the selection can
    /// do may have.
    void documentChanged();
    /// The selection, or what it can do, changed. A click emits only this.
    void selectionChanged();
    void clipboardChanged();
    void canvasObjectsChanged();
    /// The timers changed, or the selection.
    void clockTimersChanged();

private:
    friend class SlideEditSession;
    friend class SlideSlidesSession;

    /// What an edit can have changed, for the slide list.
    enum class Touched {
        /// Anything in the document.
        Anything,
        /// Only where objects sit on the current canvas: moved, resized,
        /// aligned or flipped.
        Geometry,
    };

    /// Drive another editor from now on (the one the document open uses).
    void rebind(canvas::EditorCommands& canvas) noexcept { canvas_ = &canvas; }
    /// ``result`` as QML sees it: on success the slide list follows, then
    /// the change signals and ""; else why it was refused.
    QString apply(const freeform::EditResult& result, Touched touched = Touched::Anything);
    /// A clipboard command's ``result``: "" and ``clipboardChanged`` on success.
    QString apply_copy(const freeform::EditResult& result);
    /// Everything may have changed: opening or closing a document.
    void emit_all();
    /// Run ``change`` on the picked objects and announce the selection. A
    /// closed editor has nothing to pick, so it does neither.
    template <class Change>
    void select_while_active(Change change);
    [[nodiscard]] QString clock_text(const canvas::Object& clock) const;
    [[nodiscard]] QVariantList build_canvas_objects() const;
    /// Built once per change, for the list and the model both.
    void rebuild_canvas();

    SlideEditSession& owner_;
    canvas::EditorCommands* canvas_;
    /// The document's revision when the gesture began; none outside one.
    std::optional<int> gesture_revision_;
    QVariantList canvas_objects_;
    std::shared_ptr<const session::TimerBoard> timers_;
    CanvasObjectModel canvas_model_;
};

/// A Freeform item's slides.
class SlideSlidesSession final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Part of the slide editor's session: session.slideEdit")
    /// The sorter's rows: slides, and under line control the cues of each.
    Q_PROPERTY(seventhslide::app::FreeformSlideListModel* list READ list CONSTANT)
    Q_PROPERTY(QString currentId READ currentId NOTIFY changed)
    Q_PROPERTY(int index READ index NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
    /// The current slide's background: kind (none | color | image | video),
    /// color, image, video, transition_type (cut | fade | fade_through_black:
    /// a cut when unset), transition_ms; and the slide's own transition,
    /// slide_transition_type, slide_transition_ms and
    /// slide_transition_direction (right | left | up | down).
    Q_PROPERTY(QVariantMap background READ background NOTIFY changed)
    /// The current slide's speaker notes.
    Q_PROPERTY(QString notes READ notes NOTIFY changed)

public:
    explicit SlideSlidesSession(SlideEditSession& owner);

    /// Pick slide ``index`` alone.
    Q_INVOKABLE void select(int index);
    /// Pick the slides from the one last picked alone to ``index``.
    Q_INVOKABLE void extendTo(int index);
    Q_INVOKABLE void selectAll();
    /// How many slides are picked.
    Q_INVOKABLE int selectedCount() const;
    Q_INVOKABLE QString insert();
    Q_INVOKABLE QString duplicate();
    Q_INVOKABLE QString remove();
    Q_INVOKABLE QString reorder(int from, int to);
    /// Copy the slides picked, with their lines; Paste puts them after the
    /// last slide picked.
    Q_INVOKABLE QString copy();
    /// The sorter's drop of a slide thumb under cue ``last_cue``.
    Q_INVOKABLE QString placeThumb(int slide_index, int last_cue);
    /// ``kind``: none | color | image | video; ``value`` the colour, or the
    /// picture's or video's library file.
    Q_INVOKABLE QString setBackground(const QString& kind, const QString& value);
    /// How long the background video's end fades into its start as it loops;
    /// 0 cuts.
    Q_INVOKABLE QString setBackgroundLoopFade(int duration_ms);
    /// Copy background theme ``theme_id`` into the current slide: its colour
    /// now, its picture or video once the document's own files have a copy
    /// (BackgroundThemeCopier), with its fade. Nothing links the slide to the
    /// theme afterwards.
    Q_INVOKABLE QString copyBackgroundTheme(const QString& theme_id);
    /// ``type``: cut | fade | fade_through_black.
    Q_INVOKABLE QString setBackgroundTransition(const QString& type, int duration_ms);
    /// How the current slide comes in. The first slide's is the item's
    /// entrance.
    /// ``direction`` (right | left | up | down) is the side a moving one
    /// comes from.
    Q_INVOKABLE QString setSlideTransition(const QString& type, int duration_ms,
                                           const QString& direction = {});
    /// The current slide's speaker notes.
    Q_INVOKABLE QString setNotes(const QString& notes);
    /// The outputs whose deck can be edited, by name, in the outputs' own
    /// order: the one edited and every other on with a deck. A menu of them
    /// keeps its order whichever is picked.
    Q_INVOKABLE QStringList deckOutputs() const;

    [[nodiscard]] FreeformSlideListModel* list() noexcept { return &list_; }
    [[nodiscard]] QString currentId() const;
    [[nodiscard]] int index() const;
    [[nodiscard]] int count() const;
    [[nodiscard]] QVariantMap background() const;
    [[nodiscard]] QString notes() const;

    /// An editor-draft thumbnail (not the live session), prepared here and
    /// painted by whoever finishes it (see preview_job.hpp); empty if nothing
    /// is open. ``output`` is an output id picking the deck (empty = the one
    /// being edited); ``slide_id`` names the slide.
    [[nodiscard]] PreviewJob prepare_preview(const QString& output, const QSize& size,
                                             const QString& slide_id) const;

signals:
    void changed();

private:
    friend class SlideEditSession;
    friend class SlideAnimationsSession;
    /// Rebuild the rows.
    void reload();
    void refresh_current_slide();
    /// The document changed: every preview is laid out again.
    void mark_preview_dirty();

    /// One output's slides for its thumbnails and the animation preview, laid
    /// out once, by whichever reads them first, on its own thread; the rest
    /// wait for it.
    struct SharedPreviewBuild {
        std::shared_ptr<const freeform::Document> document;
        model::OutputConfig output;
        std::vector<std::string> theme_priority;
        std::string organization_name;
        std::once_flag once;
        build::SlideBuildResult result;

        /// The slides as laid out. Any thread.
        [[nodiscard]] const build::OutputRuntime& runtime(PreviewResources& previews);
    };
    /// Output ``output_id``'s build of the document as it is now; null when no
    /// output has that id. The window's thread.
    [[nodiscard]] std::shared_ptr<SharedPreviewBuild> shared_build(const std::string& output_id) const;

    SlideEditSession& owner_;
    FreeformSlideListModel list_;
    /// The document as the previews lay it out, copied once until it changes,
    /// and each output's build of it.
    mutable std::shared_ptr<const freeform::Document> preview_document_;
    mutable std::map<std::string, std::shared_ptr<SharedPreviewBuild>> preview_builds_;
};

/// Line control, the cues and cue-linked text.
class SlideCuesSession final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Part of the slide editor's session: session.slideEdit")
    Q_PROPERTY(bool lineControl READ lineControl NOTIFY changed)
    Q_PROPERTY(int index READ index NOTIFY changed)
    /// The selected cue: text, words (its text without its chords, unless
    /// chords are all it has), verse_type, verse_number, chapter, verse,
    /// show_ref, section_start, can_start_section. A new cue's with none.
    Q_PROPERTY(QVariantMap current READ current NOTIFY changed)
    /// Every cue, for a list: ``code`` its label (V1, 3:16), ``words`` plain
    /// and on one line, ``chords`` the names of one with no words, and ``text``,
    /// ``chapter`` and ``verse`` as ``current`` has them.
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(QStringList verseTypes READ verseTypes CONSTANT)
    /// The span each of a cue's numbers is held to, as ``{min, max}``:
    /// ``verse_number``, and its Bible ``chapter`` and ``verse``.
    Q_PROPERTY(QVariantMap ranges READ ranges CONSTANT)
    Q_PROPERTY(bool canDelete READ canDelete NOTIFY changed)
    Q_PROPERTY(bool canDisableLineControl READ canDisableLineControl NOTIFY changed)

public:
    explicit SlideCuesSession(SlideEditSession& owner);

    Q_INVOKABLE void select(int index);
    Q_INVOKABLE QString setLineControl(bool on, bool flatten = false);
    Q_INVOKABLE QString insert(const QString& text = {});
    /// Put the selected cue's double after it, and select that.
    Q_INVOKABLE QString duplicate();
    /// The selected cue takes ``text``'s first line, and each line past it is
    /// a cue of its own after it, the last one selected.
    Q_INVOKABLE QString split(const QString& text);
    Q_INVOKABLE QString remove();
    Q_INVOKABLE QString rename(const QString& text);
    /// The selected cue's words changed, its chords kept on them.
    Q_INVOKABLE QString reword(const QString& words);
    Q_INVOKABLE QString setVerse(const QString& type, int number);
    Q_INVOKABLE QString setScripture(int chapter, int verse);
    Q_INVOKABLE QString setRefShown(bool shown);
    Q_INVOKABLE QString setSectionStart(bool on);
    /// The selected text box shows the slide's cues, or its own text again.
    Q_INVOKABLE QString setLinked(bool on);
    Q_INVOKABLE QVariantMap linkedEditInfo() const;
    Q_INVOKABLE QString setLinkedEdit(const QString& markup, int upcoming, const QVariantList& cues);
    Q_INVOKABLE bool linkedEditAllowed(const QString& plain, int upcoming) const;
    // The chords of the linked box being edited (linked_chords.hpp):
    // ``cues`` as linkedEditInfo gave them, with the chords the edit has
    // moved; ``draft`` the text being edited.
    /// Each chord's place in ``draft``: ``[{pos, chord}]``.
    Q_INVOKABLE [[nodiscard]] static QVariantList chordPlaces(const QVariantList& cues,
                                                              const QString& draft);
    /// The verse numbers that ``from`` to ``to`` in ``draft`` takes in along
    /// with words, and how far the box raises each: ``[{start, end, rise}]``.
    Q_INVOKABLE [[nodiscard]] static QVariantList numbersAmong(const QVariantList& cues,
                                                               const QString& draft,
                                                               int from,
                                                               int to);
    /// The chord where the selection stands; empty for none.
    Q_INVOKABLE [[nodiscard]] static QString chordAt(const QVariantList& cues,
                                                     const QString& draft,
                                                     int selStart,
                                                     int selEnd);
    /// ``cues`` with the chord where the selection stands made ``name``
    /// (none for an empty one); empty when the selection is past every cue.
    Q_INVOKABLE [[nodiscard]] static QVariantList withChordAt(const QVariantList& cues,
                                                              const QString& draft,
                                                              int selStart,
                                                              int selEnd,
                                                              const QString& name);
    Q_INVOKABLE QString setShowUpcoming(bool on);

    [[nodiscard]] bool lineControl() const;
    [[nodiscard]] int index() const;
    [[nodiscard]] QVariantMap current() const;
    [[nodiscard]] QVariantList rows() const;
    [[nodiscard]] QStringList verseTypes() const;
    [[nodiscard]] static QVariantMap ranges();
    [[nodiscard]] bool canDelete() const;
    [[nodiscard]] bool canDisableLineControl() const;

signals:
    void changed();

private:
    SlideEditSession& owner_;
};

/// The current slide's builds: its animations in order, what the
/// Animations tab and the Build pane edit, and a preview that plays them.
class SlideAnimationsSession final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Part of the slide editor's session: session.slideEdit")
    /// In the slide's order: {objectId, order, index, effect, kind (entrance
    /// | emphasis | exit), sided (as ``effects`` has it), trigger, direction,
    /// durationMs, delayMs, name (its object's, "Text box 2"), label (its
    /// effect's), step (the click it plays on, from 1; 0 before the first)}.
    Q_PROPERTY(QVariantList list READ list NOTIFY changed)
    /// The preview is playing the slide's builds.
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    /// Every effect, entrances then emphasis then exits: ``{value, label,
    /// kind, sided}``, ``sided`` when it comes from (or goes to) a side.
    Q_PROPERTY(QVariantList effects READ effects CONSTANT)
    /// The span ``duration_ms`` and ``delay_ms`` are each held to, as
    /// ``{min, max}``.
    Q_PROPERTY(QVariantMap ranges READ ranges CONSTANT)

public:
    explicit SlideAnimationsSession(SlideEditSession& owner);
    ~SlideAnimationsSession() override;

    [[nodiscard]] QVariantList list() const;
    [[nodiscard]] static QVariantList effects();
    [[nodiscard]] static QVariantMap ranges();
    /// ``effect`` (fade, fly_in, ... fade_out) on each selected object.
    Q_INVOKABLE QString add(const QString& effect);
    /// ``field``: effect | trigger | direction | duration_ms | delay_ms.
    Q_INVOKABLE QString set(const QString& object_id, int order, const QString& field,
                            const QVariant& value);
    Q_INVOKABLE QString remove(const QString& object_id, int order);
    /// ``freeform::Editor::move_animation``.
    Q_INVOKABLE QString move(int from, int to);

    /// Play the current slide as the output would: it comes in, then each
    /// step's builds, one after another (BuildPreviewItem shows it).
    Q_INVOKABLE void play();
    Q_INVOKABLE void stop();
    [[nodiscard]] bool playing() const noexcept { return playing_; }
    /// What the preview paints from; made the first time it is asked for. It
    /// draws pictures from the previews' image cache, so from the library
    /// open now.
    [[nodiscard]] render::ScenePresenter* presenter();

signals:
    void changed();
    void playingChanged();

private:
    friend class SlideEditSession;
    /// Step ``step`` of the preview, then the next once it has played.
    void play_step(int step, std::uint64_t run);
    SlideEditSession& owner_;
    std::unique_ptr<render::ScenePresenter> presenter_;
    bool playing_ = false;
    std::uint64_t run_ = 0;
};

/// A Freeform item's fields.
class SlideFieldsSession final : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(seventhslide::app::FreeformFieldListModel* list READ list CONSTANT)

public:
    explicit SlideFieldsSession(SlideEditSession& owner);

    Q_INVOKABLE QString set(const QString& name, const QString& value);
    Q_INVOKABLE QString add(const QString& name);
    Q_INVOKABLE QString rename(const QString& from, const QString& to);
    Q_INVOKABLE QString remove(const QString& name);
    /// ``raw`` as a field name: lowercased, spaces to ``_``, illegal
    /// characters dropped; empty when nothing legal is left.
    Q_INVOKABLE QString sanitize(const QString& raw) const;
    /// A name no field has yet: ``field-1``, else the next number free.
    Q_INVOKABLE QString freshName() const;
    /// ``freeform::field_token``.
    Q_INVOKABLE [[nodiscard]] static QString tokenFor(const QString& name, bool hide = false);
    /// The tokens for the verse playing (``parse::k_section_tokens``), each
    /// ``{name, example}``. The examples are for verse 1 with verse 2 next.
    Q_INVOKABLE [[nodiscard]] static QVariantList verseTokens();
    /// How many places use ``{name}`` or ``{-name}``.
    Q_INVOKABLE int usage(const QString& name) const;
    /// The tokens a service fills in where a text theme is designed in
    /// ``context`` (``theme::token_names``), which the Fields window lists in
    /// place of fields. Empty for a Freeform item, whose fields are its own.
    Q_INVOKABLE QStringList tokenNames(const QString& context,
                                       const QStringList& songbooks) const;

    [[nodiscard]] FreeformFieldListModel* list() noexcept { return &list_; }

private:
    friend class SlideEditSession;
    SlideEditSession& owner_;
    FreeformFieldListModel list_;
};

/// A theme's tags, theme-wide settings, draft preview and owned assets.
class SlideThemeSession final : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    /// song | bible | media | bg; empty with no theme open.
    Q_PROPERTY(QString kind READ kind NOTIFY changed)
    Q_PROPERTY(QStringList tags READ tags NOTIFY changed)
    /// The theme-wide settings as playback reads them (behaviour, the
    /// background fill and fades), keyed as the style names them.
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY changed)
    /// The span each number in ``settings`` is held to, by its key: {min,
    /// max} (theme::theme_behavior_ranges).
    Q_PROPERTY(QVariantMap settingRanges READ settingRanges CONSTANT)
    /// What Insert offers for the context: {id, type, binding}.
    Q_PROPERTY(QVariantList insertKinds READ insertKinds NOTIFY changed)

public:
    explicit SlideThemeSession(SlideEditSession& owner);

    Q_INVOKABLE QString setTags(const QStringList& tags);
    Q_INVOKABLE QString setSetting(const QString& key, const QVariant& value);
    /// A song's title slides, in one edit: none | title (alone) | lines (with
    /// the lines that follow it).
    Q_INVOKABLE QString setTitleSlides(const QString& shown);
    /// How the lyrics or the passage break into slides: fit | fixed | output,
    /// ``output_id`` the one followed (theme::set_slide_breaks). What it is now
    /// is ``slide_breaks`` in ``settings``.
    Q_INVOKABLE QString setSlideBreaks(const QString& breaks, const QString& output_id = {});
    /// The context being edited's transition (``type``: cut | fade |
    /// fade_through_black | push | wipe | split | zoom | cover | reveal; its
    /// length; ``direction`` as setSlideTransition's): each content type's is
    /// its own. Titles is the Song's.
    Q_INVOKABLE QString setContextTransition(const QString& type, int duration_ms,
                                             const QString& direction = {});
    /// Paint the draft again (its show's ``themes.draftRevision`` follows).
    /// ``suppress_id`` is the box being typed into, left out of the raster
    /// until a call names another or none; the session's own repaints (an
    /// edit, a setting) keep leaving it out.
    Q_INVOKABLE void refreshDraft(const QString& suppress_id = {});
    /// A move of the elements ``ids`` on the stage begins: the draft is split
    /// around them (its show's ``themes.draftLifted``), so the stage can move
    /// them with the pointer over what is under and over them. Left whole
    /// when the split would not paint truly.
    Q_INVOKABLE void liftDraft(const QStringList& ids);
    /// The draft painted with the elements at ``geometries`` (as
    /// ``objects.setGeometries`` takes them): a gesture shown as it goes, its
    /// words wrapping. Nothing is edited; ``refreshDraft`` paints the theme
    /// as it is again.
    Q_INVOKABLE void previewGeometries(const QVariantList& geometries);
    /// The move is over: the stage shows the whole draft again.
    Q_INVOKABLE void dropLift();
    /// Copy a local file into the theme's ``slot`` (bg | bg_video); the draft
    /// takes it when the copy is done.
    Q_INVOKABLE void uploadAsset(const QString& slot, const QString& local_path);
    Q_INVOKABLE QString clearAsset(const QString& slot);

    [[nodiscard]] QString kind() const;
    [[nodiscard]] QStringList tags() const;
    [[nodiscard]] QVariantMap settings() const;
    [[nodiscard]] QVariantMap settingRanges() const;
    [[nodiscard]] QVariantList insertKinds() const;

signals:
    void changed();

private:
    friend class SlideEditSession;
    /// Hear uploads from ``owner_.themes_``, the show's whose theme is edited
    /// now.
    void follow();
    void on_asset_upload_finished(qint64 request_id, const QString& error);
    /// ``url`` (empty: none) into the draft's ``slot``; why it was refused.
    QString put_asset_slot(const QString& slot, const QString& url);
    /// Paint the draft again, still leaving out the box being typed into.
    void repaint_draft();

    SlideEditSession& owner_;
    /// The box being typed into (``refreshDraft``), which QML draws.
    QString suppress_id_;
    qint64 pending_upload_ = -1;
    QString pending_slot_;
    /// Where the pending upload's file landed, once it has.
    QString pending_url_;
};

class SlideEditSession : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session owns the slide editor: session.slideEdit")
    /// "" | freeform | text | bg.
    Q_PROPERTY(QString mode READ mode NOTIFY documentChanged)
    Q_PROPERTY(bool active READ active NOTIFY documentChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY documentChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY documentChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY documentChanged)
    Q_PROPERTY(QString name READ name NOTIFY documentChanged)
    Q_PROPERTY(int canvasWidth READ canvasWidth NOTIFY documentChanged)
    Q_PROPERTY(int canvasHeight READ canvasHeight NOTIFY documentChanged)
    /// The output being edited (a Freeform deck's), or the theme's output.
    Q_PROPERTY(QString output READ output NOTIFY documentChanged)
    /// A theme's design context: song | titles (a song theme's), bible,
    /// image | video | web | live (a media theme's), bg (a background
    /// theme's); empty with no theme open.
    Q_PROPERTY(QString context READ context NOTIFY documentChanged)
    Q_PROPERTY(QStringList contexts READ contexts NOTIFY documentChanged)
    /// Counts the document's changes: what QML asks of it by a call (how
    /// many fields, where one is used) reads this to follow them.
    Q_PROPERTY(int revision READ revision NOTIFY documentChanged)
    Q_PROPERTY(seventhslide::app::SlideObjectsSession* objects READ objects CONSTANT)
    Q_PROPERTY(seventhslide::app::SlideSlidesSession* slides READ slides CONSTANT)
    Q_PROPERTY(seventhslide::app::SlideCuesSession* cues READ cues CONSTANT)
    Q_PROPERTY(seventhslide::app::SlideFieldsSession* fields READ fields CONSTANT)
    Q_PROPERTY(seventhslide::app::SlideAnimationsSession* animations READ animations CONSTANT)
    Q_PROPERTY(seventhslide::app::SlideThemeSession* theme READ theme CONSTANT)

public:
    /// ``themes`` are the library show's: a Freeform item is edited on its
    /// outputs.
    SlideEditSession(PreviewResources& previews,
                     IFreeformDocumentStore& documents,
                     ThemeController& themes,
                     MediaController& media,
                     QObject* parent = nullptr);
    ~SlideEditSession() override;

    /// Library Freeform item ``freeform_id``, on the library show's outputs.
    Q_INVOKABLE bool openFreeform(qint64 freeform_id);
    /// The Freeform copy of entry ``entry_id`` of ``schedule``, on the
    /// outputs of the program show it plays in; saved, it is the entry's.
    Q_INVOKABLE bool openEntry(seventhslide::app::ScheduleController* schedule, qint64 entry_id);
    /// Theme ``theme_id`` of output ``output_name`` of the show whose themes
    /// ``themes`` are (null: the library show's). ``kind``: one of
    /// ``ThemeController.kinds`` (``song``, ``bible``, ``media``, ``bg``).
    /// False when the output has no such theme.
    Q_INVOKABLE bool openTheme(seventhslide::app::ThemeController* themes,
                               const QString& output_name, const QString& kind,
                               const QString& theme_id);
    /// The themes of the show whose outputs it edits for now: the show a
    /// theme is opened in, the library show for a Freeform item.
    [[nodiscard]] ThemeController* themes() const noexcept { return themes_; }
    /// The show whose themes ``themes`` are is closing: whatever is open in
    /// it goes unsaved, and the editor is the library show's again.
    void let_go_of(const ThemeController& themes);
    /// A sync changed Freeform items: the one open may have another id.
    void items_changed();
    Q_INVOKABLE QString setName(const QString& name);
    /// A Freeform deck by its output's name.
    Q_INVOKABLE void setOutput(const QString& name);
    Q_INVOKABLE void setContext(const QString& context);
    Q_INVOKABLE QString save();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE QString undo();
    Q_INVOKABLE QString redo();
    /// Copy a picture or video from the disk (``url``, a path or file URL)
    /// into the open Freeform item's own files, never the library's
    /// (freeform/own_media.hpp). Returns the request id
    /// ``MediaController::importFinished`` reports, its ``filenames`` the
    /// URL to name the file by; with no item open the report says why.
    Q_INVOKABLE qint64 importMedia(bool video, const QString& url);

    [[nodiscard]] QString mode() const;
    [[nodiscard]] bool active() const;
    [[nodiscard]] bool dirty() const;
    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const;
    [[nodiscard]] QString name() const;
    [[nodiscard]] int canvasWidth() const;
    [[nodiscard]] int canvasHeight() const;
    [[nodiscard]] QString output() const;
    [[nodiscard]] QString context() const;
    [[nodiscard]] QStringList contexts() const;
    [[nodiscard]] int revision() const noexcept { return revision_; }
    [[nodiscard]] SlideObjectsSession* objects() noexcept { return objects_.get(); }
    [[nodiscard]] SlideSlidesSession* slides() noexcept { return slides_.get(); }
    [[nodiscard]] SlideCuesSession* cues() noexcept { return cues_.get(); }
    [[nodiscard]] SlideFieldsSession* fields() noexcept { return fields_.get(); }
    [[nodiscard]] SlideAnimationsSession* animations() noexcept { return animations_.get(); }
    [[nodiscard]] SlideThemeSession* theme() noexcept { return theme_.get(); }

    /// For tests: the Freeform document being edited.
    [[nodiscard]] const freeform::Editor& freeform_editor() const noexcept { return freeform_; }
    [[nodiscard]] geom::CanvasSize canvas() const;

    /// A theme or the organization's name changed under the open document:
    /// thumbnails, the preview and the canvas were built with the old ones.
    void on_theme_library_changed();

    /// What copies a background theme into slides; null in tests that need
    /// none (a copy then fails, saying so).
    void set_background_copier(BackgroundThemeCopier* copier) noexcept { bg_copier_ = copier; }

signals:
    void documentChanged();
    void errorOccurred(const QString& message);

private:
    friend class SlideObjectsSession;
    friend class SlideSlidesSession;
    friend class SlideCuesSession;
    friend class SlideFieldsSession;
    friend class SlideAnimationsSession;
    friend class SlideThemeSession;

    [[nodiscard]] bool freeform_mode() const noexcept { return mode_ == SlideEditMode::Freeform; }
    [[nodiscard]] bool text_theme_mode() const noexcept { return mode_ == SlideEditMode::TextTheme; }
    /// Objects can be edited on a canvas: a Freeform item or a text theme is
    /// open (what canvas::EditorCommands drives).
    [[nodiscard]] bool canvas_open() const noexcept { return freeform_mode() || text_theme_mode(); }
    /// The kind of the text theme open (song, Bible or media themes).
    [[nodiscard]] theme::ThemeKind text_theme_kind() const noexcept;
    /// The open theme's style as it is saved and painted: a text theme's
    /// with its elements in it.
    [[nodiscard]] nlohmann::json style_with_elements() const;
    [[nodiscard]] bool theme_mode() const noexcept
    {
        return mode_ == SlideEditMode::TextTheme || mode_ == SlideEditMode::BackgroundTheme;
    }
    /// ``result`` as QML sees it: "" and the change signals, or why not.
    QString apply(const freeform::EditResult& result);
    /// Everything about the document may have changed.
    void document_changed();
    /// Count the change, then say so: every documentChanged goes through
    /// here. QML hears the signal before any C++ slot, so a slot that counted
    /// it would leave QML reading the old count.
    void emit_document_changed();
    /// Only the slide or cue picked moved: the list's selection follows, the
    /// stage shows the slide.
    void view_moved();
    /// The lists after an edit: the whole document, or one slide's look.
    void after_edit(bool geometry_only);
    void close_document();
    [[nodiscard]] std::string output_id_for(const QString& name) const;
    [[nodiscard]] QString output_name_for(std::string_view output_id) const;
    /// The Freeform document as an output lays it out, with the organization's
    /// name to fill its token.
    [[nodiscard]] freeform::Document document_to_lay_out() const;
    /// Copy output ``output_id``'s background theme ``theme_id`` into slide
    /// ``slide_id`` as an edit, once its files are in; nothing if the editor
    /// has moved to another document by then.
    QString copy_background_into(std::string output_id, std::string theme_id,
                                 std::string slide_id);

    /// Edit in ``themes`` and its show's session from here on.
    void edit_in(ThemeController& themes);
    /// Open Freeform document ``id`` of ``documents``, on the outputs of the
    /// show whose themes ``themes`` are.
    bool open_freeform(IFreeformDocumentStore& documents, ThemeController& themes, qint64 id);

    ThemeController& library_themes_;
    /// The show edited in now (``edit_in``).
    const session::Session* session_;
    PreviewResources& previews_;
    IFreeformDocumentStore& library_documents_;
    /// Where the open Freeform document is kept: the library's items, or a
    /// schedule's entries.
    IFreeformDocumentStore* documents_;
    ThemeController* themes_;
    /// What copies files into the open item (``importMedia``).
    MediaController& media_;

    SlideEditMode mode_ = SlideEditMode::None;
    /// The editor of each kind of document. ``close_document`` empties both,
    /// so one the open document does not use reads as nothing open: only what
    /// writes, or would answer otherwise of an empty document, asks the mode.
    freeform::Editor freeform_;
    theme::Editor theme_editor_;
    qint64 item_id_ = -1;
    /// Its uid, which finds it again (``items_changed``).
    std::string item_uid_;
    /// Bumped whenever a document closes, which opening one does first, so a
    /// background copy that lands later knows whether it is still wanted.
    std::uint64_t opened_ = 0;
    BackgroundThemeCopier* bg_copier_ = nullptr;

    // A theme: where it lives. What it holds (its elements, style, name and
    // tags) is theme_editor_'s design, and the context shown its context.
    QString theme_output_;
    QString theme_kind_;
    QString theme_id_;
    int revision_ = 0;

    std::unique_ptr<SlideObjectsSession> objects_;
    std::unique_ptr<SlideSlidesSession> slides_;
    std::unique_ptr<SlideCuesSession> cues_;
    std::unique_ptr<SlideFieldsSession> fields_;
    std::unique_ptr<SlideAnimationsSession> animations_;
    std::unique_ptr<SlideThemeSession> theme_;
};

}  // namespace seventhslide::app
