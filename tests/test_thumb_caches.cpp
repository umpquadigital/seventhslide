// On-disk thumbnail caches for library images and Freeform decks.
//
// Both are persistent caches, so the interesting behaviour is not "does it make
// a JPEG" but "does it know when the one on disk is stale". They answer that
// question two different ways - media compares mtimes against the source, while
// freeform writes a stamp of the preview key, theme revision and fonts - and a cache
// that wrongly reports fresh serves the operator a picture of the old slide
// until someone clears the folder by hand.

#include "file_test_helpers.hpp"
#include "file_time_string.hpp"
#include "fixture_files.hpp"
#include "pixel_compare.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <catch2/catch_test_macros.hpp>

#include "test_temp_dir.hpp"

#include "freeform_thumb_cache.hpp"
#include "freeform_thumb_provider.hpp"
#include "function_image_provider.hpp"
#include "image_lru_cache.hpp"
#include "media_thumb_cache.hpp"
#include "media_thumb_provider.hpp"
#include "media_thumb_warmer.hpp"
#include "open_library.hpp"
#include "parallel_image_provider.hpp"
#include "requested_size.hpp"
#include "theme_thumb_cache.hpp"
#include "thumb_jobs.hpp"
#include "video_frame.hpp"

#include <seventhslide/fonts/font_registry.hpp>
#include <seventhslide/freeform/own_media.hpp>

#include <QColor>
#include <QImage>
#include <QObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickTextureFactory>
#include <QSemaphore>
#include <QString>
#include <QTest>
#include <QThreadPool>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

using namespace seventhslide::app;

using seventhslide::db::MediaKind;
using seventhslide::fonts::FontIndex;
using seventhslide::fonts::FontRegistry;
using seventhslide::test::copy_video;
using seventhslide::test::fixtures_dir;
using seventhslide::test::nearly_rgb;
using seventhslide::test::TempDir;
using seventhslide::test::write_file;

namespace {


/// A real on-disk PNG, since the cache decodes through QImageReader.
fs::path write_source_image(const fs::path& dir, const std::string& name, int w, int h)
{
    seventhslide::test::ensure_qt_application();
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(QColor(20, 90, 160));
    const fs::path out = dir / name;
    fs::create_directories(dir);
    REQUIRE(img.save(QString::fromStdString(out.string()), "PNG"));
    return out;
}

/// A tile's stamp of ``families`` as ``fonts`` draws them now.
std::string tile_fonts(const FontRegistry& fonts, const std::set<std::string>& families)
{
    return freeform_thumb_fonts(families, fonts.drawn_with(families).key);
}

/// Store ``image`` as item ``id``'s tile, over whatever is there now.
bool store_tile(const fs::path& root, std::int64_t id, std::string_view key,
                std::string_view theme, std::string_view fonts, const QImage& image)
{
    return write_freeform_thumbs_unless_changed(root, id, freeform_thumb_stamp(root, id), key,
                                                theme, fonts, image);
}

/// ``family``'s one face, its file at ``path``.
FontIndex one_family(const std::string& family, const fs::path& path)
{
    FontIndex index;
    index[family] = {{.path = path}};
    return index;
}

/// Push a file's mtime into the past so freshness comparisons are decidable.
void age_by(const fs::path& p, std::chrono::seconds seconds)
{
    std::error_code ec;
    const auto now = fs::last_write_time(p, ec);
    REQUIRE_FALSE(ec);
    fs::last_write_time(p, now - seconds, ec);
    REQUIRE_FALSE(ec);
}

} // namespace

// --- media tiers ---------------------------------------------------------

TEST_CASE("media_thumb_tier_for_request picks the smallest covering tier", "[app][thumbs]")
{
    // Serving a 512px file to a 64px grid cell is the waste this exists to
    // avoid; serving a 160px file to a 500px cell is the blur.
    REQUIRE(media_thumb_tier_for_request(1, 1) == k_media_thumb_tier_sm);
    REQUIRE(media_thumb_tier_for_request(160, 160) == k_media_thumb_tier_sm);
    REQUIRE(media_thumb_tier_for_request(161, 100) == k_media_thumb_tier_md);
    REQUIRE(media_thumb_tier_for_request(320, 320) == k_media_thumb_tier_md);
    REQUIRE(media_thumb_tier_for_request(321, 1) == k_media_thumb_tier_lg);
    REQUIRE(media_thumb_tier_for_request(512, 512) == k_media_thumb_tier_lg);

    // Past the largest tier there is nothing bigger to choose.
    REQUIRE(media_thumb_tier_for_request(4096, 4096) == k_media_thumb_tier_lg);

    // The longest edge decides, whichever axis it is on.
    REQUIRE(media_thumb_tier_for_request(500, 10) == k_media_thumb_tier_lg);
    REQUIRE(media_thumb_tier_for_request(10, 500) == k_media_thumb_tier_lg);

    // Degenerate requests floor at the smallest tier rather than returning 0.
    REQUIRE(media_thumb_tier_for_request(0, 0) == k_media_thumb_tier_sm);
    REQUIRE(media_thumb_tier_for_request(-100, -100) == k_media_thumb_tier_sm);
}

TEST_CASE("media_thumb_path lays out thumbs by tier and stem", "[app][thumbs]")
{
    const fs::path root = "/media";

    REQUIRE(media_thumb_path(root, "photo.png", 320)
            == root / "thumbs" / "320" / "photo.jpg");
    // The extension is always .jpg regardless of the source format.
    REQUIRE(media_thumb_path(root, "photo.JPEG", 160)
            == root / "thumbs" / "160" / "photo.jpg");
    REQUIRE(media_thumb_path(root, "two.dots.png", 512)
            == root / "thumbs" / "512" / "two.dots.jpg");

    // No media folder means no cache location, not a path relative to the cwd.
    REQUIRE(media_thumb_path({}, "photo.png", 320).empty());

    // A filename that is only dots has no usable stem.
    REQUIRE(media_thumb_path(root, ".", 320).empty());
    REQUIRE(media_thumb_path(root, "..", 320).empty());
}

