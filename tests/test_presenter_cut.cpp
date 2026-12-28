// A destination showing part of an output: the presenter cuts it from one
// composite of the whole canvas, which every part shares, and gives it its
// soft edges (``ScenePresenter::surface`` / ``request`` with an OutputView).

#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "recording_sink.hpp"
#include "scene_frame_helpers.hpp"
#include "test_wait.hpp"

#include <seventhslide/render/offscreen_sink.hpp>
#include <seventhslide/render/output_view.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QColor>
#include <QImage>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QRgb>
#include <QSize>
#include <QTransform>

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <vector>

using seventhslide::render::CanvasRegion;
using seventhslide::render::EdgeBlend;
using seventhslide::render::OutputView;
using seventhslide::render::PresenterSeat;
using seventhslide::render::ScenePresenter;
using seventhslide::scene::SceneMode;
using seventhslide::test::RecordingSink;
using seventhslide::test::plain_frame;
using seventhslide::test::pushed_frame;

namespace {

/// A picture in 8x8 cells of flat, different colours, with a gradient across
/// each cell, so no two places in it look alike and a part cut from the
/// wrong place cannot match.
[[nodiscard]] QImage pattern(int w, int h, int salt = 0)
{
    QImage image(w, h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int cell = (x * 8 / w) + (y * 8 / h) * 8;
            line[x] = qRgb((cell * 37 + salt) % 256, (cell * 91 + 40) % 256,
                           ((x * 8 % w) * 255 / w + (y * 8 % h) * 255 / h) / 2);
        }
    }
    return image;
}

/// The color of cell (``cx``, ``cy``) of ``pattern``.
[[nodiscard]] QRgb cell_color(int cx, int cy)
{
    const int cell = cx + cy * 8;
    return qRgb(cell * 37 % 256, (cell * 91 + 40) % 256, 0);
}

/// An output of ``w`` x ``h`` showing a video across all of it.
[[nodiscard]] seventhslide::scene::SharedSceneFrame video_frame(int w, int h)
{
    auto frame = plain_frame(SceneMode::Video, w, h, "#000000");
    frame.video = seventhslide::scene::SceneVideoMedia{.source = "content 1",
                                                       .url = "/static/videos/clip.mp4"};
    return seventhslide::scene::share_frame(frame);
}

void show(ScenePresenter& presenter, const QImage& picture)
{
    presenter.set_source_frames({{"content 1", {picture, {}}}});
}

/// A presenter showing the pattern on a 1920x1080 output.
struct Showing : ScenePresenter {
    Showing()
    {
        present(video_frame(1920, 1080));
        show(*this, pattern(1920, 1080));
    }
};

[[nodiscard]] OutputView part(double left, double top, double right, double bottom)
{
    OutputView view;
    view.region = CanvasRegion{left, top, right, bottom};
    return view;
}

/// The four quarters of an output, and where each sits in a 1920x1080
/// composite of it.
struct Quarter {
    OutputView view;
    QRect rect;
};

[[nodiscard]] std::vector<Quarter> quarters()
{
    return {{part(0.0, 0.0, 0.5, 0.5), QRect(0, 0, 960, 540)},
            {part(0.5, 0.0, 1.0, 0.5), QRect(960, 0, 960, 540)},
            {part(0.0, 0.5, 0.5, 1.0), QRect(0, 540, 960, 540)},
            {part(0.5, 0.5, 1.0, 1.0), QRect(960, 540, 960, 540)}};
}

/// Which buffer ``image`` is: its cache key's serial number, which Qt gives
/// each buffer once (a copy gets a new one), and keeps while it is painted.
[[nodiscard]] qint64 buffer_of(const QImage& image)
{
    return image.cacheKey() >> 32;
}

/// A sink keeping every new picture it is handed, of one fixed size (as a
/// Blackmagic card's mode is) when ``fixed`` is set.
class LoggingSink final : public seventhslide::render::OffscreenSink {
public:
    ~LoggingSink() override { stop(); }
    using OffscreenSink::delivering;
    QSize fixed;
    std::vector<QImage> pictures;

protected:
    bool on_start(QSize /*size*/) override { return true; }
    void on_stop() override {}
    void deliver(const QImage& image, bool changed) override
    {
        if (changed) {
            pictures.push_back(image.copy());
        }
    }
    [[nodiscard]] QSize negotiate_size(QSize want) const override
    {
        return fixed.isEmpty() ? OffscreenSink::negotiate_size(want) : fixed;
    }
};

}  // namespace

