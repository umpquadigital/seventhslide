// BackgroundImageCache under concurrent use: an output's GUI thread
// prefetches while its render thread paints, so a decode must not hold the
// cache against every other lookup.

#include <catch2/catch_test_macros.hpp>

#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/render/background_painter.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QColor>
#include <QImage>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

using seventhslide::render::BackgroundImageCache;
using namespace std::chrono_literals;

namespace {

/// Holds every decode of ``slow.png`` until ``release()``; any other file
/// decodes at once. Counts the decodes of each.
class GatedDecoder {
public:
    QImage decode(const std::filesystem::path& path, int /*edge*/)
    {
        if (path.filename() == "slow.png") {
            ++slow_decodes;
            entered_.set_value_once();
            released_.wait();
        } else {
            ++other_decodes;
        }
        QImage img(4, 4, QImage::Format_ARGB32_Premultiplied);
        img.fill(QColor(Qt::red));
        return img;
    }

    /// Blocks until a decode of slow.png has started (false after 2 s).
    bool wait_entered() { return entered_.future.wait_for(2s) == std::future_status::ready; }
    void release() { release_.set_value_once(); }

    std::atomic<int> slow_decodes = 0;
    std::atomic<int> other_decodes = 0;

private:
    struct Once {
        std::promise<void> promise;
        std::shared_future<void> future = promise.get_future().share();
        std::once_flag flag;
        void set_value_once()
        {
            std::call_once(flag, [this] { promise.set_value(); });
        }
    };
    Once entered_;
    Once release_;
    std::shared_future<void> released_ = release_.future;
};

struct CacheFixture {
    seventhslide::test::TempDir root;
    GatedDecoder gate;
    BackgroundImageCache cache{[this](const std::filesystem::path& p, int edge) {
        return gate.decode(p, edge);
    }};

    CacheFixture()
    {
        seventhslide::test::ensure_qt_application();
        std::filesystem::create_directories(root.path / "images");
        for (const char* name : {"slow.png", "fast.png", "other.png"}) {
            std::ofstream(root.path / "images" / name) << "x";
        }
        cache.set_static_root(root.path);
    }
};

constexpr const char* k_slow = "/static/images/slow.png";
constexpr const char* k_fast = "/static/images/fast.png";
constexpr const char* k_other = "/static/images/other.png";

}  // namespace

TEST_CASE("Background image cache serves other images while one decodes", "[render][image-cache]")
{
    CacheFixture f;
    REQUIRE(!f.cache.get(k_fast).isNull());

    auto slow = std::async(std::launch::async, [&] { return f.cache.get(k_slow); });
    REQUIRE(f.gate.wait_entered());

    // An image already cached, and one that is not, both come back while
    // slow.png is still decoding.
    auto hit = std::async(std::launch::async, [&] { return f.cache.get(k_fast); });
    auto miss = std::async(std::launch::async, [&] { return f.cache.get(k_other); });
    const bool hit_ready = hit.wait_for(2s) == std::future_status::ready;
    const bool miss_ready = miss.wait_for(2s) == std::future_status::ready;

    f.gate.release();
    CHECK(hit_ready);
    CHECK(miss_ready);
    CHECK(!hit.get().isNull());
    CHECK(!miss.get().isNull());
    CHECK(!slow.get().isNull());
}

TEST_CASE("Background image cache decodes an image once for concurrent requests", "[render][image-cache]")
{
    CacheFixture f;
    auto first = std::async(std::launch::async, [&] { return f.cache.get(k_slow); });
    REQUIRE(f.gate.wait_entered());
    auto second = std::async(std::launch::async, [&] { return f.cache.get(k_slow); });
    // Give the second request time to find the decode in flight.
    std::this_thread::sleep_for(50ms);
    f.gate.release();

    CHECK(!first.get().isNull());
    CHECK(!second.get().isNull());
    CHECK(f.gate.slow_decodes == 1);
    CHECK(!f.cache.get(k_slow).isNull());
    CHECK(f.gate.slow_decodes == 1);
}

