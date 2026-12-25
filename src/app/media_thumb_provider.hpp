#pragma once

// Scaled media thumbnails for library / controller galleries.
// Serves ``image://mediathumb/images/<percent-encoded-filename>`` and
// ``image://mediathumb/videos/...`` (a frame of the video).
// Prefers the thumbs on the disk under ``media/thumbs/``, so the first browse is
// cheap, and keeps the last ones drawn in memory.

#include "function_image_provider.hpp"
#include "image_lru_cache.hpp"
#include "open_library.hpp"

#include <QImage>

#include <filesystem>

namespace seventhslide::app {

class MediaThumbProvider final : public FunctionImageProvider {
public:
    /// Of the files of ``library``, whose media folder any thread can read. A
    /// thumb that cannot be made is a null image: a tile shows its glyph.
    explicit MediaThumbProvider(const OpenLibrary& library);

private:
    /// The thumb ``request`` names (``images/<name>``, ``videos/<name>``), at
    /// the size asked for (clamped); null when there is none.
    [[nodiscard]] QImage draw(const ImageRequest& request);
    /// ``path`` decoded to fit in ``box``, never enlarged.
    [[nodiscard]] QImage load_scaled(const std::filesystem::path& path, const QSize& box) const;

    const OpenLibrary& library_;
    ImageLruCache cache_{160};
};

} // namespace seventhslide::app