TEST_CASE("media_thumb_path keeps a directory-laden name inside the cache", "[app][thumbs]")
{
    // Filenames arrive from the database and, through the remote's thumb route,
    // from a URL. Only the leaf's stem is used, so a name carrying separators
    // cannot walk the thumb write out of the media folder.
    const fs::path root = "/media";
    const fs::path expected = root / "thumbs" / "320" / "passwd.jpg";

    REQUIRE(media_thumb_path(root, "../../etc/passwd", 320) == expected);
    REQUIRE(media_thumb_path(root, "/etc/passwd", 320) == expected);
    REQUIRE(media_thumb_path(root, "a/b/c/passwd.png", 320) == expected);
}

// --- media generation and staleness --------------------------------------

TEST_CASE("ensure_media_thumb writes, reuses, and regenerates", "[app][thumbs]")
{
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const fs::path source = write_source_image(tmp.path / "media", "pic.png", 800, 600);

    const fs::path dest = media_thumb_path(root, "pic.png", k_media_thumb_tier_md);
    REQUIRE_FALSE(fs::exists(dest));

    REQUIRE(ensure_media_thumb(root, source, "pic.png", k_media_thumb_tier_md));
    REQUIRE(fs::is_regular_file(dest));

    // The thumb is a real JPEG, scaled so its longest edge fits the tier.
    QImage written(QString::fromStdString(dest.string()));
    REQUIRE_FALSE(written.isNull());
    // 800x600 at 320 -> 320x240: aspect is preserved, not letterboxed.
    REQUIRE(written.width() == k_media_thumb_tier_md);
    REQUIRE(written.height() == 240);

    // A second call with an up-to-date thumb must not rewrite the file.
    const auto stamp = fs::last_write_time(dest);
    REQUIRE(ensure_media_thumb(root, source, "pic.png", k_media_thumb_tier_md));
    REQUIRE(fs::last_write_time(dest) == stamp);

    // Re-importing an image under the same name makes the source newer than the
    // thumb. This is the case that decides whether the operator sees the new
    // picture or the old one.
    age_by(dest, std::chrono::seconds(120));
    const auto aged = fs::last_write_time(dest);
    REQUIRE(aged < fs::last_write_time(source));

    REQUIRE(ensure_media_thumb(root, source, "pic.png", k_media_thumb_tier_md));
    // The thumb was rewritten, and is once again at least as new as its source.
    REQUIRE(fs::last_write_time(dest) > aged);
    REQUIRE(fs::last_write_time(dest) >= fs::last_write_time(source));
}

TEST_CASE("ensure_media_thumb refuses bad input", "[app][thumbs]")
{
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const fs::path source = write_source_image(tmp.path / "media", "pic.png", 40, 40);

    REQUIRE_FALSE(ensure_media_thumb({}, source, "pic.png", 320));
    REQUIRE_FALSE(ensure_media_thumb(root, source, "pic.png", 0));

    // A row pointing at a file that has since been deleted must fail cleanly
    // rather than write a zero-byte thumb that then looks fresh forever.
    REQUIRE_FALSE(ensure_media_thumb(root, tmp.path / "gone.png", "gone.png", 320));
    REQUIRE_FALSE(fs::exists(media_thumb_path(root, "gone.png", 320)));
}

TEST_CASE("ensure_media_thumbs_all_tiers writes every tier once", "[app][thumbs]")
{
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const fs::path source = write_source_image(tmp.path / "media", "wide.png", 1200, 400);

    REQUIRE(ensure_media_thumbs_all_tiers(root, source, "wide.png"));

    for (const int tier : k_media_thumb_tiers) {
        INFO("tier " << tier);
        const fs::path dest = media_thumb_path(root, "wide.png", tier);
        REQUIRE(fs::is_regular_file(dest));
        QImage img(QString::fromStdString(dest.string()));
        REQUIRE_FALSE(img.isNull());
        REQUIRE(std::max(img.width(), img.height()) <= tier);
    }

    // All fresh: the fast path leaves the files alone.
    const auto stamp = fs::last_write_time(media_thumb_path(root, "wide.png",
                                                            k_media_thumb_tier_sm));
    REQUIRE(ensure_media_thumbs_all_tiers(root, source, "wide.png"));
    REQUIRE(fs::last_write_time(media_thumb_path(root, "wide.png",
                                                 k_media_thumb_tier_sm))
            == stamp);

    // A partial cache is repaired rather than left half-written.
    fs::remove(media_thumb_path(root, "wide.png", k_media_thumb_tier_md));
    REQUIRE(ensure_media_thumbs_all_tiers(root, source, "wide.png"));
    REQUIRE(fs::is_regular_file(media_thumb_path(root, "wide.png",
                                                 k_media_thumb_tier_md)));
}

TEST_CASE("remove_thumbs clears every tier and tolerates absence", "[app][thumbs]")
{
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const fs::path source = write_source_image(tmp.path / "media", "gone.png", 200, 200);

    REQUIRE(ensure_media_thumbs_all_tiers(root, source, "gone.png"));
    remove_thumbs(root, MediaKind::Image, "gone.png");

    for (const int tier : k_media_thumb_tiers) {
        INFO("tier " << tier);
        REQUIRE_FALSE(fs::exists(media_thumb_path(root, "gone.png", tier)));
    }

    // Deleting an image whose thumbs were never generated is not an error.
    REQUIRE_NOTHROW(remove_thumbs(root, MediaKind::Image, "never-existed.png"));
    REQUIRE_NOTHROW(remove_thumbs({}, MediaKind::Image, "gone.png"));
}

TEST_CASE("A library image has larger tiers, made only when asked for", "[app][thumbs]")
{
    CHECK(image_thumb_tier_for_request(160, 90) == k_media_thumb_tier_sm);
    CHECK(image_thumb_tier_for_request(512, 288) == k_media_thumb_tier_lg);
    CHECK(image_thumb_tier_for_request(513, 288) == 1024);
    CHECK(image_thumb_tier_for_request(576, 1025) == 1920);
    CHECK(image_thumb_tier_for_request(8000, 4500) == 1920);
    CHECK(clamp_thumb_request(QSize(1600, 900)).width() == k_media_thumb_tier_lg);
    CHECK(clamp_image_thumb_request(QSize(1600, 900)) == QSize(1600, 900));

    const TempDir tmp;
    const fs::path root = tmp.path / "media";
    const fs::path source = write_source_image(root / "images", "wide.png", 2400, 1350);
    REQUIRE(ensure_media_thumbs_all_tiers(root, source, "wide.png"));
    for (const int tier : k_image_large_tiers) {
        CHECK_FALSE(fs::exists(media_thumb_path(root, "wide.png", tier)));
    }

    OpenLibrary library;
    library.set_media_root(root);
    MediaThumbProvider provider(library);
    const auto drawn = [&](const QString& id, const QSize& asked) {
        QSize size;
        return provider.requestImage(id, &size, asked).size();
    };
    CHECK(drawn(QStringLiteral("images/wide.png"), QSize(1000, 1000)).width() == 1000);
    CHECK(fs::exists(media_thumb_path(root, "wide.png", 1024)));
    CHECK_FALSE(fs::exists(media_thumb_path(root, "wide.png", 1920)));
    // No larger than the largest tier, whatever is asked.
    const int widest = drawn(QStringLiteral("images/wide.png"), QSize(8192, 8192)).width();
    CHECK(widest > 1024);
    CHECK(widest <= 1920);
    CHECK(fs::exists(media_thumb_path(root, "wide.png", 1920)));

    remove_thumbs(root, MediaKind::Image, "wide.png");
    for (const int tier : k_image_large_tiers) {
        CHECK_FALSE(fs::exists(media_thumb_path(root, "wide.png", tier)));
    }
}