TEST_CASE("Background image cache does not keep a decode that outlived a clear", "[render][image-cache]")
{
    CacheFixture f;
    auto decode = std::async(std::launch::async, [&] { return f.cache.get(k_slow); });
    REQUIRE(f.gate.wait_entered());

    // The library changed under the decode: clearing does not wait for it.
    auto clear = std::async(std::launch::async, [&] { f.cache.clear(); });
    const bool clear_ready = clear.wait_for(2s) == std::future_status::ready;
    f.gate.release();
    CHECK(clear_ready);
    CHECK(!decode.get().isNull());

    // The caller got its image, but the cache did not keep it.
    CHECK(!f.cache.get(k_slow).isNull());
    CHECK(f.gate.slow_decodes == 2);
}

TEST_CASE("Background image cache remembers a missing file", "[render][image-cache]")
{
    CacheFixture f;
    CHECK(f.cache.get("/static/images/absent.png").isNull());
    CHECK(f.cache.get("/static/images/absent.png").isNull());
    CHECK(f.gate.other_decodes == 0);
}

TEST_CASE("Background image cache looks again for a missing file once one has arrived",
          "[render][image-cache]")
{
    CacheFixture f;
    constexpr const char* late = "/static/images/late.png";
    CHECK(f.cache.get(late).isNull());
    CHECK(f.cache.misses() == 1);

    // Remembered missing until told: not looked for on every paint.
    std::ofstream(f.root.path / "images" / "late.png") << "x";
    CHECK(f.cache.get(late).isNull());
    CHECK(f.cache.misses() == 2);

    CHECK(!f.cache.get(k_fast).isNull());
    // Another picture arriving: nothing asked for it, and this one is still
    // taken for missing.
    CHECK_FALSE(f.cache.forget_missing({"/static/images/other.png"}));
    CHECK(f.cache.get(late).isNull());
    CHECK(f.cache.misses() == 3);
    CHECK(f.cache.forget_missing({"/static/images/other.png", late}));
    CHECK(!f.cache.get(late).isNull());
    CHECK(f.cache.misses() == 3);
    // What was here is kept.
    CHECK(!f.cache.get(k_fast).isNull());
    CHECK(f.gate.other_decodes == 2);
    CHECK_FALSE(f.cache.forget_missing({late}));
}

TEST_CASE("Background image cache does not keep a decode begun before a file arrived",
          "[render][image-cache]")
{
    CacheFixture f;
    auto decode = std::async(std::launch::async, [&] { return f.cache.get(k_slow); });
    REQUIRE(f.gate.wait_entered());
    // It may have found the file missing: the paint waiting on it is drawn again.
    CHECK_FALSE(f.cache.forget_missing({"/static/images/other.png"}));
    CHECK(f.cache.forget_missing({k_slow}));
    f.gate.release();
    CHECK(!decode.get().isNull());
    CHECK(!f.cache.get(k_slow).isNull());
    CHECK(f.gate.slow_decodes == 2);
}

TEST_CASE("Background image cache never reads an unsafe URL", "[render][image-cache]")
{
    // A hit skips the URL check (only checked URLs are cached), so a
    // rejected URL must still never reach the decoder, however often it is
    // asked for.
    CacheFixture f;
    for (int i = 0; i < 2; ++i) {
        CHECK(f.cache.get("/static/../images/fast.png").isNull());
        CHECK(f.cache.get("/etc/passwd").isNull());
        CHECK(f.cache.get("/static/images/\"fast.png").isNull());
    }
    CHECK(f.gate.other_decodes == 0);
}

TEST_CASE("Background image cache finds a padded URL under its checked form", "[render][image-cache]")
{
    CacheFixture f;
    REQUIRE(!f.cache.get(k_fast).isNull());
    CHECK(!f.cache.get("  /static/images/fast.png ").isNull());
    CHECK(f.gate.other_decodes == 1);
}

