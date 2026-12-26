#pragma once

// The theme library of every output, and the images that preview it.
//
// Themes live on the session's outputs: CRUD and category defaults go through
// the output's own list and persist with it. Edits change them in place, keep
// them as the show's through its setup (IShowSetup), and then emit
// outputsEdited, on which the application rebuilds what is live. A file a
// theme no longer names is deleted only once the outputs without it are
// saved. Owned theme assets go under the open library's media folder.
//
// This object also owns what is only about showing them: the designer's draft
// frame, the gallery thumbnail cache, and the revisions QML binds to so thumbs
// refresh. Previews render with the shared PreviewResources.

#include "file_importer.hpp"
#include "image_lru_cache.hpp"
#include "preview_job.hpp"
#include "open_library.hpp"
#include "preview_resources.hpp"
#include "show_setup.hpp"

#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/scene/theme_draft_preview.hpp>
#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>

#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <deque>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::theme {
struct PendingAssetCopy;
}

namespace seventhslide::app {

class ThemeController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// Bumps when a theme library changes (CRUD, defaults, owned assets). QML
    /// theme pickers and galleries bind this so lists and thumbs refresh.
    Q_PROPERTY(int libraryRevision READ libraryRevision NOTIFY libraryChanged)
    /// Each theme library an output has, in order: ``[{kind, label}]``
    /// (``song``, ``bible``, ``media``, ``bg``).
    Q_PROPERTY(QVariantList kinds READ kinds CONSTANT)
    Q_PROPERTY(int draftRevision READ draftRevision NOTIFY draftChanged)
    /// The draft is split around elements being dragged (``lift_draft``):
    /// the stage shows its three layers instead of the whole draft.
    Q_PROPERTY(bool draftLifted READ draftLifted NOTIFY liftChanged)
    /// Bumps each time the draft is split anew.
    Q_PROPERTY(int liftRevision READ liftRevision NOTIFY liftChanged)
    /// A background file is being copied into a theme.
    Q_PROPERTY(bool copyingAsset READ copyingAsset NOTIFY assetCopyChanged)
    /// 0 to 1 across every background copy still running.
    Q_PROPERTY(double assetCopyProgress READ assetCopyProgress NOTIFY assetCopyChanged)

public:
    /// The themes of ``session``'s outputs, kept through ``setup``. Their
    /// files are under ``library``'s media folder. The show's id,
    /// ``show_id``, names it in the pictures' URLs it makes.
    ThemeController(session::Session& session,
                    IShowSetup& setup,
                    OpenLibrary& library,
                    PreviewResources& previews,
                    QString show_id,
                    QObject* parent = nullptr);
    /// Thumbs still being made are kept nowhere.
    ~ThemeController() override;

    /// The show's session, whose outputs' themes these are.
    [[nodiscard]] const session::Session& session() const noexcept { return session_; }