TEST_CASE("The media thumb provider finds a file by the name its address holds", "[app][thumbs]")
{
    const TempDir tmp;
    const fs::path root = tmp.path / "media";
    OpenLibrary library;
    library.set_media_root(root);
    MediaThumbProvider provider(library);
    const auto drawn = [&](const QString& id) {
        QSize size;
        return provider.requestImage(id, &size, QSize(100, 100)).size();
    };
    const auto encoded = [](const std::string& name) {
        return QString::fromUtf8(QUrl::toPercentEncoding(QString::fromStdString(name)));
    };

    SECTION("whatever characters it has, its folder written in any case")
    {
        const std::string name = "50% off, really #1.png";
        write_source_image(root / "images", name, 60, 40);
        CHECK(drawn(QStringLiteral("images/") + encoded(name)) == QSize(60, 40));
        CHECK(drawn(QStringLiteral("Images/") + encoded(name) + QStringLiteral("?v=1")) == QSize(60, 40));
    }

    SECTION("a Freeform's own file by its URL")
    {
        const seventhslide::freeform::OwnMedia own{.owner = "0123abcd", .name = "lake.png"};
        const auto path = seventhslide::freeform::own_media_path(root, own);
        write_source_image(path.parent_path(), own.name, 60, 40);
        write_source_image(root / "images", own.name, 30, 30);
        CHECK(drawn(QStringLiteral("images/") + encoded(seventhslide::freeform::own_media_url(own)))
              == QSize(60, 40));
    }

    SECTION("another library's file of the same name, asked for by its own query")
    {
        write_source_image(root / "images", "a.png", 60, 40);
        CHECK(drawn(QStringLiteral("images/a.png?v=1")) == QSize(60, 40));
        const fs::path other = tmp.path / "other";
        write_source_image(other / "images", "a.png", 30, 30);
        library.set_media_root(other);
        CHECK(drawn(QStringLiteral("images/a.png?v=2")) == QSize(30, 30));
    }

    SECTION("and nothing for an address with no folder")
    {
        CHECK(drawn(QStringLiteral("a.png")).isEmpty());
        CHECK(drawn(QStringLiteral("images/")).isEmpty());
    }
}

// --- video thumbs --------------------------------------------------------

TEST_CASE("grab_video_frame decodes a frame at its display size", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();

    // Already smaller than the edge asked for: not scaled up.
    const QImage full = grab_video_frame(fixtures_dir("video") / "solid_3366cc_64x36_20s.mp4", 512);
    REQUIRE_FALSE(full.isNull());
    REQUIRE(full.size() == QSize(64, 36));
    REQUIRE(nearly_rgb(full.pixel(32, 18), 0x33, 0x66, 0xcc));

    // Scaled so the longest edge fits, shape kept.
    const QImage small = grab_video_frame(fixtures_dir("video") / "solid_3366cc_64x36.mp4", 32);
    REQUIRE(small.size() == QSize(32, 18));
    REQUIRE(nearly_rgb(small.pixel(16, 9), 0x33, 0x66, 0xcc));
}

TEST_CASE("grab_video_frame is null for a file with no picture", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    REQUIRE(grab_video_frame(tmp.path / "missing.mp4", 512).isNull());

    write_file(tmp.path / "junk.mp4", "not a video");
    REQUIRE(grab_video_frame(tmp.path / "junk.mp4", 512).isNull());
    REQUIRE(grab_video_frame(fixtures_dir("video") / "solid_3366cc_64x36.mp4", 0).isNull());
}

TEST_CASE("video_thumb_path keeps the whole filename apart from image thumbs", "[app][thumbs]")
{
    const fs::path root = "/media";
    REQUIRE(video_thumb_path(root, "clip.mp4", 320)
            == root / "thumbs" / "videos" / "320" / "clip.mp4.jpg");
    // clip.mp4, clip.mov and an image clip.png each have their own.
    REQUIRE(video_thumb_path(root, "clip.mov", 320) != video_thumb_path(root, "clip.mp4", 320));
    REQUIRE(video_thumb_path(root, "clip.mp4", 320) != media_thumb_path(root, "clip.png", 320));
    // Only the leaf, so a name with separators stays inside the cache.
    REQUIRE(video_thumb_path(root, "../../etc/passwd", 320)
            == root / "thumbs" / "videos" / "320" / "passwd.jpg");

    REQUIRE(video_thumb_path({}, "clip.mp4", 320).empty());
    REQUIRE(video_thumb_path(root, "..", 320).empty());
}

