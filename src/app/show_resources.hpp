#pragma once

// What a show draws and plays with, from wherever its content is kept.
//
// A show (ShowEngine) paints its outputs with the fonts, text measurer and
// image cache every preview shares, finds the files it plays under a media
// folder, and draws web pages and receives live sources the way this program
// was started with. None of that is the show's own: two shows running side by
// side share it, and a show never reaches the library for it.
//
// LibraryResources (library_resources.hpp) is the open library's.
//
// Seam: Qt Core. Call on the GUI thread.

#include "live_receiver.hpp"
#include "web_renderer.hpp"

#include <filesystem>
#include <string_view>

namespace seventhslide::app {

class PreviewResources;

class IShowResources {
public:
    IShowResources() = default;
    virtual ~IShowResources() = default;
    IShowResources(const IShowResources&) = delete;
    IShowResources& operator=(const IShowResources&) = delete;
    IShowResources(IShowResources&&) = delete;
    IShowResources& operator=(IShowResources&&) = delete;

    /// The fonts, text measurer, image cache and theme revision every show
    /// and preview draws with.
    [[nodiscard]] virtual PreviewResources& previews() noexcept = 0;
    /// The folder the files a show plays are under (``images/``,
    /// ``videos/`` beneath it); empty with none.
    [[nodiscard]] virtual std::filesystem::path media_root() const = 0;
    /// Absolute path of ``filename`` under ``subdir`` of the media folder, or
    /// empty when it is not there (``OpenLibrary::resolve_media_path``).
    [[nodiscard]] virtual std::filesystem::path resolve_media_path(std::string_view subdir,
                                                                   std::string_view filename) const = 0;
    /// How web pages are drawn; empty draws them as black plates.
    [[nodiscard]] virtual WebRendererFactory web_renderer_factory() const = 0;
    /// How live sources are received.
    [[nodiscard]] virtual LiveReceiverFactory live_receiver_factory() const = 0;
};

}  // namespace seventhslide::app