    /// Themes for ``outputName`` and kind (``song``|``bible``|``media``|``bg``),
    /// by name (``db::name_collator``).
    /// Each map: id, name, tags, createdAt (not the style: ``theme_entry`` has it).
    Q_INVOKABLE QVariantList list(const QString& output_name, const QString& kind) const;
    /// The one theme of ``list`` whose id is ``theme_id``, as ``list`` gives
    /// it; {} when there is none.
    Q_INVOKABLE QVariantMap themeRow(const QString& output_name,
                                     const QString& kind,
                                     const QString& theme_id) const;
    Q_INVOKABLE QVariantMap categoryDefaults(const QString& output_name);
    /// Create a theme (``theme::create_theme``; empty ``tags`` are none
    /// given). Returns the theme map or {error}.
    Q_INVOKABLE QVariantMap create(const QString& output_name,
                                   const QString& kind,
                                   const QString& name,
                                   const QVariantMap& style = {},
                                   const QString& tags = {},
                                   const QString& duplicate_from_id = {});
    Q_INVOKABLE QString remove(const QString& output_name,
                               const QString& kind,
                               const QString& theme_id);
    /// Make ``theme_id`` the default ``field`` (``theme``|``bg``) of ``category``
    /// (``song``|``bible``|``media``). "" when done, else why not.
    Q_INVOKABLE QString setDefault(const QString& output_name,
                                   const QString& category,
                                   const QString& field,
                                   const QString& theme_id);
    /// The choices a theme map for ``scope`` makes, grouped by category, in
    /// order: ``[{category, label, slots: [{category, field, kind, label}]}]``.
    /// ``scope`` is ``service`` (every category) or a content kind's name
    /// (``song``: a song's theme chips). A slot's ``kind`` is the theme library
    /// it picks from (one of ``kinds``). Nothing for a scope it does not know.
    Q_INVOKABLE QVariantList pickSlots(const QString& scope) const;
    /// The defaults a theme of ``kind`` can be, in order:
    /// ``[{category, field, label}]``: a text theme its own category's, a
    /// background any category's that takes one.
    Q_INVOKABLE QVariantList defaultSlots(const QString& kind) const;
    [[nodiscard]] QVariantList kinds() const;
    /// The picture (``image://themethumb/look/...``) of what each theme
    /// change of a song plays with on output ``outputName``, in play order:
    /// one per theme chip in ``order`` (the play order's tokens, as the song
    /// editor holds them).
    /// The chip's picks in ``chips`` (``{TH1: {<output id>: picks}}``) are
    /// settled as the outputs settle them (``theme::theme_runs`` and
    /// ``theme::resolve_theme_ids``): Previous from the change before, then the
    /// theme priority, with the open service's picks (which a song plays
    /// with whether it is played from the service or the library). The
    /// address's ``theme`` or ``bg`` is empty where nothing is picked at all,
    /// which the output paints as the stock design and default fill. Nothing
    /// for an output that is not there.
    Q_INVOKABLE QStringList songChangeLooks(const QString& outputName,
                                            const QVariantMap& chips,
                                            const QStringList& order) const;
    /// The picture of theme ``themeId`` of ``kind`` on output ``outputName``,
    /// as a theme slot shows it (``image://themethumb/theme/...``, at the size
    /// the Image asks for); "" when any of them is "".
    /// ``revision`` (``libraryRevision``) is only there for a binding to
    /// follow.
    Q_INVOKABLE QString themeThumbUrl(const QString& outputName,
                                      const QString& kind,
                                      const QString& themeId,
                                      int revision = 0) const;
    /// The same as a gallery shows it, at the one size galleries show
    /// (``gallery_thumb_size``), which the address gives: the Image sets no
    /// ``sourceSize``. In memory already, it is ``image://themeready/...``,
    /// which loads at once, so a card shows it from its first frame;
    /// otherwise ``image://themethumb/...``, which loads in the background.
    Q_INVOKABLE QString galleryThumbUrl(const QString& outputName,
                                        const QString& kind,
                                        const QString& themeId,
                                        int revision = 0) const;
    /// The slide editor's draft (``image://themepreview/draft?...``), whole,
    /// or the ``layer`` ("under", "lifted", "over") a drag lifts out of it.
    /// ``revision`` (``draftRevision``, or ``liftRevision`` for a layer) is
    /// only there for a binding to follow.
    Q_INVOKABLE QString draftUrl(int revision = 0, const QString& layer = QString()) const;
    /// The transparency checkerboard (``image://themepreview/grid?...``), its
    /// cells ``cellPx`` item pixels on a side (4 at the least).
    Q_INVOKABLE QString gridUrl(int cellPx) const;

    // For C++ alone: QML does not call these.

    /// One theme as it is stored; null when there is none. It holds until the
    /// outputs change.
    [[nodiscard]] const model::ThemeEntry* theme_entry(const QString& output_name,
                                                       const QString& kind,
                                                       const QString& theme_id) const;
    /// Persist name / style / tags, ``style`` with the theme's elements in it.
    /// "" when kept, else why not.
    [[nodiscard]] QString update_theme(const QString& output_name,
                                       const QString& kind,
                                       const QString& theme_id,
                                       const QString& name,
                                       nlohmann::json style,
                                       const QString& tags);
    /// Copy a local file into an owned theme asset slot (bg | bg_video) and
    /// point the slot at it. The copy runs off the GUI thread: this returns a
    /// request id at once, and ``assetUploadFinished`` reports that id exactly
    /// once, from the event loop. The theme is unchanged until then.
    /// ``draft``: the file is copied in but the saved theme is left as it
    /// is; ``assetDrafted`` gives its URL for an editor's unsaved theme, and
    /// ``prune_assets`` takes it away again if that is not saved.
    qint64 upload_asset(const QString& output_name,
                        const QString& theme_id,
                        const QString& slot,
                        const QString& local_path,
                        bool draft = false);
    /// Delete the background files the saved theme owns but does not use.
    void prune_assets(const QString& output_name, const QString& theme_id);
    /// No one wants draft upload ``request_id`` any more (its editor closed,
    /// or a later pick replaced it): its copy is thrown away, not put in place.
    void drop_draft_upload(qint64 request_id);
    /// The theme-wide settings ``style`` sets (behaviour, background fill and
    /// fades), each one it leaves out at the default playback reads, keyed as
    /// the style names them. The slide editor shows these
    /// (``slideEdit.theme.settings``).
    [[nodiscard]] QVariantMap style_settings(const nlohmann::json& style) const;

