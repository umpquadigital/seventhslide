#pragma once

// Where one kind of source's pictures and sound go: pages by tab
// (WebSources), cameras by device (LiveSources). Each keeps one, beside the
// renderers or receivers it runs, and tells it after every sync which sides
// show what.
//
// Pictures: every source's latest one is the previews' (``frames``). The
// outputs are given those of the sources on a Program now, and of those that
// have left one until the change their stack made then is over, since the
// outgoing side of that change still paints them (``output_frames``), and a
// moment longer, since the outputs are given the change itself only after the
// sources are told of it: a cut too must not paint the outgoing side without
// them. A source stopped meanwhile leaves its last picture there for that
// time. A
// source on a Preview alone is the previews' only, and the outputs are given
// their pictures again only when those change.
//
// Sound: each source's is on the mixer strip it is routed to (its stack's, or
// a cue strip while it is cued), moved there unbroken from where it was.

#include <seventhslide/render/source_frames.hpp>
#include <seventhslide/session/session.hpp>

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QPointer>

#include <map>
#include <memory>
#include <string>
#include <string_view>

class QTimer;

namespace seventhslide::audio {
class AudioSource;
class Mixer;
}
namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

class SourceRouting : public QObject {
    Q_OBJECT

public:
    /// ``kind``, the content kind ("web", "live"), names the pictures given to
    /// the output host and the type of sound the mixer files each source
    /// under. Sound plays on ``mixer``'s strips; null leaves it silent
    /// (tests). ``mixer`` must outlive this.
    SourceRouting(const session::Session& session,
                  audio::Mixer* mixer,
                  std::string_view kind);
    /// Takes every sound off the mixer: the sources must outlive this.
    ~SourceRouting() override;

    /// Where the pictures go; null detaches (tests, headless).
    void set_output_host(render::OutputWindowHost* host);

    /// The sources on a Program now, each with the stack it is on (one of
    /// them, for a source on several). One no longer here goes out with the
    /// change its stack makes now: call after the session has changed.
    void set_on_air(std::map<std::string, std::string, std::less<>> on_air);
    /// ``source``'s latest picture, and whether its signal is lost
    /// (``render::SourceFrame::lost``); a null picture of a source not lost
    /// forgets it. Given to the outputs at the next ``publish``.
    void set_picture(const std::string& source, QImage picture, bool lost = false);
    /// ``source`` stops (nothing shows it any more): its sound comes off the
    /// mixer, and its last picture stays on the outputs while it is still
    /// going out.
    void stop(const std::string& source);
    /// Put ``source``'s sound, ``sound``, on strip ``strip``, moving it there
    /// unbroken from where it is. Nothing with no sound or no mixer.
    void route_sound(const std::string& source, audio::AudioSource* sound, const std::string& strip);
    /// The mixer strip ``source``'s sound is on; empty when none.
    [[nodiscard]] std::string sound_strip(std::string_view source) const;
    /// ``runtimes``, what runs each source (a page's renderer, a device's
    /// receiver), become those ``shown`` names: one no longer shown stops
    /// (``stop``) and goes, and one missing is made by ``make(source, shown)``
    /// (null: none this time) and, once held, started by ``start(source,
    /// shown, runtime)``. True when one came or went.
    template<typename Runtime, typename Shown, typename Make, typename Start>
    bool keep_shown(std::map<std::string, std::unique_ptr<Runtime>, std::less<>>& runtimes,
                    const std::map<std::string, Shown, std::less<>>& shown,
                    Make make,
                    Start start)
    {
        bool changed = false;
        for (auto it = runtimes.begin(); it != runtimes.end();) {
            if (shown.contains(it->first)) {
                ++it;
                continue;
            }
            stop(it->first);
            it = runtimes.erase(it);
            changed = true;
        }
        for (const auto& [source, item] : shown) {
            if (runtimes.contains(source)) {
                continue;
            }
            auto runtime = make(source, item);
            if (!runtime) {
                continue;
            }
            auto& held = *runtimes.emplace(source, std::move(runtime)).first->second;
            start(source, item, held);
            changed = true;
        }
        return changed;
    }

    /// Work out what the outputs are given and let go of what has gone out
    /// with its change; hand it to the host when it changed, and announce
    /// ``framesChanged`` then or when ``moved`` (a picture, or a source,
    /// changed).
    void publish(bool moved);

    /// Every source's latest picture, live or cued: what the previews paint.
    [[nodiscard]] const render::SourceFrames& frames() const noexcept { return frames_; }
    /// ``source``'s latest picture; null while it has none.
    [[nodiscard]] QImage picture(std::string_view source) const;
    /// What the outputs are given: the pictures of the sources on a Program,
    /// and of those still going out with a change.
    [[nodiscard]] const render::SourceFrames& output_frames() const noexcept
    {
        return output_frames_;
    }

signals:
    /// A picture changed, a source started or stopped, or what the outputs
    /// are given changed.
    void framesChanged();

private:
    /// What the outputs show of ``frames_``: the sources on the air or still
    /// going out, and the last pictures of those stopped meanwhile. Lets go
    /// of what has gone out, and sets the timer for what goes next.
    [[nodiscard]] render::SourceFrames select();

    const session::Session& session_;
    audio::Mixer* mixer_ = nullptr;
    const std::string kind_;
    QPointer<render::OutputWindowHost> host_;
    render::SourceFrames frames_;
    render::SourceFrames output_frames_;
    /// By source: the stack it is on the air on.
    std::map<std::string, std::string, std::less<>> on_air_;
    /// How much longer than the change it went out with a source's picture
    /// stays on the outputs (a cut has no length of its own).
    static constexpr qint64 k_keep_last_picture_ms = 1000;
    /// By source: until when (``clock_``) it is still on the outputs.
    std::map<std::string, qint64, std::less<>> going_until_;
    /// The last pictures of sources stopped while going out.
    render::SourceFrames gone_;
    struct Placed {
        audio::AudioSource* sound = nullptr;
        std::string strip;
    };
    /// By source: its sound, and the strip it is on.
    std::map<std::string, Placed, std::less<>> placed_;
    QElapsedTimer clock_;
    /// Fires when the next of ``going_until_`` is due.
    QTimer* timer_ = nullptr;
};

} // namespace seventhslide::app
