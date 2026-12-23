#pragma once

// SessionRemoteBridge - IRemoteBridge over SessionFacade.
//
// This is the only place src/remote's contract meets the operator session. The
// remote library never links src/app, so every capability the web remote has
// arrives through here and nowhere else.

#include "show_events.hpp"

#include <seventhslide/remote/remote_bridge.hpp>

#include <QCoreApplication>
#include <QObject>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace seventhslide::session {
class StackRuntime;
}

namespace seventhslide::app {

class SessionFacade;
class SideView;

class MediaThumbProvider;

class SessionRemoteBridge final : public remote::IRemoteBridge {
    // The bridge's own refusals, which a phone shows as they are, are
    // translated as the console's are.
    Q_DECLARE_TR_FUNCTIONS(SessionRemoteBridge)

public:
    explicit SessionRemoteBridge(SessionFacade& facade) noexcept;
    ~SessionRemoteBridge() override;

    void settle(remote::View& view) const override;
    [[nodiscard]] nlohmann::json section(remote::Section s,
                                         const remote::View& view) const override;
    [[nodiscard]] remote::CommandResult invoke(remote::Command command,
                                               const nlohmann::json& args,
                                               remote::View& view) override;
    [[nodiscard]] std::optional<nlohmann::json> library_page(
        const remote::LibraryQuery& q) const override;
    [[nodiscard]] std::string glyph_sprite() const override;
    [[nodiscard]] remote::PendingThumb thumb(const remote::ThumbRequest& r) const override;

    // The library show's events (ShowEventFeed), apart from IRemoteBridge,
    // which the server only reads from.
    /// The library show's keys, as events compare them.
    [[nodiscard]] ShowKeys show_keys() const;
    /// ``event``'s data as the show is now, records named by uid; null for
    /// one about a stack that is gone, which is then not sent.
    [[nodiscard]] nlohmann::json event_data(const ShowEvent& event) const;

    /// A web page or a live source has drawn a new picture: a side's
    /// pictureRevision moves while one is on it
    /// (RemoteController calls this at most four times a second).
    void note_source_frame() noexcept { ++source_frames_; }

    /// How long a read of the Live tab keeps sources looked for: the client
    /// reads it again well within it while its tab shows.
    static constexpr std::chrono::milliseconds k_live_lease{5000};

private:
    /// The stack ``view`` shows: its tab. When that was left with nothing
    /// live or cued, and the view is not ``exact``, the frontmost stack that
    /// has something (``Session::frontmost_holding``), as the console moves
    /// after a clear.
    [[nodiscard]] std::string shown_stack(const remote::View& view) const;
    /// The primary output's id; empty with no outputs.
    [[nodiscard]] std::string primary_output_id() const;
    [[nodiscard]] nlohmann::json section_for(remote::Section s) const;
    [[nodiscard]] remote::CommandResult invoke_command(remote::Command command,
                                                       const nlohmann::json& args);
    /// ``invoke_command`` for ``service.*``, ``section.*`` and ``rundown.*``
    /// (session_remote_bridge_services.cpp).
    [[nodiscard]] remote::CommandResult invoke_service_command(remote::Command command,
                                                               const nlohmann::json& args);
    /// ``invoke_command`` for a song's own words and details, the library's
    /// and a rundown item's (session_remote_bridge_songs.cpp).
    [[nodiscard]] remote::CommandResult invoke_song_command(remote::Command command,
                                                            const nlohmann::json& args);
    /// ``invoke_command`` for the library's web pages, read and changed
    /// (session_remote_bridge_web_pages.cpp).
    [[nodiscard]] remote::CommandResult invoke_web_page_command(remote::Command command,
                                                                const nlohmann::json& args);
    /// ``invoke_command`` for a strip of the Audio Mixer
    /// (session_remote_bridge_mixer.cpp).
    [[nodiscard]] remote::CommandResult invoke_mixer_command(remote::Command command,
                                                             const nlohmann::json& args);
    /// ``invoke_command`` for turning an output, a destination or Live on and off
    /// (session_remote_bridge_outputs.cpp).
    [[nodiscard]] remote::CommandResult invoke_setup_command(remote::Command command,
                                                             const nlohmann::json& args);
    [[nodiscard]] nlohmann::json section_show() const;
    [[nodiscard]] nlohmann::json section_stacks() const;
    [[nodiscard]] nlohmann::json section_outputs() const;
    /// (session_remote_bridge_outputs.cpp)
    [[nodiscard]] nlohmann::json section_destinations() const;
    [[nodiscard]] nlohmann::json section_rundown() const;
    [[nodiscard]] nlohmann::json section_auto_advance() const;
    /// (session_remote_bridge_mixer.cpp)
    [[nodiscard]] nlohmann::json section_mixer() const;

    // One side of the tab's stack, as the program sections have what is live
    // and the preview ones what is cued. ``st`` is the side's runtime: null
    // for a Preview the stack does not have.
    /// What it holds and where it is: cursor, show text, media, page, source.
    [[nodiscard]] nlohmann::json side_state(SideView& side,
                                            const session::StackRuntime* st) const;
    /// The words of the slide ``ahead`` after the one the primary output
    /// shows, and its label; null for none.
    [[nodiscard]] nlohmann::json slide_text(const SideView& side,
                                            const session::StackRuntime* st,
                                            int ahead) const;
    /// Its line map.
    [[nodiscard]] nlohmann::json side_lines(const SideView& side,
                                            const session::StackRuntime* st) const;
    /// Its image playlist.
    [[nodiscard]] static nlohmann::json side_images(const session::StackRuntime* st);

    SessionFacade& facade_;
    /// Counts note_source_frame.
    std::uint64_t source_frames_ = 0;
    /// Reuses the operator UI's provider, which already knows about the on-disk
    /// JPEG pyramids written at import time. Owned rather than function-static
    /// so it cannot outlive, or be bound to, the wrong facade.
    std::unique_ptr<MediaThumbProvider> media_thumbs_;
};

} // namespace seventhslide::app
