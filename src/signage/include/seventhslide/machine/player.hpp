#pragma once

// What plays a signage machine's program on its screens (IPlayer): one show
// (app::ShowEngine) set up from the edition alone, its schedule played as Run
// schedule plays it (app::SchedulePlayer), its outputs sent where the
// edition says this machine sends them.
//
// The edition is all it reads: the program's outputs, themes and stacks
// (read-only: nothing on a machine changes them), its entries, the
// library's fonts it names, and this machine's destinations and sources.
// Its files are the edition's, laid out by their names in the library, so a
// picture is found where the library keeps it. An entry is ready when every
// file and font it uses is there, and a live source when this machine shows
// something for it: the source set for it here, or an NDI source or a stream
// itself (``signage/plan.hpp``). A live entry plays the source set for it.
//
// A new program takes the place of the one playing, all at once. With none,
// its screens show black.
//
// Seam: Qt Gui (the output host), the app's show.

#include "seventhslide/machine/machine.hpp"

#include "live_receiver.hpp"
#include "web_renderer.hpp"

#include <QObject>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace seventhslide::audio {
class AudioEngine;
}

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {
class PreviewResources;
class ShowEngine;
}  // namespace seventhslide::app

namespace seventhslide::machine {

/// ``entry`` as this machine plays it: a live source as the source set for
/// it here (``sources``, by the source's key), or as itself where it names
/// itself on any network (an NDI source, a stream). None for a live source
/// this machine has nothing to show for: it is not ready here.
[[nodiscard]] std::optional<model::SignageEntry> as_played_here(model::SignageEntry entry,
                                                                const std::map<std::string, nlohmann::json>& sources);

class Player final : public QObject, public IPlayer {
    Q_OBJECT
public:
    /// How web pages are drawn and live sources received.
    struct Factories {
        app::WebRendererFactory web;
        app::LiveReceiverFactory live;
    };

    /// Plays with ``previews`` and ``audio``, on ``host``'s destinations; all
    /// three outlive it.
    Player(app::PreviewResources& previews,
           audio::AudioEngine& audio,
           render::OutputWindowHost& host,
           Factories factories,
           QObject* parent = nullptr);
    ~Player() override;
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;
    Player(Player&&) = delete;
    Player& operator=(Player&&) = delete;

    [[nodiscard]] std::string play(const signage::EditionContent& content,
                                   const std::filesystem::path& media) override;
    void stop() override;

    /// The show playing; null for none.
    [[nodiscard]] app::ShowEngine* engine() noexcept;

private:
    struct Show;

    app::PreviewResources& previews_;
    audio::AudioEngine& audio_;
    render::OutputWindowHost& host_;
    Factories factories_;
    std::unique_ptr<Show> show_;
};

}  // namespace seventhslide::machine