TEST_CASE("ensure_video_thumbs writes every tier from one frame, then removes them",
          "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const fs::path source = root / "videos" / "clip.mp4";
    copy_video("solid_3366cc_64x36_20s.mp4", source);

    REQUIRE(ensure_video_thumbs(root, source, "clip.mp4"));
    for (const int tier : k_media_thumb_tiers) {
        INFO("tier " << tier);
        const QImage img(QString::fromStdString(video_thumb_path(root, "clip.mp4", tier).string()));
        REQUIRE_FALSE(img.isNull());
        REQUIRE(nearly_rgb(img.pixel(img.width() / 2, img.height() / 2), 0x33, 0x66, 0xcc));
    }

    // Fresh: left alone.
    const fs::path sm = video_thumb_path(root, "clip.mp4", k_media_thumb_tier_sm);
    const auto stamp = fs::last_write_time(sm);
    REQUIRE(ensure_video_thumbs(root, source, "clip.mp4"));
    REQUIRE(fs::last_write_time(sm) == stamp);

    // The video replaced: the thumbs are made again.
    age_by(sm, std::chrono::seconds(120));
    const auto aged = fs::last_write_time(sm);
    REQUIRE(ensure_video_thumbs(root, source, "clip.mp4"));
    REQUIRE(fs::last_write_time(sm) > aged);

    // Removing a video's thumbs leaves an image's of the same stem alone.
    const fs::path pic = write_source_image(root / "images", "clip.png", 80, 60);
    REQUIRE(ensure_media_thumbs_all_tiers(root, pic, "clip.png"));
    remove_thumbs(root, MediaKind::Video, "clip.mp4");
    for (const int tier : k_media_thumb_tiers) {
        INFO("tier " << tier);
        REQUIRE_FALSE(fs::exists(video_thumb_path(root, "clip.mp4", tier)));
        REQUIRE(fs::exists(media_thumb_path(root, "clip.png", tier)));
    }
}

TEST_CASE("ensure_video_thumbs fails cleanly for a file with no picture", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const fs::path source = root / "videos" / "junk.mp4";
    write_file(source, "not a video");
    REQUIRE_FALSE(ensure_video_thumbs(root, source, "junk.mp4"));
    // Nothing written that could later look fresh.
    REQUIRE_FALSE(fs::exists(video_thumb_path(root, "junk.mp4", k_media_thumb_tier_sm)));
    REQUIRE_FALSE(ensure_video_thumbs(root, root / "videos" / "gone.mp4", "gone.mp4"));
}

TEST_CASE("A canceled batch of thumbnails starts no more files, and the next batch runs",
          "[app][thumbs]")
{
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    // Large enough that they are not all made before the cancel.
    constexpr int k_images = 24;
    std::vector<std::string> names;
    for (int i = 0; i < k_images; ++i) {
        names.push_back("old_" + std::to_string(i) + ".png");
        write_source_image(root / "images", names.back(), 1600, 1600);
    }
    write_source_image(root / "images", "new.png", 80, 60);
    const auto made = [&] {
        return std::ranges::count_if(names, [&](const std::string& name) {
            return fs::exists(media_thumb_path(root, name, k_media_thumb_tier_lg));
        });
    };

    OpenLibrary library;
    library.set_media_root(root);
    std::ptrdiff_t before = 0;
    {
        MediaThumbWarmer warmer(library);
        warmer.warm(MediaKind::Image, names);
        warmer.cancel();
        before = made();
        warmer.warm(MediaKind::Image, {"new.png"});
        REQUIRE(seventhslide::test::wait_until(
            [&] { return fs::exists(media_thumb_path(root, "new.png", k_media_thumb_tier_lg)); }));
    }
    // At most four were being made, a thread each.
    CHECK(made() <= before + 4);
}

// --- freeform stamps -----------------------------------------------------

TEST_CASE("freeform_thumb_path is keyed by id and tier", "[app][thumbs]")
{
    const fs::path root = "/media";
    REQUIRE(freeform_thumb_path(root, 42, 320)
            == root / "thumbs" / "freeform" / "320" / "42.jpg");

    REQUIRE(freeform_thumb_path({}, 42, 320).empty());
    REQUIRE(freeform_thumb_path(root, -1, 320).empty());
    REQUIRE(freeform_thumb_path(root, 42, 0).empty());
}

TEST_CASE("freeform thumbs are stamped by preview key and theme revision", "[app][thumbs]")
{
    // Freeform slides are rendered, not read from disk, so there is no source
    // mtime to compare. The stamp is the whole freshness mechanism: edit the
    // deck (new preview key) or restyle the theme (new revision) and every tier
    // must be considered stale.
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const FontRegistry fonts;
    const auto tile = tile_fonts(fonts, {});

    QImage rendered(640, 360, QImage::Format_RGB32);
    rendered.fill(QColor(200, 40, 40));

    REQUIRE_FALSE(freeform_thumb_fresh(root, 7, "key-a", "t1", fonts));

    REQUIRE(store_tile(root, 7, "key-a", "t1", tile, rendered));
    REQUIRE(freeform_thumb_fresh(root, 7, "key-a", "t1", fonts));

    // A different deck revision invalidates.
    REQUIRE_FALSE(freeform_thumb_fresh(root, 7, "key-b", "t1", fonts));
    // So does a theme change under the same deck.
    REQUIRE_FALSE(freeform_thumb_fresh(root, 7, "key-a", "t2", fonts));
    // And another item's id is simply not cached.
    REQUIRE_FALSE(freeform_thumb_fresh(root, 8, "key-a", "t1", fonts));

    for (const int tier : k_media_thumb_tiers) {
        INFO("tier " << tier);
        REQUIRE(fs::is_regular_file(freeform_thumb_path(root, 7, tier)));
        const QImage loaded(QString::fromStdString(freeform_thumb_path(root, 7, tier).string()));
        REQUIRE_FALSE(loaded.isNull());
        REQUIRE(std::max(loaded.width(), loaded.height()) <= tier);
    }

    // A missing tier makes the whole entry stale, even with a matching stamp -
    // otherwise the gallery would ask for a file that is not there.
    fs::remove(freeform_thumb_path(root, 7, k_media_thumb_tier_md));
    REQUIRE_FALSE(freeform_thumb_fresh(root, 7, "key-a", "t1", fonts));
    // Each size is read from the tier that covers it.
    CHECK(load_freeform_thumb_fitted(root, 7, QSize(320, 180)).isNull());
    CHECK(load_freeform_thumb_fitted(root, 7, QSize(160, 90)).size() == QSize(160, 90));

    REQUIRE(store_tile(root, 7, "key-a", "t1", tile, rendered));
    REQUIRE(freeform_thumb_fresh(root, 7, "key-a", "t1", fonts));

    // A tier that cannot be written leaves no stamp: the old one would call
    // the stale or missing tier current.
    const auto md = freeform_thumb_path(root, 7, k_media_thumb_tier_md);
    fs::remove(md);
    fs::create_directories(md);
    REQUIRE_FALSE(store_tile(root, 7, "key-a", "t1", tile, rendered));
    fs::remove(md);
    REQUIRE(write_thumb_jpeg(rendered, k_media_thumb_tier_md, md));
    REQUIRE_FALSE(freeform_thumb_fresh(root, 7, "key-a", "t1", fonts));

    REQUIRE(store_tile(root, 7, "key-a", "t1", tile, rendered));
    REQUIRE(freeform_thumb_fresh(root, 7, "key-a", "t1", fonts));
    remove_freeform_thumbs(root, 7);
    REQUIRE_FALSE(freeform_thumb_fresh(root, 7, "key-a", "t1", fonts));
    REQUIRE_NOTHROW(remove_freeform_thumbs(root, 999));
}

