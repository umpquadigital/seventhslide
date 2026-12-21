#pragma once

// What the operator works one show with: its live content, stacks, outputs,
// themes, destinations, previews, rundown and Audio Mixer. QML binds a show's
// panels to one (``show.live``, ``show.stacks``, ...).
//
// The console's controllers act on its ShowEngine's session and announce
// what changed; ``after_mutation`` is what follows: the engine follows what
// is live, the models reload, and the outputs are presented again. The
// console also keeps the show's output host in step with its outputs (which
// are open, their names, which are off) and keeps this computer's
// destinations for them under the show's store key.
//
// A second view of the show (the web remote) works it through
// ``run_in_view``.
//
// SessionFacade makes one for the library show and one for a second show
// while it is open. The library's tabs make content, and the console's live
// and rundown controllers play it or add it to the show's rundown
// (LibraryTabs).
//
// Seam: Qt Core + Qt Gui (the output host). Call on the GUI thread.

#include "schedule_controller.hpp"
#include "show_engine.hpp"

#include <QtQml/qqmlregistration.h>

#include <QObject>
#include <QString>
#include <QVariantList>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// The controllers are held by pointer, so this header names them only; moc
// still needs each one to register the properties below.
Q_MOC_INCLUDE("destinations_controller.hpp")
Q_MOC_INCLUDE("live_controller.hpp")
Q_MOC_INCLUDE("mixer_controller.hpp")
Q_MOC_INCLUDE("output_list_model.hpp")
Q_MOC_INCLUDE("output_preview_controller.hpp")
Q_MOC_INCLUDE("output_settings_controller.hpp")
Q_MOC_INCLUDE("rundown_controller.hpp")
Q_MOC_INCLUDE("side_view.hpp")
Q_MOC_INCLUDE("stack_controller.hpp")
Q_MOC_INCLUDE("theme_controller.hpp")

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

class BibleLibraryController;
class DestinationsController;
class FreeformLibraryController;
class LibraryController;
class LiveController;
class LiveLibraryController;
class MediaController;
class MixerController;
class OpenLibrary;
class OutputListModel;
class OutputPreviewController;
class OutputSettingsController;
class SectionController;
class PointerConfinement;
class RundownController;
class SideView;
class StackController;
class ThemeController;
class WebLibraryController;

/// The library's tabs, which turn its items into content a show plays or
/// adds to its rundown.
struct LibraryTabs {
    const LibraryController& library;
    const BibleLibraryController& bibles;
    FreeformLibraryController& freeform;
    const MediaController& media;
    const WebLibraryController& web;
    const LiveLibraryController& live;
};