TEST_CASE("a wall of parts composites its output once, and each part is its piece of it",
          "[render][destinations]")
{
    Showing presenter;

    const auto before = presenter.composites_painted_for_test();
    std::vector<QImage> parts;
    for (const Quarter& q : quarters()) {
        parts.push_back(presenter.surface(QSize(960, 540), Qt::black, q.view));
    }
    REQUIRE(presenter.composites_painted_for_test() == before + 1);
    // The whole output at the composite's size is that same composite.
    const QImage whole = presenter.surface(QSize(1920, 1080), Qt::black);
    REQUIRE(presenter.composites_painted_for_test() == before + 1);
    for (std::size_t i = 0; i < parts.size(); ++i) {
        CAPTURE(i);
        REQUIRE(parts[i].size() == QSize(960, 540));
        REQUIRE(parts[i] == whole.copy(quarters()[i].rect));
    }
}

TEST_CASE("a part is its piece of the output partway through a Push", "[render][destinations]")
{
    ScenePresenter presenter;
    presenter.present(pushed_frame("#203040"));
    (void)presenter.surface(QSize(1920, 1080), Qt::black);
    presenter.present(pushed_frame("#a04010"));
    presenter.set_fade_progress_for_test(0.5);
    REQUIRE(presenter.is_fading());

    const QImage whole = presenter.surface(QSize(1920, 1080), Qt::black);
    for (const Quarter& q : quarters()) {
        CAPTURE(q.rect.x(), q.rect.y());
        REQUIRE(presenter.surface(QSize(960, 540), Qt::black, q.view) == whole.copy(q.rect));
    }
}

TEST_CASE("a part follows its output onto another canvas", "[render][destinations]")
{
    Showing presenter;
    const OutputView top_left = quarters()[0].view;
    (void)presenter.surface(QSize(960, 540), Qt::black, top_left);

    // 1440x1080 now: its quarter is 720x540, which keeps its shape on
    // 960x540 between bars, cut from a 1440x1080 composite. Fitted to the
    // old canvas it would fill the destination instead.
    presenter.present(video_frame(1440, 1080));
    show(presenter, pattern(1440, 1080, 101));
    const QImage now = presenter.surface(QSize(960, 540), Qt::black, top_left);
    const QImage whole = presenter.surface(QSize(1440, 1080), Qt::black);
    REQUIRE(now.size() == QSize(960, 540));
    REQUIRE(now.copy(QRect(120, 0, 720, 540)) == whole.copy(QRect(0, 0, 720, 540)));
    for (const int x : {0, 119, 840, 959}) {
        CAPTURE(x);
        REQUIRE(now.pixel(x, 270) == qRgb(0, 0, 0));
    }
}

TEST_CASE("every shape a seated destination asks for is kept", "[render][destinations]")
{
    Showing presenter;

    // Five shapes, one more than are kept while nothing is seated; the last a
    // quarter cut from a 960x540 composite.
    struct Asking {
        QSize size;
        OutputView view;
        std::shared_ptr<PresenterSeat> seat;
    };
    std::vector<Asking> asking = {{QSize(320, 180), {}, presenter.seat()},
                                  {QSize(640, 360), {}, presenter.seat()},
                                  {QSize(800, 450), {}, presenter.seat()},
                                  {QSize(1280, 720), {}, presenter.seat()},
                                  {QSize(480, 270), quarters()[3].view, presenter.seat()}};
    QObject context;
    const auto ask_all = [&] {
        int left = static_cast<int>(asking.size());
        for (Asking& a : asking) {
            presenter.request(*a.seat, a.size, Qt::black, a.view, &context,
                              [&left](const QImage&) { --left; });
        }
        REQUIRE(seventhslide::test::wait_until([&] { return left == 0; }));
    };
    const auto before = presenter.composites_painted_for_test();
    ask_all();
    REQUIRE(presenter.composites_painted_for_test() == before + 5);
    // The same presentation again: each is still there to be handed back.
    ask_all();
    REQUIRE(presenter.composites_painted_for_test() == before + 5);
}