    /// Push the slide editor's draft style, its elements in it, into the
    /// themepreview image provider. ``kind``: song|bible|media|bg.
    /// ``context``: song|bible|video|image|...|bg. ``suppress_id``: the
    /// element the editor is drawing itself (a text box being typed into).
    void update_draft_preview(const QString& output_name,
                              const QString& kind,
                              const QString& context,
                              nlohmann::json style,
                              const QString& suppress_id = {});

    /// Split the draft around the elements ``ids`` names, of ``elements``
    /// (the context being edited), for a move (``scene::split_draft_layers``).
    /// Nothing changes when the split would not paint truly.
    void lift_draft(const std::vector<theme::Element>& elements, const std::set<std::string>& ids);
    /// The move is over: the stage shows the whole draft again. A new draft
    /// ends a lift too.
    void drop_draft_lift();

    [[nodiscard]] int libraryRevision() const noexcept { return previews_.theme_revision(); }
    [[nodiscard]] int draftRevision() const noexcept { return draft_revision_; }
    [[nodiscard]] bool draftLifted() const noexcept { return draft_lifted_; }
    [[nodiscard]] int liftRevision() const noexcept { return lift_revision_; }

    /// Gallery / draft router for ``image://themepreview/<id>`` (``draft``,
    /// ``grid``) and ``image://themethumb/<id>`` (the rest), prepared here
    /// and painted by whoever finishes it (see preview_job.hpp). GUI thread.
    /// ``id`` is ``draft?...`` (the designer stage's whole design, each
    /// element at its own place in the stack; the stage paints the
    /// transparency grid under it, and only chrome over it), ``grid?...``,
    /// ``theme/<output>/<kind>/<themeId>?r=<rev>``, or
    /// ``look/<output>/<kind>?theme=<id>&bg=<id>&r=<rev>``: text theme
    /// ``theme`` of ``kind`` on background theme ``bg``, as the output shows
    /// the pair (either "" for none: the stock design, the default fill);
    /// each in the kind's first context, for an output of this controller's
    /// show (the provider finds the show by the URL's ``show``). Gallery
    /// thumbs and looks are LRU-cached; ``draft`` / ``grid`` are never cached.
    /// ``draft?layer=`` ``under``, ``lifted`` or ``over`` is one layer of a
    /// lifted draft. Text-theme thumbs isolate typography on a checkerboard;
    /// a look has none.
    [[nodiscard]] PreviewJob prepare_preview(const QString& id, const QSize& size) const;

    /// Whether library file ``path`` ("<folder>/<name>") is not here but on its
    /// way from another computer (``MediaController::on_its_way``).
    void set_on_its_way(std::function<bool(const std::string& path)> on_its_way)
    {
        on_its_way_ = std::move(on_its_way);
    }

    /// A theme library changed underneath - here, or by a profile switch.
    /// Drops the cached thumbs, bumps ``libraryRevision`` and makes the thumbs
    /// again (``warm_thumbs``).
    void library_changed();
    /// Forget cached thumbs without announcing a change (the library closed),
    /// and make no more. One being made meanwhile is finished, not kept.
    void clear_previews();
    /// Make every gallery's thumbs in the background, a moment from now, so a
    /// gallery opens with them there: from the disk, or painted where it has
    /// none (after an update, say). As many as fit are kept in memory, the
    /// rest left on the disk. Nothing unless ``previews`` warms galleries, or
    /// with no media folder. GUI thread.
    void warm_thumbs();
    /// Stop every background copy: the library they were for is closing.
    /// Each upload still reports, as stopped.
    void cancel_asset_copies() { asset_copier_.cancel_all(); }

    [[nodiscard]] bool copyingAsset() const noexcept { return asset_copier_.busy(); }

    [[nodiscard]] double assetCopyProgress() const noexcept { return asset_copier_.progress(); }