TEST_CASE("Background image cache does not serve one file for another that extends its name", "[render][image-cache]")
{
    // "@" is legal in a file name: "photo.png@2x.png" is a common retina twin
    // of photo.png, and a picture of its own.
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir root;
    std::filesystem::create_directories(root.path / "images");
    for (const char* name : {"photo.png", "photo.png@2x.png"}) {
        std::ofstream(root.path / "images" / name) << "x";
    }
    BackgroundImageCache cache([](const std::filesystem::path& path, int) {
        QImage img(4, 4, QImage::Format_ARGB32_Premultiplied);
        img.fill(path.filename() == "photo.png" ? QColor(Qt::red) : QColor(Qt::blue));
        return img;
    });
    cache.set_static_root(root.path);

    REQUIRE(cache.get("/static/images/photo.png@2x.png").pixelColor(0, 0) == QColor(Qt::blue));
    CHECK(cache.get("/static/images/photo.png").pixelColor(0, 0) == QColor(Qt::red));
}

TEST_CASE("Background image cache drops what was asked for longest ago, never what is in use",
          "[render][image-cache]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir root;
    std::filesystem::create_directories(root.path / "images");
    const auto url = [](char name) { return "/static/images/" + std::string(1, name) + ".png"; };
    for (char name = 'a'; name <= 'h'; ++name) {
        std::ofstream(root.path / "images" / (std::string(1, name) + ".png")) << "x";
    }
    // Room for four of the decoder's pictures, 64 KiB each.
    std::string decoded;
    BackgroundImageCache cache(
        [&decoded](const std::filesystem::path& path, int) {
            decoded += path.stem().string();
            return QImage(128, 128, QImage::Format_ARGB32_Premultiplied);
        },
        std::size_t{4 * 66} * 1024);
    cache.set_static_root(root.path);
    // Draws each of ``names``, and says which were decoded for it.
    const auto drawn = [&](std::string_view names) {
        decoded.clear();
        for (const char name : names) {
            CHECK(!cache.get(url(name)).isNull());
        }
        return decoded;
    };
    const auto hold = [&](std::string_view names) {
        std::set<std::string> urls;
        for (const char name : names) {
            urls.insert(url(name));
        }
        cache.hold(urls);
    };

    CHECK(drawn("abcd") == "abcd");
    cache.clear();
    CHECK(drawn("abcd") == "abcd");
    CHECK(drawn("ae") == "e");
    CHECK(drawn("acde") == "");
    CHECK(drawn("b") == "b");

    SECTION("what is held stays, though it was asked for longest ago")
    {
        hold("cd");
        CHECK(drawn("fgh") == "fgh");
        CHECK(drawn("cdh") == "");
    }

    SECTION("all that is held stays, past the limit too, and goes when it is let go")
    {
        hold("abcdef");
        (void)drawn("abcdef");
        CHECK(drawn("abcdef") == "");
        // One nobody holds stays only while it is the newest.
        CHECK(drawn("ggg") == "g");
        CHECK(drawn("hg") == "hg");
        CHECK(drawn("abcdef") == "");
        hold("gh");
        CHECK(drawn("defg") == "");
        CHECK(drawn("abc") == "abc");
    }
}

TEST_CASE("Background image cache decodes again for a larger edge, not for a smaller one",
          "[render][image-cache]")
{
    CacheFixture f;
    BackgroundImageCache cache([&f](const std::filesystem::path& path, int edge) {
        (void)f.gate.decode(path, edge);
        return QImage(edge, 1, QImage::Format_ARGB32_Premultiplied);
    });
    cache.set_static_root(f.root.path);
    CHECK(cache.get(k_fast).width() == BackgroundImageCache::k_default_edge);

    // Two paints ask for a picture, and the edge grows under its decode: the
    // one waiting gets the picture at the new edge, as does every later one.
    auto decoding = std::async(std::launch::async, [&] { return cache.get(k_slow); });
    REQUIRE(f.gate.wait_entered());
    std::promise<void> asking;
    auto waiting = std::async(std::launch::async, [&] {
        asking.set_value();
        return cache.get(k_slow);
    });
    asking.get_future().wait();
    cache.set_edge(3840);
    f.gate.release();
    CHECK(decoding.get().width() == BackgroundImageCache::k_default_edge);
    CHECK(waiting.get().width() == 3840);
    CHECK(cache.get(k_slow).width() == 3840);
    CHECK(cache.get(k_fast).width() == 3840);
    CHECK(f.gate.slow_decodes == 2);

    // What is cached serves a smaller one, which the next picture is for.
    cache.set_edge(1920);
    CHECK(cache.get(k_fast).width() == 3840);
    CHECK(cache.get(k_other).width() == 1920);
}

