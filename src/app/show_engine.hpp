#pragma once

// One show playing: its session, what plays it and where its frames go.
//
// A show is one session with its own outputs, stacks, themes and rundown.
// The engine owns the session and everything that follows what is live on
// it: the video and audio players (PlaybackController), the web pages
// (WebSources), the live sources (LiveSources), the strips of its Audio
// Mixer (MixerController), and its stacks' auto-advance (AdvanceTimer). It
// composes every output and presents the frames
// to its output host: the present pass, queued once however many changes ask
// for it, and the clock that recomposes the outputs showing a clock. A step of
// its auto-advance that moves what is live is followed and presented here.
//
// The engine needs no operator: a show can play with nothing to work it. The
// operator works a show through its ShowConsole (show_console.hpp).
//
// The show that plays on this computer's outputs has the AudioEngine's own
// mixer, and is handed the audience output host. Any other show runs beside
// it without reaching a screen, a device or a sound output: its mixer is
// Listen only (``Sound::ListenOnly``), added to the AudioEngine while the
// show runs, and its host is a preview-only one.
//
// SessionFacade owns the library show's, and one for a second show while it
// is open.
//
// Seam: Qt Core + Qt Gui (the output host). Call on the GUI thread.

#include "show_resources.hpp"
#include "show_setup.hpp"

#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/session/session.hpp>

#include <nlohmann/json_fwd.hpp>

#include <QObject>
#include <QPointer>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

class QTimer;

namespace seventhslide::audio {
class AudioEngine;
class Mixer;
}  // namespace seventhslide::audio

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

class AdvanceTimer;
class LiveSources;
class MixerController;
class PlaybackController;
class WebSources;

class ShowEngine : public QObject {
    Q_OBJECT

public:
    /// Where the show's sound goes.
    enum class Sound {
        /// The AudioEngine's own mixer: to the outputs' destinations, and
        /// Listen.
        Outputs,
        /// A mixer of its own, heard on Listen alone.
        ListenOnly,
    };

    /// A show set up by ``setup``, playing with ``resources`` and sounding
    /// through ``audio`` as ``sound`` says. All three must outlive it.
    ShowEngine(IShowResources& resources,
               IShowSetup& setup,
               audio::AudioEngine& audio,
               Sound sound,
               QObject* parent = nullptr);
    /// Lets go of the output host, and takes a Listen-only mixer off the
    /// AudioEngine.
    ~ShowEngine() override;

    ShowEngine(const ShowEngine&) = delete;
    ShowEngine& operator=(const ShowEngine&) = delete;
    ShowEngine(ShowEngine&&) = delete;
    ShowEngine& operator=(ShowEngine&&) = delete;

    [[nodiscard]] session::Session& session() noexcept { return session_; }
    [[nodiscard]] const session::Session& session() const noexcept { return session_; }
    [[nodiscard]] IShowSetup& setup() noexcept { return setup_; }
    [[nodiscard]] const IShowSetup& setup() const noexcept { return setup_; }
    [[nodiscard]] IShowResources& resources() noexcept { return resources_; }
    [[nodiscard]] MixerController& mixer() noexcept { return *mixer_; }
    [[nodiscard]] PlaybackController& playback() noexcept { return *playback_; }
    [[nodiscard]] const PlaybackController& playback() const noexcept { return *playback_; }
    [[nodiscard]] WebSources& web_sources() noexcept { return *web_sources_; }
    [[nodiscard]] LiveSources& live_sources() noexcept { return *live_sources_; }
    /// When its advancing stacks step. The engine follows and presents each
    /// step that moves what is live; whatever works the show hears the steps
    /// and tells it what came in otherwise.
    [[nodiscard]] AdvanceTimer& advance() noexcept { return *advance_; }
    [[nodiscard]] audio::Mixer& audio_mixer() noexcept;