class ShowConsole : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Each show has its console: session.libraryShow, session.shownShow")

    /// Every output, on or off (Settings, and anything that configures them).
    Q_PROPERTY(seventhslide::app::OutputListModel* outputs READ outputs CONSTANT)
    /// The outputs switched on: the operator's previews.
    Q_PROPERTY(seventhslide::app::OutputListModel* outputsOn READ outputsOn CONSTANT)
    /// What a well shows of the focused stack's Program, and moving within it
    /// (see side_view.hpp).
    Q_PROPERTY(seventhslide::app::SideView* program READ program CONSTANT)
    /// The same of its Preview, on a stack with one: what is cued.
    Q_PROPERTY(seventhslide::app::SideView* preview READ preview CONSTANT)
    /// Every output's theme library and its previews (see theme_controller.hpp).
    Q_PROPERTY(seventhslide::app::ThemeController* themes READ themes CONSTANT)
    /// Where each output paints: displays, NDI, cameras, Blackmagic
    /// (see destinations_controller.hpp).
    Q_PROPERTY(seventhslide::app::DestinationsController* destinations READ destinations CONSTANT)
    /// The rundown's rows, and every edit of them (see rundown_controller.hpp).
    Q_PROPERTY(seventhslide::app::RundownController* rundown READ rundown CONSTANT)
    /// Its sections played as a whole (see section_controller.hpp).
    Q_PROPERTY(seventhslide::app::SectionController* sections READ sections CONSTANT)
    /// A signage program's show: how each entry of its schedule plays, and
    /// Run schedule (see schedule_controller.hpp). Null for any other show.
    Q_PROPERTY(seventhslide::app::ScheduleController* schedule READ schedule CONSTANT)
    /// Stacks: the list, focus, send-to, blank / freeze, auto-advance
    /// (see stack_controller.hpp).
    Q_PROPERTY(seventhslide::app::StackController* stacks READ stacks CONSTANT)
    /// Create, rename, resize, reorder, delete outputs
    /// (see output_settings_controller.hpp).
    Q_PROPERTY(seventhslide::app::OutputSettingsController* outputSettings READ outputSettings CONSTANT)
    /// What goes live, and the outputs' blank / freeze (see live_controller.hpp).
    Q_PROPERTY(seventhslide::app::LiveController* live READ live CONSTANT)
    /// The operator's output previews (see output_preview_controller.hpp).
    Q_PROPERTY(seventhslide::app::OutputPreviewController* outputPreviews READ outputPreviews CONSTANT)
    /// The Audio Mixer: every stack's and output's level (see mixer_controller.hpp).
    Q_PROPERTY(seventhslide::app::MixerController* mixer READ mixer CONSTANT)
    /// What names the show in the image providers' URLs (``show=``): the
    /// library show's is ``library``.
    Q_PROPERTY(QString id READ id CONSTANT)
    /// The files what is live needs that are not here, as sync knows of them:
    /// ``MediaController::arrival`` with ``file``, its name, each. Empty when
    /// everything live is here.
    Q_PROPERTY(QVariantList liveArrivals READ liveArrivals NOTIFY liveArrivalsChanged)