TEST_CASE("A presenter's media is what it shows, and what it changes from until that is over",
          "[render][image-cache]")
{
    seventhslide::test::ensure_qt_application();
    using seventhslide::layout::BackgroundType;
    const auto slide = [](const std::string& stack, const std::string& name) {
        seventhslide::scene::SceneFrame frame;
        frame.stack_id = stack;
        frame.mode = seventhslide::scene::SceneMode::Image;
        frame.background.type = BackgroundType::Image;
        frame.background.image = "/static/theme_backgrounds/" + name;
        frame.image = seventhslide::scene::SceneImageMedia{.url = "/static/images/" + name};
        frame.content_transition.type = seventhslide::model::TransitionType::Fade;
        frame.content_transition.duration_ms = 60000;
        frame.background_transition = frame.content_transition;
        return frame;
    };
    // The slide ``upper`` over another stack's ``lower``.
    const auto two_stacks = [&slide](const std::string& upper, const std::string& lower) {
        auto frame = slide("upper", upper);
        frame.stacked_below.push_back(seventhslide::scene::share_frame(slide("lower", lower)));
        return seventhslide::scene::share_frame(std::move(frame));
    };
    seventhslide::render::ScenePresenter presenter;
    const auto media = [&presenter] {
        std::set<std::string> urls;
        presenter.note_media(urls);
        return urls;
    };
    const auto of = [](std::initializer_list<std::string> names) {
        std::set<std::string> urls;
        for (const auto& name : names) {
            urls.insert("/static/theme_backgrounds/" + name);
            urls.insert("/static/images/" + name);
        }
        return urls;
    };
    presenter.present(two_stacks("a.png", "x.png"));
    CHECK(media() == of({"a.png", "x.png"}));
    // The second stack changes while the first still does.
    presenter.present(two_stacks("b.png", "x.png"));
    presenter.present(two_stacks("b.png", "y.png"));
    CHECK(media() == of({"a.png", "b.png", "x.png", "y.png"}));
    // The first's words change again, its background still on its way in.
    auto again = slide("upper", "c.png");
    again.background.image = "/static/theme_backgrounds/b.png";
    again.stacked_below.push_back(seventhslide::scene::share_frame(slide("lower", "y.png")));
    presenter.present(seventhslide::scene::share_frame(std::move(again)));
    CHECK(media().contains("/static/theme_backgrounds/a.png"));
    presenter.settle();
    auto settled = of({"y.png"});
    settled.insert({"/static/theme_backgrounds/b.png", "/static/images/c.png"});
    CHECK(media() == settled);
}

// Every output's presenter draws from the one cache (OutputSurfaces), so a
// picture shown on two outputs is decoded once, not once an output.
TEST_CASE("Presenters sharing a cache decode a picture once", "[render][image-cache]")
{
    const auto f = std::make_shared<CacheFixture>();
    seventhslide::scene::SceneFrame frame;
    frame.mode = seventhslide::scene::SceneMode::Song;
    frame.canvas_width = 160;
    frame.canvas_height = 90;
    frame.background.type = seventhslide::layout::BackgroundType::Image;
    frame.background.image = k_fast;
    seventhslide::render::ScenePresenter main;
    seventhslide::render::ScenePresenter stage;
    for (auto* presenter : {&main, &stage}) {
        presenter->share_image_cache({f, &f->cache});
        presenter->present(seventhslide::scene::share_frame(frame));
    }
    CHECK(main.surface(QSize(160, 90), Qt::black).pixelColor(80, 45) == QColor(Qt::red));
    CHECK(stage.surface(QSize(160, 90), Qt::black).pixelColor(80, 45) == QColor(Qt::red));
    CHECK(f->gate.other_decodes == 1);
}