TEST_CASE("a part no seated destination asks for any more is let go", "[render][destinations]")
{
    Showing presenter;
    auto a = presenter.seat();
    auto b = presenter.seat();
    QObject context;
    const auto ask = [&](PresenterSeat& seat, const OutputView& view) {
        bool done = false;
        presenter.request(seat, QSize(960, 540), Qt::black, view, &context,
                          [&done](const QImage&) { done = true; });
        REQUIRE(seventhslide::test::wait_until([&] { return done; }));
    };

    ask(*a, quarters()[0].view);
    ask(*b, quarters()[1].view);
    CHECK(presenter.parts_held_for_test() == 2);
    // One goes back to the whole output: its part goes, the other's stays.
    ask(*a, OutputView{});
    CHECK(presenter.parts_held_for_test() == 1);
    // The other leaves: nothing is asked for but the whole.
    b.reset();
    ask(*a, OutputView{});
    CHECK(presenter.parts_held_for_test() == 0);
}

TEST_CASE("a part of another shape is letterboxed", "[render][destinations]")
{
    Showing presenter;

    // The middle half across, all the way down: 960x1080, on 1920x1080.
    const OutputView middle = part(0.25, 0.0, 0.75, 1.0);
    for (const QColor& letterbox : {QColor(Qt::red), QColor(Qt::transparent)}) {
        CAPTURE(letterbox.name(QColor::HexArgb).toStdString());
        const QImage cut = presenter.surface(QSize(1920, 1080), letterbox, middle);
        const QImage whole = presenter.surface(QSize(1920, 1080), letterbox);
        REQUIRE(cut.copy(QRect(480, 0, 960, 1080)) == whole.copy(QRect(480, 0, 960, 1080)));
        const QRgb bar = qPremultiply(letterbox.rgba());
        for (const int x : {0, 479, 1440, 1919}) {
            for (const int y : {0, 540, 1079}) {
                CAPTURE(x, y);
                REQUIRE(cut.pixel(x, y) == bar);
            }
        }
    }
}

TEST_CASE("a part's soft edges dim it by their factors", "[render][destinations]")
{
    Showing presenter;

    // A middle projector, blended into both its neighbours: its rising edge
    // starts at its region's left, not the canvas's. Filling its destination,
    // and between bars on one of another shape.
    for (const QSize size : {QSize(960, 1080), QSize(1920, 1080)}) {
        CAPTURE(size.width(), size.height());
        OutputView view = part(0.25, 0.0, 0.75, 1.0);
        const QImage plain = presenter.surface(size, Qt::black, view);
        view.blend = EdgeBlend{.left = 0.05, .right = 0.05};
        const QImage soft = presenter.surface(size, Qt::black, view);
        const auto fit =
            seventhslide::render::fit_view(1920, 1080, view.region, size.width(), size.height());
        const auto factors = seventhslide::render::blend_factors(view, fit);
        const auto column = [&factors](int x) {
            return factors.columns[static_cast<std::size_t>(x)];
        };
        REQUIRE(factors.columns.size() == static_cast<std::size_t>(size.width()));
        REQUIRE(fit.target.width == 960);
        REQUIRE(column(fit.target.x) < 0.1F);
        REQUIRE(column(fit.target.x + 480) == 1.0F);
        REQUIRE(column(fit.target.x + 959) < 0.1F);

        // Counted, and the first wrong one kept: a check per pixel is slow.
        int wrong = 0;
        QPoint first;
        for (int y = 0; y < size.height(); y += 7) {
            for (int x = 0; x < size.width(); ++x) {
                const float k = column(x) * factors.rows[static_cast<std::size_t>(y)];
                const QRgb p = plain.pixel(x, y);
                const auto dim = [k](int c) { return static_cast<int>(std::lround(c * k)); };
                const QRgb got = soft.pixel(x, y);
                const bool premultiplied = qRed(got) <= qAlpha(got) && qGreen(got) <= qAlpha(got)
                                           && qBlue(got) <= qAlpha(got);
                const bool dimmed = seventhslide::test::nearly_rgb(
                                        got, dim(qRed(p)), dim(qGreen(p)), dim(qBlue(p)), 1)
                                    && std::abs(qAlpha(got) - dim(qAlpha(p))) <= 1;
                if (!dimmed || !premultiplied) {
                    if (wrong++ == 0) {
                        first = QPoint(x, y);
                    }
                }
            }
        }
        CAPTURE(first.x(), first.y());
        CHECK(wrong == 0);
    }
}