public:
    /// The library show's ``id``.
    static constexpr auto k_library_id = "library";

    /// The console of ``engine``'s show, named ``id``. ``tabs`` make what it
    /// plays and adds; ``library`` holds this computer's stores and settings,
    /// and the media folder its themes keep their pictures in.
    ShowConsole(QString id,
                ShowEngine& engine,
                LibraryTabs tabs,
                OpenLibrary& library,
                QObject* parent = nullptr);
    ~ShowConsole() override;

    ShowConsole(const ShowConsole&) = delete;
    ShowConsole& operator=(const ShowConsole&) = delete;
    ShowConsole(ShowConsole&&) = delete;
    ShowConsole& operator=(ShowConsole&&) = delete;

    [[nodiscard]] QString id() const { return id_; }
    [[nodiscard]] ShowEngine& engine() noexcept { return engine_; }
    [[nodiscard]] const ShowEngine& engine() const noexcept { return engine_; }
    [[nodiscard]] session::Session& session() noexcept { return engine_.session(); }
    [[nodiscard]] const session::Session& session() const noexcept { return engine_.session(); }

    [[nodiscard]] OutputListModel* outputs() noexcept { return outputs_model_.get(); }
    [[nodiscard]] OutputListModel* outputsOn() noexcept { return outputs_on_model_.get(); }
    [[nodiscard]] SideView* program() noexcept { return program_.get(); }
    [[nodiscard]] const SideView* program() const noexcept { return program_.get(); }
    [[nodiscard]] SideView* preview() noexcept { return preview_.get(); }
    [[nodiscard]] const SideView* preview() const noexcept { return preview_.get(); }
    [[nodiscard]] ThemeController* themes() noexcept { return themes_.get(); }
    [[nodiscard]] const ThemeController* themes() const noexcept { return themes_.get(); }
    [[nodiscard]] DestinationsController* destinations() noexcept { return destinations_.get(); }
    [[nodiscard]] RundownController* rundown() noexcept { return rundown_.get(); }
    [[nodiscard]] const RundownController* rundown() const noexcept { return rundown_.get(); }
    [[nodiscard]] SectionController* sections() noexcept { return sections_.get(); }
    [[nodiscard]] ScheduleController* schedule() noexcept { return schedule_.get(); }
    [[nodiscard]] const ScheduleController* schedule() const noexcept { return schedule_.get(); }
    [[nodiscard]] StackController* stacks() noexcept { return stack_ctl_.get(); }
    [[nodiscard]] OutputSettingsController* outputSettings() noexcept { return output_settings_.get(); }
    [[nodiscard]] LiveController* live() noexcept { return live_.get(); }
    [[nodiscard]] const LiveController* live() const noexcept { return live_.get(); }
    [[nodiscard]] OutputPreviewController* outputPreviews() noexcept { return output_previews_.get(); }
    [[nodiscard]] MixerController* mixer() noexcept { return &engine_.mixer(); }
    [[nodiscard]] PlaybackController* playback() noexcept { return &engine_.playback(); }
    [[nodiscard]] WebSources* web_sources() noexcept { return &engine_.web_sources(); }
    [[nodiscard]] LiveSources* live_sources() noexcept { return &engine_.live_sources(); }
    [[nodiscard]] QVariantList liveArrivals() const { return live_arrivals_; }
    [[nodiscard]] int preview_revision() const noexcept { return preview_revision_; }
    [[nodiscard]] bool has_build() const noexcept { return session().has_build(); }
    /// First output on's name (controller / default preview target).
    [[nodiscard]] QString primary_output_name() const;

    /// The show is program ``program_id``'s: make its schedule, which plays
    /// what is live here and follows what happens in the show. Once, before
    /// anything shows the console.
    ScheduleController& open_schedule(std::int64_t program_id, ScheduleController::Sources sources);

    /// What holds the pointer on a web page worked from this console's wells
    /// (the operator window's); null leaves it free.
    void set_pointer_confinement(PointerConfinement* confinement) noexcept
    {
        pointer_confinement_ = confinement;
    }
    [[nodiscard]] PointerConfinement* pointer_confinement() const noexcept
    {
        return pointer_confinement_;
    }

    /// The show's output host (null for none): the engine presents to it,
    /// and the destinations, output settings and previews work its
    /// destinations. A host destroyed while held is let go of.
    void set_output_host(render::OutputWindowHost* host);
    /// Open the destinations kept for the show's outputs from now on
    /// (``ShowEngine::set_audience_outputs_enabled``), and open them.
    void set_audience_outputs_enabled(bool on);

    /// Live content or the rundown changed: the engine follows what is live,
    /// the models that follow it reload (``rebuild_models``: rows may have
    /// come or gone, not only moved), the stack controller refreshes, and the
    /// outputs are presented again. Every controller's liveChanged lands
    /// here.
    void after_mutation(bool rebuild_models);
    /// Run ``fn`` for a second view of the show (the web remote) whose own
    /// stack tab is ``view_stack`` (empty: the console's). While it runs,
    /// commands that act on "the focused stack" act on that tab, and content
    /// it sends live moves that tab, not the console's. The console's focus is
    /// put back and its views are refreshed once ``fn`` returns.
    void run_in_view(std::string& view_stack, const std::function<void()>& fn);

    /// Switch off, in the session, the outputs this computer keeps off for
    /// the show.
    void load_outputs_off();
    /// The show's outputs changed in its setup elsewhere (by sync): read
    /// them again, with what this computer keeps off, and follow them. Held
    /// here and written back whole, they are read again before any save.
    void reload_outputs();
    /// The outputs were edited in place and saved: rebuild what is live.
    void rebuild_after_outputs_edited();
    /// Tell the output host every output's display name, by id, and whether
    /// each is open or on a screen to the models that list them.
    void sync_output_host_state();
    /// Hand the output host the destinations this computer keeps for the
    /// show. Nothing without a store or a key to keep them under.
    void load_output_destinations();
    /// Open every destination kept on, once audience outputs are enabled.
    /// False, and nothing opens, before then or with no host.
    bool restore_output_windows();