TEST_CASE("A tile painted from what the disk held is stored only while it still holds it",
          "[app][thumbs]")
{
    // A worker paints a stale tile from a document read on the GUI thread. If
    // anything stored a tile in between, the worker's picture is the older one
    // (or a duplicate) and must not replace it.
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const FontRegistry fonts;
    const auto tile = tile_fonts(fonts, {});
    QImage old_pic(640, 360, QImage::Format_RGB32);
    old_pic.fill(QColor(200, 40, 40));
    QImage new_pic(640, 360, QImage::Format_RGB32);
    new_pic.fill(QColor(40, 40, 200));

    SECTION("nothing on disk, nothing stored since: stored")
    {
        const auto seen = freeform_thumb_stamp(root, 7);
        CHECK_FALSE(seen.has_value());
        CHECK(write_freeform_thumbs_unless_changed(root, 7, seen, "key-a", "t1", tile, old_pic));
        CHECK(freeform_thumb_fresh(root, 7, "key-a", "t1", fonts));
    }

    SECTION("a stale stamp, unchanged since: replaced")
    {
        REQUIRE(store_tile(root, 7, "key-a", "t1", tile, old_pic));
        const auto seen = freeform_thumb_stamp(root, 7);
        REQUIRE(seen.has_value());
        CHECK(write_freeform_thumbs_unless_changed(root, 7, seen, "key-b", "t1", tile, new_pic));
        CHECK(freeform_thumb_fresh(root, 7, "key-b", "t1", fonts));
    }

    SECTION("a save stored a newer tile since: kept")
    {
        REQUIRE(store_tile(root, 7, "key-a", "t1", tile, old_pic));
        const auto seen = freeform_thumb_stamp(root, 7);
        REQUIRE(store_tile(root, 7, "key-b", "t1", tile, new_pic));  // the save
        CHECK_FALSE(write_freeform_thumbs_unless_changed(root, 7, seen, "key-a", "t1", tile, old_pic));
        CHECK(freeform_thumb_fresh(root, 7, "key-b", "t1", fonts));
        const QImage kept = load_freeform_thumb_fitted(root, 7, QSize(512, 288));
        REQUIRE_FALSE(kept.isNull());
        CHECK(QColor(kept.pixel(kept.width() / 2, kept.height() / 2)).blue() > 150);
    }

    SECTION("the item was removed since: nothing comes back")
    {
        REQUIRE(store_tile(root, 7, "key-a", "t1", tile, old_pic));
        const auto seen = freeform_thumb_stamp(root, 7);
        remove_freeform_thumbs(root, 7);
        CHECK_FALSE(write_freeform_thumbs_unless_changed(root, 7, seen, "key-b", "t1", tile, new_pic));
        CHECK_FALSE(fs::exists(freeform_thumb_path(root, 7, k_media_thumb_tier_lg)));
    }
}

TEST_CASE("A null image is not stored as a Freeform tile", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    const FontRegistry fonts;
    const auto tile = tile_fonts(fonts, {});

    REQUIRE_FALSE(store_tile(root, 1, "k", "t0", tile, QImage()));

    // A failed render must leave no stamp behind, or the empty result would be
    // treated as cached.
    REQUIRE_FALSE(freeform_thumb_fresh(root, 1, "k", "t0", fonts));

    QImage ok(10, 10, QImage::Format_RGB32);
    ok.fill(Qt::white);
    REQUIRE_FALSE(store_tile(root, -1, "k", "t0", tile, ok));
    REQUIRE_FALSE(store_tile({}, 1, "k", "t0", tile, ok));
}

TEST_CASE("A tile drawn without its font is stale once the font comes, and not for another",
          "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    write_file(tmp.path / "wide.ttf", "wide");
    write_file(tmp.path / "plain.ttf", "plain");
    QImage rendered(640, 360, QImage::Format_RGB32);
    rendered.fill(QColor(200, 40, 40));

    // Drawn while the library has no font of the family it names: the stand-in.
    FontRegistry fonts;
    const std::set<std::string> families{"ssfixture wide", "liberation sans"};
    REQUIRE(store_tile(root, 7, "key", "t1", tile_fonts(fonts, families), rendered));
    CHECK(freeform_thumb_fresh(root, 7, "key", "t1", fonts));

    // Another family comes: the tile is as it was.
    fonts.set_library_fonts(one_family("ssfixture plain", tmp.path / "plain.ttf"));
    CHECK(freeform_thumb_fresh(root, 7, "key", "t1", fonts));

    // Its own comes: it is drawn again.
    auto both = one_family("ssfixture plain", tmp.path / "plain.ttf");
    both.merge(one_family("ssfixture wide", tmp.path / "wide.ttf"));
    fonts.set_library_fonts(both);
    CHECK_FALSE(freeform_thumb_fresh(root, 7, "key", "t1", fonts));
    REQUIRE(store_tile(root, 7, "key", "t1", tile_fonts(fonts, families), rendered));
    CHECK(freeform_thumb_fresh(root, 7, "key", "t1", fonts));

    // And again once it goes.
    fonts.set_library_fonts(one_family("ssfixture plain", tmp.path / "plain.ttf"));
    CHECK_FALSE(freeform_thumb_fresh(root, 7, "key", "t1", fonts));
}

TEST_CASE("A tile drawn while its font's file was not here is not kept as current",
          "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const fs::path root = tmp.path / "media";
    QImage rendered(640, 360, QImage::Format_RGB32);
    rendered.fill(QColor(200, 40, 40));

    // The library's row came ahead of its file.
    FontRegistry fonts;
    fonts.set_library_fonts(one_family("ssfixture wide", tmp.path / "wide.ttf"));
    const std::set<std::string> families{"ssfixture wide"};
    REQUIRE(store_tile(root, 7, "key", "t1", tile_fonts(fonts, families), rendered));
    CHECK_FALSE(freeform_thumb_fresh(root, 7, "key", "t1", fonts));

    // The file comes: the tile is drawn again.
    write_file(tmp.path / "wide.ttf", "wide");
    fonts.files_arrived();
    CHECK_FALSE(freeform_thumb_fresh(root, 7, "key", "t1", fonts));
    REQUIRE(store_tile(root, 7, "key", "t1", tile_fonts(fonts, families), rendered));
    CHECK(freeform_thumb_fresh(root, 7, "key", "t1", fonts));
}