TEST_CASE("a part's buffer is reused, and a held one is not painted over",
          "[render][destinations]")
{
    Showing presenter;
    int salt = 0;
    const OutputView view = quarters()[1].view;
    const QSize size(960, 540);
    const auto next_picture = [&] { show(presenter, pattern(1920, 1080, ++salt)); };

    SECTION("let go: the next is painted into the same buffer")
    {
        QImage a = presenter.surface(size, Qt::black, view);
        const qint64 where = buffer_of(a);
        a = QImage();
        next_picture();
        const QImage b = presenter.surface(size, Qt::black, view);
        REQUIRE(buffer_of(b) == where);
    }
    SECTION("held: the next goes into the spare, and the two alternate")
    {
        QImage a = presenter.surface(size, Qt::black, view);
        const QImage a_was = a.copy();
        const qint64 first = buffer_of(a);
        next_picture();
        QImage b = presenter.surface(size, Qt::black, view);
        REQUIRE(buffer_of(b) != first);
        REQUIRE(a == a_was);
        REQUIRE(b != a);
        a = QImage();
        next_picture();
        const QImage c = presenter.surface(size, Qt::black, view);
        REQUIRE(buffer_of(c) == first);
    }
}

TEST_CASE("a part past the size cap is scaled up from a smaller composite",
          "[render][destinations]")
{
    ScenePresenter presenter;
    presenter.present(video_frame(7680, 4320));
    show(presenter, pattern(768, 432));

    // An 8K output's bottom-right quarter on 3840x2160 would want a 7680x4320
    // composite; the cap keeps it to 3840x2160, and the quarter is scaled up.
    const OutputView view = quarters()[3].view;
    const auto fit = seventhslide::render::fit_view(7680, 4320, view.region, 3840, 2160);
    REQUIRE(fit.composite_width == 3840);
    REQUIRE(fit.composite_height == 2160);

    const QImage cut = presenter.surface(QSize(3840, 2160), Qt::black, view);
    REQUIRE(cut.size() == QSize(3840, 2160));
    // Each of its 4x4 cells is the matching cell of the output's lower right.
    for (int cy = 0; cy < 4; ++cy) {
        for (int cx = 0; cx < 4; ++cx) {
            CAPTURE(cx, cy);
            // The red and green of a cell are flat across it; blue is its gradient.
            const QRgb got = cut.pixel(cx * 960 + 480, cy * 540 + 270);
            const QRgb want = cell_color(cx + 4, cy + 4);
            REQUIRE(std::abs(qRed(got) - qRed(want)) <= 2);
            REQUIRE(std::abs(qGreen(got) - qGreen(want)) <= 2);
        }
    }
}

TEST_CASE("a sink showing a part sends it at the part's size", "[render][destinations][offscreen]")
{
    RecordingSink sink;
    sink.set_view(quarters()[3].view);
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1920, 1080)));
    sink.presenter().set_source_frames({{"content 1", {pattern(1920, 1080), {}}}});
    sink.present(video_frame(1920, 1080));
    const auto sends = [&](QSize size, const OutputView& view) {
        return seventhslide::test::wait_until([&] {
            sink.settle();
            return sink.last().size() == size
                   && sink.last() == sink.presenter().surface(size, Qt::black, view);
        });
    };
    // A quarter of 1920x1080 is 960x540, and it is that quarter.
    REQUIRE(sends(QSize(960, 540), quarters()[3].view));
    REQUIRE(sink.last() == sink.presenter().surface(QSize(1920, 1080), Qt::black)
                               .copy(quarters()[3].rect));

    SECTION("no taller than its limit, in the part's shape")
    {
        sink.set_max_height(270);
        REQUIRE(sends(QSize(480, 270), quarters()[3].view));
    }
    SECTION("another part, live")
    {
        sink.set_view(quarters()[0].view);
        REQUIRE(sends(QSize(960, 540), quarters()[0].view));
    }
    SECTION("a part of another shape: its own shape")
    {
        sink.set_view(part(0.25, 0.0, 0.75, 1.0));
        REQUIRE(sends(QSize(960, 1080), part(0.25, 0.0, 0.75, 1.0)));
    }
}