signals:
    /// Live content or session state changed. Every mutation emits it; the
    /// narrower signals below also fire alone for focus, playback, frames and stacks.
    void sessionChanged();
    /// The focused stack changed, or its content did. Properties describing the
    /// controller's view (mode, line cursor, gallery kind) notify on this.
    void focusedStackChanged();
    /// A take traded the focused stack's Program and Preview (on this
    /// computer or from the web remote). Comes before the sides' lines are
    /// reloaded and before the focusedStackChanged that shows them traded.
    /// The sides already answer for what they now hold; only the views on
    /// them (where their lists stand) are still as they were. The
    /// Controller's wells trade those, so each lands where the other was.
    void focusedSidesSwapping();
    /// Video or audio position / duration / play state. Fires on every
    /// playback tick (about 30 Hz while anything plays), on focus switches,
    /// and after any mutation (it follows ``sessionChanged``). Kept apart from
    /// ``sessionChanged`` so playback does not re-run every binding.
    void mediaStateChanged();
    /// A new content or background video frame was published (every video tick).
    /// Only the frame images changed: the scene frames did not.
    void videoFrameChanged();
    /// A web page live drew a new picture (LiveWebItem follows it).
    void webFrameChanged();
    /// A live source sent a new picture (LiveSourceItem follows it).
    void liveSourceFrameChanged();
    /// Emitted on every present pass (mutations, clock ticks, seeks), once the
    /// destinations - the output cards' previews among them - have the frames.
    void framesChanged();
    /// A newer preview image is available under the same provider URLs.
    void previewRevisionChanged();
    void liveArrivalsChanged();
    /// A controller failed with no return value to carry the reason.
    void errorOccurred(const QString& message);

private:
    /// Connect what each controller announces to what follows from it.
    void wire_controllers();
    /// Connect what a well's side follows (focus, media, the clock, pages,
    /// sources) and what it announces.
    void wire_side(SideView& side);
    /// Each side a well shows: the Program's, then the Preview's.
    [[nodiscard]] std::array<SideView*, 2> sides() noexcept
    {
        return {program_.get(), preview_.get()};
    }
    /// Keep ``host`` (null for none) here and in every controller that works
    /// it, so none is left holding one that has gone.
    void hand_out_output_host(render::OutputWindowHost* host);
    /// An output was switched on or off: close or open what it paints to,
    /// and refresh what lists the outputs on.
    void apply_outputs_on();
    /// Store the host's destinations under the show's store key.
    void save_output_destinations();
    /// End a ``run_in_view``: hand the console its focus back, then announce.
    void leave_view();
    void bump_preview_revision();
    /// Work out ``liveArrivals`` again, telling only if it changed.
    void follow_live_arrivals();

    const QString id_;
    ShowEngine& engine_;
    const MediaController& media_;
    OpenLibrary& library_;

    std::unique_ptr<OutputListModel> outputs_model_;
    std::unique_ptr<OutputListModel> outputs_on_model_;
    std::unique_ptr<SideView> program_;
    std::unique_ptr<SideView> preview_;
    std::unique_ptr<ThemeController> themes_;
    std::unique_ptr<DestinationsController> destinations_;
    std::unique_ptr<StackController> stack_ctl_;
    std::unique_ptr<OutputSettingsController> output_settings_;
    std::unique_ptr<LiveController> live_;
    std::unique_ptr<OutputPreviewController> output_previews_;
    std::unique_ptr<RundownController> rundown_;
    std::unique_ptr<SectionController> sections_;
    /// After everything it plays through.
    std::unique_ptr<ScheduleController> schedule_;

    render::OutputWindowHost* host_ = nullptr;
    PointerConfinement* pointer_confinement_ = nullptr;
    int preview_revision_ = 0;
    QVariantList live_arrivals_;

    /// Set while ``run_in_view`` runs a command for another view.
    struct ViewScope {
        std::string* view_stack = nullptr;
        /// The focus the command started on (the view's tab).
        std::string entered;
        /// The console's own focus, put back afterwards.
        std::string console;
        /// The console's tab had something live or cued when the view entered.
        bool console_held = false;
        /// after_mutation calls held back until the console has its focus.
        bool pending = false;
        bool rebuild = false;
    };
    std::optional<ViewScope> view_scope_;
    /// The stacks a take traded the sides of (once per take) since
    /// after_mutation last announced; it says so for the focused one's.
    std::vector<std::string> swapped_stacks_;
};

}  // namespace seventhslide::app
