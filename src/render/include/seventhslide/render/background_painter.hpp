#pragma once

// Scene background painter - color / image / video / transparent.
// Image + video use CSS ``background-size: cover`` + center.
// Seam: Qt Gui (QPainter / QImage).

#include "seventhslide/render/canvas_fit.hpp"
#include "seventhslide/render/paint_context.hpp"
#include "seventhslide/render/static_assets.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <QColor>
#include <QImage>
#include <QMutex>
#include <QWaitCondition>
#include <QPainter>
#include <QRectF>
#include <QSize>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace seventhslide::render {

/// The picture at ``path``, turned upright as its file says, scaled to fit in
/// ``box`` and never enlarged; null when it cannot be read. The box is held
/// against the picture as stored, before the turn, and one that does not say
/// its size is read at the size of the box.
[[nodiscard]] QImage read_scaled(const std::filesystem::path& path, const QSize& box);

/// Loads and caches ``/static/...`` images under the library media folder,
/// each decoded once, to ``set_edge``'s size at most. Past ``max_bytes`` the
/// pictures asked for longest ago are dropped, but never those in use
/// (``hold``): only then does it take more.
///
/// Thread-safe: a pool thread prefetches (``OutputSurfaces::prefetch_static_urls``) while the
/// presenters' compositor threads paint. A decode runs outside the lock, so a lookup of an image
/// already cached never waits behind one. A second request for an image being
/// decoded waits for that decode rather than repeating it.
class BackgroundImageCache {
public:
    /// Reads ``path`` scaled so its longest side is at most ``edge``, which
    /// is above 0. A null image means unreadable.
    using Decoder = std::function<QImage(const std::filesystem::path& path, int edge)>;

    /// ``decode`` defaults to ``read_scaled``; tests pass their own.
    explicit BackgroundImageCache(Decoder decode = {},
                                  std::size_t max_bytes = std::size_t{512} * 1024 * 1024);

    void set_static_root(std::filesystem::path root);

    /// The longest side a picture is decoded to until ``set_edge``.
    static constexpr int k_default_edge = 2560;

    /// Decode to ``edge``, which is above 0, from the next picture on. What is
    /// cached serves a smaller one than before; for a larger one every picture
    /// is decoded again.
    void set_edge(int edge);

    /// ``urls`` alone are in use from now on: never dropped to make room.
    void hold(std::set<std::string> urls);

    /// The image for ``url``: cached, or decoded and cached. Null when
    /// unavailable.
    [[nodiscard]] QImage get(std::string_view url);

    void clear();
    /// Pictures ``urls`` ("/static/<folder>/<name>") have arrived: those found
    /// missing are looked for again. True if anything asked for one of them
    /// without getting it, or may yet (a decode under way).
    bool forget_missing(const std::vector<std::string>& urls);
    /// How many times a picture asked for was missing or unreadable, ever.
    /// A paint that saw it move drew without one. Any thread.
    [[nodiscard]] std::uint64_t misses() const noexcept { return misses_.load(); }

private:
    struct Entry {
        /// The checked URL.
        std::string url;
        /// Null: the file is missing or unreadable.
        QImage image;

        /// A little beside the picture, so that missing files add up too.
        [[nodiscard]] std::size_t bytes() const
        {
            return static_cast<std::size_t>(image.sizeInBytes()) + 1024;
        }
    };

    /// What is cached for ``url``, touched as most recent and counted as a
    /// miss when it is null; nothing when it is not cached.
    [[nodiscard]] std::optional<QImage> cached_locked(const std::string& url);
    void insert_locked(const std::string& url, QImage image);
    void empty_locked();
    void evict_locked();
    /// ``url`` was asked for and is missing or unreadable.
    void missed_locked(const std::string& url);

    const Decoder decode_;
    const std::size_t max_bytes_;
    std::filesystem::path root_;
    int edge_ = k_default_edge;
    std::set<std::string> held_;
    std::atomic<std::uint64_t> misses_ = 0;
    mutable QMutex mutex_;
    QWaitCondition decoded_;
    std::list<Entry> lru_;
    /// The entries' ``bytes`` together.
    std::size_t bytes_ = 0;
    std::unordered_map<std::string, std::list<Entry>::iterator> index_;
    /// The URLs being decoded outside the lock.
    std::unordered_set<std::string> decoding_;
    /// The URLs found missing or unreadable since ``forget_missing`` was last
    /// told of them, whether or not still cached.
    std::unordered_set<std::string> missed_;
    /// Bumped whenever the cache is emptied, so a decode that started before
    /// (perhaps from the previous library's folder) is not published.
    std::uint64_t generation_ = 0;
};

/**
 * Paint ``bg`` into ``dest`` (already in painter coords).
 *
 * - ``color`` -> solid fill
 * - ``image`` -> cover-scaled image (transparent if load fails)
 * - ``video`` -> cover-scaled ``video_frame``; else solid ``color`` as poster
 * - ``transparent`` / other -> no fill
 *
 * Does not clear ``dest`` for transparent. Without ``ctx.cache`` an image
 * background paints nothing. A picture is one element of ``ctx.rasters``, so
 * it is scaled once per destination, not every frame; colour and video paint
 * live.
 */
void paint_background(QPainter& painter,
                      const scene::SceneBackground& bg,
                      const QRectF& dest,
                      const PaintContext& ctx = {},
                      const QImage* video_frame = nullptr);

/**
 * True when ``bg`` paints opaque pixels over the whole viewport, so layers
 * stacked underneath would be invisible.
 *
 * False for a transparent fill, a video that has neither a frame nor an
 * opaque poster, an image (it may carry alpha), a translucent color, and
 * any fit that is not exact. A no-op fill paints nothing, and leaves the
 * stacks showing.
 */
[[nodiscard]] bool background_hides_stacks(const scene::SceneBackground& bg,
                                           const CanvasFit& fit,
                                           const QImage* video_frame);

/// Cell size for a transparency grid that stays readable at thumb and stage sizes.
[[nodiscard]] int transparency_checkerboard_cell_px(int width, int height) noexcept;

/**
 * Paint a dark-UI transparency grid into ``dest``. ``cell_px`` <= 0 chooses
 * ``transparency_checkerboard_cell_px`` from ``dest`` size.
 */
void paint_transparency_checkerboard(QPainter& painter,
                                     const QRectF& dest,
                                     int cell_px = 0);

/**
 * Colour bars filling ``dest``, laid out after SMPTE's (EG 1): seven 75 %
 * bars over two thirds of the height, the reversed blue row under them, and
 * the -I, white, +Q and PLUGE row at the foot. Every band is a share of
 * ``dest``, so they fit an area of any size and shape. What a design preview
 * shows in a picture's or video's area, where the output's media will be.
 */
void paint_colour_bars(QPainter& painter, const QRectF& dest);

/// Composite ``src`` over a checkerboard (theme preview isolation surface).
[[nodiscard]] QImage composite_on_transparency_checkerboard(const QImage& src);

}  // namespace seventhslide::render