TEST_CASE("A thumb's fonts are the families its documents name and the default",
          "[app][thumbs]")
{
    const nlohmann::json doc = {
        {"objects", {{{"font_family", "SSFixture Wide"}, {"text", "a <font=Gotham>b</font>"}}}}};
    const nlohmann::json output = {{"themes", {{{"style", {{"font_family", "Lato"}}}}}}};
    CHECK(thumb_font_families({&doc, &output})
          == std::set<std::string>{"gotham", "lato", "liberation sans", "ssfixture wide"});
    CHECK(thumb_font_families({}) == std::set<std::string>{"liberation sans"});
    // A follow-lines body's line fonts are drawn too.
    const nlohmann::json lines = {
        {"song", {{{"body", {{"active_line", {{"family", "Lobster Two"}}}}}}}}};
    CHECK(thumb_font_families({&lines}).contains("lobster two"));
}

TEST_CASE("load_freeform_thumb_fitted answers null for a miss", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    REQUIRE(load_freeform_thumb_fitted(tmp.path / "media", 1234, QSize(320, 180)).isNull());
    REQUIRE(load_freeform_thumb_fitted({}, 1234, QSize(320, 180)).isNull());
}

TEST_CASE("The Freeform thumb provider hands on the URL's stamp key and themes",
          "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    qint64 got_id = -1;
    QString got_key;
    QString got_themes;
    FreeformThumbProvider provider(
        [&](qint64 id, const QSize& size, const QString& key, const QString& themes) {
            got_id = id;
            got_key = key;
            got_themes = themes;
            QImage img(size, QImage::Format_RGB32);
            img.fill(Qt::white);
            return img;
        });
    QSize size;
    const QImage img =
        provider.requestImage(QStringLiteral("42?k=deck%401920x1080&t=0a1b"), &size, QSize(64, 36));
    REQUIRE_FALSE(img.isNull());
    CHECK(got_id == 42);
    CHECK(got_key == QStringLiteral("deck@1920x1080"));
    CHECK(got_themes == QStringLiteral("0a1b"));
}

namespace {

ThemeThumbView thumb_view(int width = 320)
{
    return {.context = 0,
            .canvas_width = 1920,
            .canvas_height = 1080,
            .output_name = "Main",
            .size = QSize(width, width * 9 / 16)};
}

}  // namespace

TEST_CASE("theme_thumb_identity changes with whatever the thumb shows", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const nlohmann::json style = {{"background_color", "#112233"}};
    const auto base = theme_thumb_identity(style, thumb_view(), tmp.path);
    REQUIRE_FALSE(base.empty());

    SECTION("the same theme asked for again names the same thumb")
    {
        CHECK(theme_thumb_identity(style, thumb_view(), tmp.path) == base);
    }

    SECTION("its style")
    {
        const nlohmann::json edited = {{"background_color", "#445566"}};
        CHECK(theme_thumb_identity(edited, thumb_view(), tmp.path) != base);
    }

    SECTION("its size and canvas")
    {
        CHECK(theme_thumb_identity(style, thumb_view(160), tmp.path) != base);
        auto portrait = thumb_view();
        portrait.canvas_width = 1080;
        portrait.canvas_height = 1920;
        CHECK(theme_thumb_identity(style, portrait, tmp.path) != base);
    }

    SECTION("painted on nothing rather than the checkerboard")
    {
        auto plain = thumb_view();
        plain.checkerboard = false;
        CHECK(theme_thumb_identity(style, plain, tmp.path) != base);
    }

    SECTION("what its fonts are drawn with")
    {
        auto drawn = thumb_view();
        drawn.fonts = "0123456789abcdef";
        CHECK(theme_thumb_identity(style, drawn, tmp.path) != base);
    }

    SECTION("a picture replaced under the same name")
    {
        const auto picture = tmp.path / "theme_backgrounds" / "a.jpg";
        write_file(picture, "first");
        const nlohmann::json pictured = {{"background_image", "/static/theme_backgrounds/a.jpg"}};
        const auto first = theme_thumb_identity(pictured, thumb_view(), tmp.path);
        write_file(picture, "a longer second");
        CHECK(theme_thumb_identity(pictured, thumb_view(), tmp.path) != first);
    }
}

TEST_CASE("theme_thumb_stored_size paints a request at its tier, keeping its shape",
          "[app][thumbs]")
{
    CHECK(theme_thumb_stored_size(QSize(160, 90)) == QSize(160, 90));
    CHECK(theme_thumb_stored_size(QSize(200, 113)) == QSize(320, 180));
    CHECK(theme_thumb_stored_size(QSize(400, 225)) == QSize(512, 288));
    // Another shape keeps its own.
    CHECK(theme_thumb_stored_size(QSize(200, 200)) == QSize(320, 320));
    // Every width a gallery card can take, its height rounded, is one thumb per
    // tier: resizing the window paints nothing new.
    for (int width = 161; width <= 512; ++width) {
        const int height = static_cast<int>(std::lround(width * 9.0 / 16.0));
        INFO(width << "x" << height);
        CHECK(theme_thumb_stored_size(QSize(width, height))
              == (width <= 320 ? QSize(320, 180) : QSize(512, 288)));
    }
    // The Freeform editor's backdrop is too large to keep.
    CHECK_FALSE(theme_thumb_stored_size(QSize(960, 540)).has_value());
    CHECK_FALSE(theme_thumb_stored_size(QSize()).has_value());

    // A gallery asks for a size stored as it is, whatever the canvas, so what
    // is made ahead of it is what it shows.
    CHECK(gallery_thumb_size(1920, 1080, 1.0) == QSize(320, 180));
    CHECK(gallery_thumb_size(1920, 1080, 2.0) == QSize(512, 288));
    CHECK(gallery_thumb_size(1080, 1920, 1.0) == QSize(288, 512));
    for (const QSize canvas : {QSize(1366, 768), QSize(1024, 768), QSize(3840, 400), QSize(0, 0)}) {
        for (const double ratio : {1.0, 1.5, 2.0}) {
            const QSize size = gallery_thumb_size(canvas.width(), canvas.height(), ratio);
            CAPTURE(canvas.width(), ratio, size.width(), size.height());
            CHECK(theme_thumb_stored_size(size) == size);
        }
    }
}

