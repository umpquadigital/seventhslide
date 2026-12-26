#pragma once

// The open library's resources for its shows (IShowResources): its media
// folder, the previews' fonts and caches, the web renderers main() hands in,
// and the live receivers.
//
// SessionFacade owns one. Every show it runs, the library's and any other,
// draws and plays through it.
//
// Seam: Qt Core. Call on the GUI thread.

#include "show_resources.hpp"

#include <utility>

namespace seventhslide::app {

class OpenLibrary;

class LibraryResources final : public IShowResources {
public:
    LibraryResources(const OpenLibrary& library, PreviewResources& previews);

    [[nodiscard]] PreviewResources& previews() noexcept override { return previews_; }
    [[nodiscard]] std::filesystem::path media_root() const override;
    [[nodiscard]] std::filesystem::path resolve_media_path(std::string_view subdir,
                                                           std::string_view filename) const override;
    [[nodiscard]] WebRendererFactory web_renderer_factory() const override { return web_; }
    [[nodiscard]] LiveReceiverFactory live_receiver_factory() const override { return live_; }

    /// Draw web pages with ``factory`` from now on (none until main() hands
    /// one in).
    void set_web_renderer_factory(WebRendererFactory factory) { web_ = std::move(factory); }
    /// Receive live sources with ``factory`` from now on (the app's own
    /// until then).
    void set_live_receiver_factory(LiveReceiverFactory factory) { live_ = std::move(factory); }

private:
    const OpenLibrary& library_;
    PreviewResources& previews_;
    WebRendererFactory web_;
    LiveReceiverFactory live_;
};

}  // namespace seventhslide::app