    /// Where the frames go; null for nowhere. The players, pages and
    /// sources hand it their pictures, and its destinations send the
    /// outputs' mixes. The one held before is let go of first; one destroyed
    /// while held is forgotten.
    void set_output_host(render::OutputWindowHost* host);
    [[nodiscard]] render::OutputWindowHost* output_host() const noexcept;
    /// Open the host's destinations once asked to (``restore_destinations``);
    /// until then they are kept, not opened.
    void set_audience_outputs_enabled(bool on) noexcept { audience_outputs_enabled_ = on; }
    [[nodiscard]] bool audience_outputs_enabled() const noexcept
    {
        return audience_outputs_enabled_;
    }
    /// Open every destination the host keeps on and present to them. False,
    /// and nothing opens, before audience outputs are enabled or with no
    /// host.
    bool restore_destinations();
    /// Tell the host which outputs the session has off.
    void push_outputs_off();
    /// Give the host every output's display name, by id.
    void push_output_names();
    /// The media folder moved: the host finds the pictures it paints under
    /// the new one.
    void media_root_changed();
    /// Draw pages and receive sources with the resources' factories now.
    void follow_factories();

    /// What is live changed: the mixer, the players, the pages and the
    /// sources follow it.
    void follow_live();
    /// Present on the next turn of the event loop, once however often asked.
    void queue_present();
    /// Compose every output and present the frames now.
    void present();
    /// Take everything off every stack and stop what played it.
    void clear();

    /// Something is live or cued, on any stack.
    [[nodiscard]] bool anything_live() const;
    /// What stack ``stack_id``'s Program plays is not showing: a video or
    /// sound whose file is not open, a web page that has not drawn or could
    /// not load, a live source that sends no picture. False for what has
    /// nothing to wait for (a slide, a picture).
    [[nodiscard]] bool program_in_trouble(std::string_view stack_id) const;
    /// The Freeform documents live or cued on any stack.
    [[nodiscard]] std::vector<nlohmann::json> live_freeform_documents() const;
    /// The library files what is live paints or plays, by path under the media
    /// folder ("images/<name>"): what every output shows now, every picture of
    /// an image folder, the video or sound, and every slide of a Freeform item.
    [[nodiscard]] std::set<std::string> live_media() const;

signals:
    /// Frames were presented (a pass, or a clock tick's), once the
    /// destinations - the operator's previews among them - have them.
    void framesChanged();
    /// A pass composed every output again, after ``framesChanged``.
    void composed();

private:
    /// Hand ``presented_frames_`` to the destinations (the operator's
    /// previews draw from theirs), then run the clock tick while any output
    /// shows a clock. ``every_output``: the pass composed every output, so
    /// what any output showed before it is gone; otherwise it composed only
    /// some.
    void publish_frames(bool every_output);
    /// Warm the image slides either side of the live one, so moving to them
    /// does not hitch on a full decode.
    void prefetch_neighbour_images();
    void on_clock_tick();
    /// Hand ``host`` (null for none) to everything here that draws to it.
    void hand_out_output_host(render::OutputWindowHost* host);

    IShowResources& resources_;
    IShowSetup& setup_;
    audio::AudioEngine& audio_;
    /// A Listen-only show's own; null for the AudioEngine's.
    std::unique_ptr<audio::Mixer> own_mixer_;
    session::Session session_;
    /// Before the players and pages, whose sounds are its sources and go
    /// first.
    std::unique_ptr<MixerController> mixer_;
    std::unique_ptr<PlaybackController> playback_;
    std::unique_ptr<WebSources> web_sources_;
    std::unique_ptr<LiveSources> live_sources_;
    std::unique_ptr<AdvanceTimer> advance_;

    QPointer<render::OutputWindowHost> host_;
    bool audience_outputs_enabled_ = false;
    QTimer* clock_tick_ = nullptr;
    bool present_queued_ = false;
    /// Frames composed by the present pass in flight, for the destinations.
    std::vector<scene::SharedSceneFrame> presented_frames_;
    /// What each output shows, by output id: the frames of the last full
    /// pass, and the clock ticks' since.
    std::map<std::string, scene::SharedSceneFrame, std::less<>> shown_frames_;
};

}  // namespace seventhslide::app