TEST_CASE("a sink showing half of an odd-sized output still copies it",
          "[render][destinations][offscreen]")
{
    // Half of 1366 is 683, which video sends as 684, the pixel over taken from
    // the other half: the output is composited once at its own size.
    RecordingSink sink;
    const OutputView left = part(0.0, 0.0, 0.5, 1.0);
    sink.set_view(left);
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1366, 768)));
    sink.presenter().set_source_frames({{"content 1", {pattern(1366, 768), {}}}});
    sink.present(video_frame(1366, 768));
    const auto shows = [&](const QImage& whole) {
        return seventhslide::test::wait_until([&] {
            sink.settle();
            return sink.last().size() == QSize(684, 768)
                   && sink.last() == whole.copy(QRect(0, 0, 684, 768));
        });
    };
    REQUIRE(shows(sink.presenter().surface(QSize(1366, 768), Qt::black)));

    // A new picture: one composite, the output's at its own size, serves
    // both the sink and the whole output.
    const auto before = sink.presenter().composites_painted_for_test();
    sink.presenter().set_source_frames({{"content 1", {pattern(1366, 768, 3), {}}}});
    REQUIRE(shows(sink.presenter().surface(QSize(1366, 768), Qt::black)));
    CHECK(sink.presenter().composites_painted_for_test() == before + 1);
}

TEST_CASE("a transport of a fixed size shows the part inside its raster",
          "[render][destinations][offscreen]")
{
    LoggingSink sink;
    sink.fixed = QSize(1920, 1080);
    const OutputView middle = part(0.25, 0.0, 0.75, 1.0);
    sink.set_view(middle);
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1920, 1080)));
    sink.presenter().set_source_frames({{"content 1", {pattern(1920, 1080), {}}}});
    sink.present(video_frame(1920, 1080));
    const auto last = [&]() -> const QImage& { return sink.pictures.back(); };
    REQUIRE(seventhslide::test::wait_until([&] {
        return !sink.pictures.empty() && last().size() == QSize(1920, 1080)
               && last() == sink.presenter().surface(QSize(1920, 1080), Qt::black, middle);
    }));
    // 960x1080 between bars.
    CHECK(last().pixel(0, 540) == qRgb(0, 0, 0));
    CHECK(last().pixel(1919, 540) == qRgb(0, 0, 0));
    CHECK(last().copy(QRect(480, 0, 960, 1080))
          == sink.presenter().surface(QSize(1920, 1080), Qt::black).copy(QRect(480, 0, 960, 1080)));
}

TEST_CASE("a picture asked for before a sink's view changed is not sent",
          "[render][destinations][offscreen]")
{
    LoggingSink sink;
    sink.set_view(quarters()[0].view);
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1920, 1080)));
    sink.presenter().set_source_frames({{"content 1", {pattern(1920, 1080), {}}}});
    sink.present(video_frame(1920, 1080));
    REQUIRE(seventhslide::test::wait_until([&] { return !sink.pictures.empty(); }));

    // A new picture is asked for under the first view, and the view changes
    // (to one of the same size) before it comes.
    sink.presenter().set_source_frames({{"content 1", {pattern(1920, 1080, 7), {}}}});
    sink.present(video_frame(1920, 1080));
    REQUIRE(sink.delivering());
    const std::size_t before = sink.pictures.size();
    sink.set_view(quarters()[1].view);
    const QImage want = sink.presenter().surface(QSize(960, 540), Qt::black, quarters()[1].view);
    REQUIRE(seventhslide::test::wait_until(
        [&] { return sink.pictures.size() > before && sink.pictures.back() == want; }));
    for (std::size_t i = before; i < sink.pictures.size(); ++i) {
        CAPTURE(i);
        CHECK(sink.pictures[i] == want);
    }
}

namespace {

/// All of the output, turned ``degrees`` clockwise.
[[nodiscard]] OutputView turned(int degrees)
{
    OutputView view;
    view.rotation = degrees;
    return view;
}

/// ``image`` turned ``degrees`` clockwise.
[[nodiscard]] QImage turn(const QImage& image, int degrees)
{
    return image.transformed(QTransform().rotate(degrees));
}

}  // namespace