    // ---- For tests ----------------------------------------------------
    /// Whether thumbs are still to be made for ``warm_thumbs``.
    [[nodiscard]] bool warming() const
    {
        return warm_timer_.isActive() || !warm_queue_.empty() || warm_running_ > 0;
    }
    /// One theme, as ``list`` gives each and with its style; {} when there is
    /// none.
    [[nodiscard]] QVariantMap theme_map(const QString& output_name,
                                        const QString& kind,
                                        const QString& theme_id) const;
    /// The frame the designer stage paints (``prepare_preview`` of ``draft``):
    /// the design with its sample body and stand-ins, as last pushed. GUI thread;
    /// the next ``update_draft_preview`` replaces it.
    [[nodiscard]] const scene::SceneFrame& draft_frame() const noexcept { return draft_frame_; }

signals:
    void libraryChanged();
    void draftChanged();
    void liftChanged();
    /// A call failed with no return value to say so (see entry_error.hpp);
    /// SessionFacade forwards it to the shell.
    void errorOccurred(const QString& message);
    /// The upload ``upload_asset`` returned ``requestId`` for is over. ``error``
    /// is empty when the slot now shows the file.
    void assetUploadFinished(qint64 requestId, const QString& error);
    /// A draft upload's file is in place at ``url``; just before it finishes.
    void assetDrafted(qint64 requestId, const QString& url);
    void assetCopyChanged();
    /// A theme on an output was edited in place and the outputs saved: the
    /// application rebuilds what is live.
    void outputsEdited();

private:
    /// ``prepare_preview`` of ``draft``; with ``layer`` (under, lifted,
    /// over), that layer of a lifted draft.
    [[nodiscard]] PreviewJob prepare_draft_preview(const QSize& size,
                                                   const QString& layer = {}) const;
    /// List the thumbs ``warm_thumbs`` makes, and start on them.
    void start_warming();
    /// Set ``ThumbJobs`` on the next ones listed, as many as run at once.
    void warm_next();
    [[nodiscard]] const model::OutputConfig* find_output(const QString& name) const;
    [[nodiscard]] model::OutputConfig* find_output_mutable(const QString& name);
    /// Keep the session's outputs, as they are after an edit of ``oc``, as the
    /// show's. Every edit saves through it before ``outputsEdited``. Empty
    /// when saved; otherwise why not, with ``oc`` put back as ``before``.
    [[nodiscard]] QString save_or_put_back(model::OutputConfig& oc, model::OutputConfig before);

    /// Theme ``theme_id`` on ``output_name`` shares a background another theme
    /// owns and the filesystem could not link it: copy it in the background.
    void copy_shared_assets(const QString& output_name,
                            const std::string& theme_id,
                            const std::vector<theme::PendingAssetCopy>& copies);
    /// Move a copied file into place as ``slot``'s owned file and persist.
    /// ``expected_url``, when set, is the URL the slot must still hold.
    /// Empty return = ok. Removes the staged file whatever happens. With
    /// ``drafted`` the file is put in place but not on the theme: its URL
    /// goes there.
    [[nodiscard]] QString commit_asset(const QString& output_name,
                                       const std::string& theme_id,
                                       const std::string& slot,
                                       const std::string& expected_url,
                                       const ImportBatch& batch,
                                       std::string* drafted = nullptr);

    /// Why ``theme`` cannot be saved yet: a background it would share with
    /// another theme is on its way, so it cannot have its own copy, and would
    /// be left on the other's for good. Those in ``held`` it shared already.
    /// Empty when it can.
    [[nodiscard]] QString why_still_coming(const model::ThemeEntry& theme,
                                           const std::vector<std::string>& held) const;

    session::Session& session_;
    IShowSetup& setup_;
    OpenLibrary& library_;
    PreviewResources& previews_;
    const QString show_id_;
    std::function<bool(const std::string& path)> on_its_way_;
    int draft_revision_ = 0;
    scene::SceneFrame draft_frame_{};
    /// The canvas the draft was laid out on: its preview's shape.
    geom::CanvasSize draft_canvas_ = geom::k_reference_canvas;
    /// What the draft frame was last built from: the same again (an edit's
    /// own refresh and the editor's after it) builds nothing.
    nlohmann::json draft_inputs_;
    /// The draft split around the elements being moved (``lift_draft``).
    scene::DraftLayers draft_layers_{};
    bool draft_lifted_ = false;
    int lift_revision_ = 0;
    /// Rendered gallery thumbs by key; cleared whenever a theme changes.
    /// Shared with the preview jobs in flight, which finish on Qt's image
    /// thread and may outlive the controller (a show closed meanwhile).
    std::shared_ptr<ImageLruCache> preview_cache_;
    /// A thumb ``warm_thumbs`` is to make.
    struct WarmThumb {
        QString id;  ///< as ``prepare_preview`` takes it
        QSize size;
        qsizetype place = 0;  ///< in its gallery
        bool kept = false;    ///< in memory too, not only on the disk
    };
    std::deque<WarmThumb> warm_queue_;
    QTimer warm_timer_;
    int warm_running_ = 0;
    qint64 last_upload_id_ = 0;
    /// Draft uploads still copying whose file is not to be kept.
    std::set<qint64> dropped_drafts_;
    /// Last, so it is destroyed first: its worker is stopped and joined before
    /// anything a finished copy would touch goes away.
    FileImporter asset_copier_;
};

}  // namespace seventhslide::app