TEST_CASE("A stored theme thumb loads at the size asked for", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    TempDir tmp;
    const auto path = theme_thumb_path(tmp.path, "abc", QSize(320, 180));
    CHECK(path == media_thumbs_dir(tmp.path) / "themes" / "320" / "abc.jpg");
    CHECK(load_theme_thumb(path, QSize(200, 113)).isNull());

    QImage img(320, 180, QImage::Format_RGB32);
    img.fill(QColor(20, 90, 160));
    REQUIRE(write_thumb_jpeg(img, 320, path));
    CHECK(load_theme_thumb(path, QSize(200, 113)).size() == QSize(200, 113));
    CHECK(load_theme_thumb(path, QSize(320, 180)).size() == QSize(320, 180));

    // A hit counts as use, so pruning spares it.
    const auto long_ago = fs::file_time_type::clock::now() - std::chrono::hours(24 * 365);
    fs::last_write_time(path, long_ago);
    REQUIRE_FALSE(load_theme_thumb(path, QSize(320, 180)).isNull());
    CHECK(fs::last_write_time(path) > long_ago);

    // A file that cannot be read is a miss, so the thumb is painted again.
    write_file(path, "not a jpeg");
    CHECK(load_theme_thumb(path, QSize(200, 113)).isNull());
}

TEST_CASE("prune_theme_thumbs keeps the most recently written", "[app][thumbs]")
{
    TempDir tmp;
    CHECK_NOTHROW(prune_theme_thumbs(tmp.path, 1));  // nothing there yet

    const auto dir = media_thumbs_dir(tmp.path) / "themes" / "320";
    const auto now = fs::file_time_type::clock::now();
    for (int i = 0; i < 4; ++i) {
        const auto file = dir / (std::to_string(i) + ".jpg");
        write_file(file, "x");
        fs::last_write_time(file, now - std::chrono::hours(i));
    }

    prune_theme_thumbs(tmp.path, 4);
    CHECK(fs::exists(dir / "3.jpg"));

    prune_theme_thumbs(tmp.path, 2);
    CHECK(fs::exists(dir / "0.jpg"));
    CHECK(fs::exists(dir / "1.jpg"));
    CHECK_FALSE(fs::exists(dir / "2.jpg"));
    CHECK_FALSE(fs::exists(dir / "3.jpg"));
}

TEST_CASE("A thumb's picture is decoded just large enough to cover it", "[app][thumbs]")
{
    TempDir tmp;
    const QSize paint(320, 180);
    const auto decoded = [&](int w, int h) {
        const auto file = write_source_image(tmp.path, "picture.png", w, h);
        return decode_theme_thumb_picture(file, paint).size();
    };
    CHECK(decoded(5184, 3456) == QSize(320, 213));
    // Shapes far from the box's still cover it, so nothing is stretched.
    CHECK(decoded(1000, 4000) == QSize(320, 1280));
    CHECK(decoded(5000, 1000) == QSize(900, 180));
    // Never enlarged.
    CHECK(decoded(64, 64) == QSize(64, 64));
    CHECK(decode_theme_thumb_picture(tmp.path / "gone.png", paint).isNull());
}

TEST_CASE("An image provider hands its function the request read once", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    ImageRequest got;
    FunctionImageProvider provider([&](const ImageRequest& request) {
        got = request;
        QImage img(request.requested, QImage::Format_RGB32);
        img.fill(Qt::white);
        return img;
    });
    QSize size;
    const QString id = QStringLiteral("out%20main?slide=2&show=a%26b");
    const QImage img = provider.requestImage(id, &size, QSize(64, 36));
    REQUIRE_FALSE(img.isNull());
    CHECK(size == QSize(64, 36));
    CHECK(got.path == QStringLiteral("out main"));
    CHECK(got.query.queryItemValue(QStringLiteral("slide")) == QStringLiteral("2"));
    CHECK(got.query.queryItemValue(QStringLiteral("show"), QUrl::FullyDecoded)
          == QStringLiteral("a&b"));
    CHECK(got.id == id);
    CHECK(got.requested == QSize(64, 36));

    (void)provider.requestImage(QStringLiteral("plain"), &size, QSize());
    CHECK(got.path == QStringLiteral("plain"));
    CHECK(got.query.isEmpty());
}

TEST_CASE("An image provider paints its placeholder where nothing is drawn", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    const auto nothing = [](const ImageRequest&) { return QImage(); };

    SECTION("in its size and its well's colour")
    {
        FunctionImageProvider provider(
            nothing, FunctionImageProvider::Placeholder{
                         .size = [](const QSize& requested) { return requested * 2; },
                         .colour = k_thumb_well_dark});
        QSize size;
        const QImage img = provider.requestImage(QStringLiteral("1"), &size, QSize(8, 4));
        REQUIRE(img.size() == QSize(16, 8));
        CHECK(size == QSize(16, 8));
        CHECK(img.pixel(0, 0) == k_thumb_well_dark);
        CHECK(img.pixel(15, 7) == k_thumb_well_dark);
    }

    SECTION("and a null image without one, leaving the size it was given")
    {
        FunctionImageProvider provider(nothing);
        QSize size(-1, -1);
        CHECK(provider.requestImage(QStringLiteral("1"), &size, QSize(8, 4)).isNull());
        CHECK(size == QSize(-1, -1));
    }

    SECTION("and a null image for a function that throws")
    {
        FunctionImageProvider provider(
            [](const ImageRequest&) -> QImage { throw std::runtime_error("no picture"); },
            FunctionImageProvider::Placeholder{
                .size = [](const QSize& requested) { return requested; },
                .colour = k_thumb_well});
        QSize size;
        CHECK(provider.requestImage(QStringLiteral("1"), &size, QSize(8, 4)).isNull());
    }
}