TEST_CASE("a turned destination shows the output's picture turned, pixel for pixel",
          "[render][destinations][rotation]")
{
    // A tall output on a screen lying down: it fills it, with no bars.
    ScenePresenter presenter;
    presenter.present(video_frame(1080, 1920));
    show(presenter, pattern(1080, 1920));
    const QImage upright = presenter.surface(QSize(1080, 1920), Qt::red);
    for (const int degrees : {90, 270}) {
        CAPTURE(degrees);
        const QImage out = presenter.surface(QSize(1920, 1080), Qt::red, turned(degrees));
        REQUIRE(out.size() == QSize(1920, 1080));
        CHECK(out == turn(upright, degrees));
    }
    CHECK(presenter.surface(QSize(1080, 1920), Qt::red, turned(180)) == turn(upright, 180));
    // On a screen of another shape it has its bars, see-through ones too, and
    // paints nothing again for them.
    for (const QColor& letterbox : {QColor(Qt::red), QColor(Qt::transparent)}) {
        ScenePresenter keyed;
        auto frame = plain_frame(SceneMode::Song, 1080, 1920);
        frame.text = seventhslide::test::make_line_box(
            {.width = 1080, .height = 1920, .font_family = seventhslide::test::sans_family(), .font_size = 300}, "WM");
        keyed.present(seventhslide::scene::share_frame(frame));
        const QImage whole = keyed.surface(QSize(600, 800), letterbox);
        REQUIRE(whole.pixel(0, 0) == qPremultiply(letterbox.rgba()));
        const auto painted = keyed.composites_painted_for_test();
        CHECK(keyed.surface(QSize(800, 600), letterbox, turned(90)) == turn(whole, 90));
        CHECK(keyed.composites_painted_for_test() == painted);
    }
    // A turn that is not one draws the output as it is.
    CHECK(presenter.surface(QSize(1080, 1920), Qt::red, turned(45)) == upright);

    // A part with a soft edge is cut and dimmed first, then turned.
    OutputView view = part(0.0, 0.0, 0.5, 0.5);
    view.blend.right = 0.1;
    const QImage tile = presenter.surface(QSize(540, 960), Qt::red, view);
    view.rotation = 90;
    CHECK(presenter.surface(QSize(960, 540), Qt::red, view) == turn(tile, 90));
}

TEST_CASE("a turned picture still held is not painted over", "[render][destinations][rotation]")
{
    Showing presenter;
    // Turned alone, and turned after its part is cut.
    for (OutputView view : {OutputView{}, quarters()[1].view}) {
        const QImage first = presenter.surface(QSize(960, 540), Qt::black, view);
        view.rotation = 90;
        const QImage held = presenter.surface(QSize(540, 960), Qt::black, view);
        show(presenter, pattern(1920, 1080, 7));
        const QImage next = presenter.surface(QSize(540, 960), Qt::black, view);
        CHECK(held == turn(first, 90));
        CHECK(next != held);
        show(presenter, pattern(1920, 1080));
    }
}

TEST_CASE("a turned sink of a fixed size fits the output on its side in it",
          "[render][destinations][offscreen][rotation]")
{
    LoggingSink sink;
    sink.fixed = QSize(1280, 720);
    sink.set_view(turned(90));
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1080, 1920)));
    CHECK(sink.output_size() == QSize(1280, 720));
    sink.presenter().set_source_frames({{"content 1", {pattern(1080, 1920), {}}}});
    sink.present(video_frame(1080, 1920));
    const QImage want = turn(sink.presenter().surface(QSize(720, 1280), Qt::black), 90);
    CHECK(seventhslide::test::wait_until(
        [&] { return !sink.pictures.empty() && sink.pictures.back() == want; }));
}

TEST_CASE("a turned sink sends the output on its side", "[render][destinations][offscreen][rotation]")
{
    LoggingSink sink;
    sink.set_view(turned(90));
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1080, 1920)));
    CHECK(sink.output_size() == QSize(1920, 1080));
    sink.presenter().set_source_frames({{"content 1", {pattern(1080, 1920), {}}}});
    sink.present(video_frame(1080, 1920));
    const auto shows = [&](QSize size, int degrees) {
        return seventhslide::test::wait_until([&] {
            return !sink.pictures.empty() && sink.pictures.back().size() == size
                   && sink.pictures.back() == sink.presenter().surface(size, Qt::black, turned(degrees));
        });
    };
    CHECK(shows(QSize(1920, 1080), 90));

    // Turned as it runs; its height limit is that of what it sends.
    sink.set_view(turned(180));
    CHECK(shows(QSize(1080, 1920), 180));
    sink.set_view(turned(270));
    sink.set_max_height(720);
    CHECK(shows(QSize(1280, 720), 270));

    // Its left half alone, on its side.
    sink.set_max_height(0);
    OutputView half = part(0.0, 0.0, 0.5, 1.0);
    const QImage upright = sink.presenter().surface(QSize(540, 1920), Qt::black, half);
    half.rotation = 90;
    sink.set_view(half);
    CHECK(seventhslide::test::wait_until([&] { return sink.pictures.back() == turn(upright, 90); }));
}