TEST_CASE("The image cache lets the picture longest unused go for a new one", "[app][thumbs]")
{
    ImageLruCache cache(2);
    const QImage picture(4, 4, QImage::Format_RGB32);
    cache.put(QStringLiteral("a"), picture);
    cache.put(QStringLiteral("b"), picture);
    CHECK_FALSE(cache.get(QStringLiteral("a")).isNull());  // a hit is a use
    cache.put(QStringLiteral("c"), picture);
    CHECK(cache.get(QStringLiteral("b")).isNull());
    CHECK_FALSE(cache.get(QStringLiteral("a")).isNull());
    CHECK_FALSE(cache.get(QStringLiteral("c")).isNull());
}

TEST_CASE("The image cache held to a number of bytes counts each picture's own", "[app][thumbs]")
{
    const QImage small(4, 4, QImage::Format_RGB32);   // 64 bytes
    const QImage large(8, 8, QImage::Format_RGB32);   // 256
    const auto cache = ImageLruCache::of_bytes(300);
    cache->put(QStringLiteral("a"), small);
    cache->put(QStringLiteral("b"), small);
    CHECK_FALSE(cache->get(QStringLiteral("a")).isNull());
    cache->put(QStringLiteral("c"), large);
    CHECK(cache->get(QStringLiteral("a")).isNull());
    CHECK(cache->get(QStringLiteral("b")).isNull());
    CHECK_FALSE(cache->get(QStringLiteral("c")).isNull());
}

TEST_CASE("Thumb jobs of a closed library are ending until the last is done", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::app::ThumbJobs jobs;
    auto show = std::make_unique<QObject>();
    QSemaphore started;
    QSemaphore go;
    bool told = false;
    jobs.run(show.get(), [&] { started.release(); go.acquire(); return true; },
             [&told](const auto&) { told = true; });
    started.acquire();
    CHECK_FALSE(jobs.ending());
    jobs.library_closed();
    CHECK(jobs.ending());
    // Its show does not wait for it, and it tells no one that is gone.
    show.reset();
    go.release();
    REQUIRE(QTest::qWaitFor([&] { return !jobs.ending(); }, 10000));
    CHECK_FALSE(told);
}

TEST_CASE("A parallel image provider draws several pictures at once", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    QSemaphore started;
    QSemaphore go;
    std::atomic<int> drawn{0};
    QThreadPool pool;
    pool.setMaxThreadCount(3);
    ParallelImageProvider provider(
        pool,
        [&](const ImageRequest&) {
            started.release();
            go.acquire();
            ++drawn;
            QImage img(8, 4, QImage::Format_RGB32);
            img.fill(Qt::red);
            return img;
        },
        FunctionImageProvider::Placeholder{
            .size = [](const QSize& requested) { return requested; }, .colour = k_thumb_well});
    const auto ask = [&](const char* id) {
        return std::unique_ptr<QQuickImageResponse>(
            provider.requestImageResponse(QString::fromLatin1(id), QSize(8, 4)));
    };

    SECTION("none waiting for the one before")
    {
        const int most = pool.maxThreadCount();
        std::vector<std::unique_ptr<QQuickImageResponse>> responses;
        int finished = 0;
        for (int i = 0; i < most; ++i) {
            responses.push_back(ask("a"));
            QObject::connect(responses.back().get(), &QQuickImageResponse::finished,
                             [&finished] { ++finished; });
        }
        CHECK(started.tryAcquire(most, 10000));
        go.release(most);
        REQUIRE(QTest::qWaitFor([&] { return finished == most; }, 10000));
        const std::unique_ptr<QQuickTextureFactory> texture(responses.front()->textureFactory());
        REQUIRE(texture != nullptr);
        CHECK(texture->textureSize() == QSize(8, 4));
    }

    SECTION("and none canceled before its turn, or for a response gone meanwhile")
    {
        // As many as fill the pool, so the last has to wait its turn.
        std::vector<std::unique_ptr<QQuickImageResponse>> running;
        for (int i = 0; i < 3; ++i) {
            running.push_back(ask("a"));
        }
        const auto waiting = ask("b");
        bool finished = false;
        QObject::connect(waiting.get(), &QQuickImageResponse::finished,
                         [&finished] { finished = true; });
        started.acquire();
        waiting->cancel();
        running.clear();
        go.release(4);
        // Told all the same: the engine waits for that to let go of it.
        REQUIRE(QTest::qWaitFor([&] { return finished; }, 10000));
        // Told of before the others it let go may have counted theirs.
        pool.waitForDone();
        CHECK(drawn == 3);
    }
}

// Qt may never delete a provider whose engine goes with pictures still coming,
// so what they are drawn from has to outlast them by the engine alone.
TEST_CASE("Nothing is drawn by a parallel image provider once its engine is gone", "[app][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    std::atomic<int> drawing{0};
    std::atomic<bool> gone{false};
    std::atomic<int> late{0};
    QSemaphore started;
    QThreadPool pool;
    pool.setMaxThreadCount(2);
    for (int round = 0; round < 20; ++round) {
        gone = false;
        auto engine = std::make_unique<QQmlEngine>();
        auto* provider = new ParallelImageProvider(
            pool,
            [&](const ImageRequest&) {
                ++drawing;
                late += gone ? 1 : 0;
                started.release();
                // Work enough that some are being drawn as the engine goes.
                QImage large(1500, 1500, QImage::Format_RGB32);
                large.fill(Qt::red);
                QImage img = large.scaled(1000, 1000, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                --drawing;
                return img;
            },
            FunctionImageProvider::Placeholder{
                .size = [](const QSize& requested) { return requested; }, .colour = k_thumb_well});
        provider->stop_with(*engine);
        engine->addImageProvider(QStringLiteral("slow"), provider);
        QQmlComponent component(engine.get());
        component.setData("import QtQuick\n"
                          "Item { Repeater { model: 12\n"
                          "  Image { required property int index; source: 'image://slow/' + index } } }",
                          QUrl());
        std::unique_ptr<QObject> scene(component.create());
        REQUIRE(scene != nullptr);
        REQUIRE(started.tryAcquire(1, 10000));
        scene.reset();
        engine.reset();
        CHECK(drawing == 0);
        gone = true;
    }
    pool.waitForDone();
    CHECK(late == 0);
}

TEST_CASE("A picture cached at many sizes is keyed by its size", "[app][thumbs]")
{
    CHECK(sized_key(QStringLiteral("deck"), QSize(320, 180)) == QStringLiteral("deck@320x180"));
    CHECK(sized_key(QStringLiteral("deck"), QSize(320, 180))
          != sized_key(QStringLiteral("deck"), QSize(180, 320)));
}
