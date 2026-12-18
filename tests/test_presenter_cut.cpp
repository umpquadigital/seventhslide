// A destination showing part of an output: the presenter cuts it from one
// composite of the whole canvas, which every part shares, and gives it its
// soft edges (``ScenePresenter::surface`` / ``request`` with an OutputView).

#include <catch2/catch_test_macros.hpp>

#include "recording_sink.hpp"
#include "sans_family.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>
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

#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using seventhslide::render::CanvasRegion;
using seventhslide::render::EdgeBlend;
using seventhslide::render::OutputView;
using seventhslide::render::PresenterSeat;
using seventhslide::render::ScenePresenter;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::test::RecordingSink;
using seventhslide::test::sans_family;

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

/// The colour of cell (``cx``, ``cy``) of ``pattern``.
[[nodiscard]] QRgb cell_colour(int cx, int cy, int salt = 0)
{
    const int cell = cx + cy * 8;
    return qRgb((cell * 37 + salt) % 256, (cell * 91 + 40) % 256, 0);
}

/// An output of ``w`` x ``h`` showing ``picture`` as a video across all of it.
[[nodiscard]] seventhslide::scene::SharedSceneFrame video_frame(int w, int h)
{
    SceneFrame frame;
    frame.mode = SceneMode::Video;
    frame.transition_key = "video";
    frame.canvas_width = w;
    frame.canvas_height = h;
    frame.background.type = seventhslide::layout::BackgroundType::Color;
    frame.background.color = "#000000";
    frame.video = seventhslide::scene::SceneVideoMedia{.source = "content 1",
                                                       .url = "/static/videos/clip.mp4"};
    return seventhslide::scene::share_frame(frame);
}

void show(ScenePresenter& presenter, const QImage& picture)
{
    presenter.set_source_frames({{"content 1", {picture, {}}}});
}

/// A 1920x1080 output of a big word over ``background``, changing by a Push.
[[nodiscard]] seventhslide::scene::SharedSceneFrame pushed_frame(const std::string& key,
                                                                 const std::string& background)
{
    SceneFrame frame;
    frame.mode = SceneMode::Song;
    frame.transition_key = key;
    frame.canvas_width = 1920;
    frame.canvas_height = 1080;
    frame.background.type = seventhslide::layout::BackgroundType::Color;
    frame.background.color = background;
    frame.content_transition = {.type = seventhslide::model::TransitionType::Push,
                                .duration_ms = 1000};
    seventhslide::scene::SceneTextContent text;
    text.box.width = 1920;
    text.box.height = 1080;
    text.box.font_family = sans_family();
    text.box.font_size = 400;
    text.box.color = "#ffffff";
    text.box.align = "center";
    text.box.valign = "middle";
    seventhslide::scene::SceneTextLine line;
    line.runs = seventhslide::model::RichLine{seventhslide::model::TextSpan{"WM", {}}};
    text.lines.push_back(std::move(line));
    frame.text = std::move(text);
    return seventhslide::scene::share_frame(frame);
}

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

[[nodiscard]] bool close_to(QRgb a, QRgb b, int tolerance)
{
    return std::abs(qRed(a) - qRed(b)) <= tolerance && std::abs(qGreen(a) - qGreen(b)) <= tolerance
           && std::abs(qBlue(a) - qBlue(b)) <= tolerance
           && std::abs(qAlpha(a) - qAlpha(b)) <= tolerance;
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
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(video_frame(1920, 1080));
    show(presenter, pattern(1920, 1080));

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
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(pushed_frame("a", "#203040"));
    (void)presenter.surface(QSize(1920, 1080), Qt::black);
    presenter.present(pushed_frame("b", "#a04010"));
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
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(video_frame(1920, 1080));
    show(presenter, pattern(1920, 1080));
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

TEST_CASE("a seated part costs what its output's composite costs", "[render][destinations]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(pushed_frame("a", "#203040"));
    auto seat = presenter.seat(33);
    QObject context;
    bool done = false;
    // A 960x540 quarter of a 1920x1080 output is cut from a 1920x1080
    // composite, so that is what a transition here costs.
    presenter.request(*seat, QSize(960, 540), Qt::black, quarters()[0].view, &context,
                      [&done](const QImage&) { done = true; });
    REQUIRE(seventhslide::test::wait_until([&] { return done; }));

    SECTION("dear at the composite's size: the change cuts")
    {
        presenter.set_fade_cost_for_test(QSize(1920, 1080), 1000.0);
        presenter.present(pushed_frame("b", "#a04010"));
        REQUIRE_FALSE(presenter.is_fading());
    }
    SECTION("dear only at the part's own size: the change fades")
    {
        presenter.set_fade_cost_for_test(QSize(960, 540), 1000.0);
        presenter.present(pushed_frame("b", "#a04010"));
        REQUIRE(presenter.is_fading());
    }
}

TEST_CASE("every shape a seated destination asks for is kept", "[render][destinations]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(video_frame(1920, 1080));
    show(presenter, pattern(1920, 1080));

    // Five shapes, one more than are kept while nothing is seated; the last a
    // quarter cut from a 960x540 composite.
    struct Asking {
        QSize size;
        OutputView view;
        std::shared_ptr<PresenterSeat> seat;
    };
    std::vector<Asking> asking = {{QSize(320, 180), {}, presenter.seat(33)},
                                  {QSize(640, 360), {}, presenter.seat(33)},
                                  {QSize(800, 450), {}, presenter.seat(33)},
                                  {QSize(1280, 720), {}, presenter.seat(33)},
                                  {QSize(480, 270), quarters()[3].view, presenter.seat(33)}};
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

TEST_CASE("a part of another shape is letterboxed", "[render][destinations]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(video_frame(1920, 1080));
    show(presenter, pattern(1920, 1080));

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
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(video_frame(1920, 1080));
    show(presenter, pattern(1920, 1080));

    // A middle projector, blended into both its neighbours: its rising edge
    // starts at its region's left, not the canvas's.
    OutputView view = part(0.25, 0.0, 0.75, 1.0);
    const QSize size(960, 1080);
    const QImage plain = presenter.surface(size, Qt::black, view);
    view.blend = EdgeBlend{.left = 0.05, .right = 0.05};
    const QImage soft = presenter.surface(size, Qt::black, view);
    const auto factors = seventhslide::render::blend_factors(
        view, seventhslide::render::fit_view(1920, 1080, view.region, size.width(),
                                             size.height()));
    REQUIRE(factors.columns.size() == 960);
    REQUIRE(factors.columns[0] < 0.1F);
    REQUIRE(factors.columns[480] == 1.0F);
    REQUIRE(factors.columns[959] < 0.1F);

    // Counted, and the first wrong one kept: a check per pixel is slow.
    int wrong = 0;
    QPoint first;
    for (int y = 0; y < size.height(); y += 7) {
        for (int x = 0; x < size.width(); ++x) {
            const float k = factors.columns[static_cast<std::size_t>(x)]
                            * factors.rows[static_cast<std::size_t>(y)];
            const QRgb p = plain.pixel(x, y);
            const auto dim = [k](int c) { return static_cast<int>(std::lround(c * k)); };
            const QRgb want = qRgba(dim(qRed(p)), dim(qGreen(p)), dim(qBlue(p)), dim(qAlpha(p)));
            const QRgb got = soft.pixel(x, y);
            const bool premultiplied = qRed(got) <= qAlpha(got) && qGreen(got) <= qAlpha(got)
                                       && qBlue(got) <= qAlpha(got);
            if (!close_to(got, want, 1) || !premultiplied) {
                if (wrong++ == 0) {
                    first = QPoint(x, y);
                }
            }
        }
    }
    CAPTURE(first.x(), first.y());
    CHECK(wrong == 0);
}

TEST_CASE("a part's buffer is reused, and a held one is not painted over",
          "[render][destinations]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(video_frame(1920, 1080));
    int salt = 0;
    show(presenter, pattern(1920, 1080, salt));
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
    seventhslide::test::ensure_qt_application();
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
            const QRgb want = cell_colour(cx + 4, cy + 4);
            REQUIRE(std::abs(qRed(got) - qRed(want)) <= 2);
            REQUIRE(std::abs(qGreen(got) - qGreen(want)) <= 2);
        }
    }
}

TEST_CASE("a sink showing a part sends it at the part's size", "[render][destinations][offscreen]")
{
    seventhslide::test::ensure_qt_application();
    RecordingSink sink;
    sink.set_view(quarters()[3].view);
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1920, 1080)));
    sink.set_source_frames({{"content 1", {pattern(1920, 1080), {}}}});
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
    seventhslide::test::ensure_qt_application();
    // Half of 1366 is 683, which video sends as 684, the pixel over taken from
    // the other half: the output is composited once at its own size.
    RecordingSink sink;
    const OutputView left = part(0.0, 0.0, 0.5, 1.0);
    sink.set_view(left);
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1366, 768)));
    sink.set_source_frames({{"content 1", {pattern(1366, 768), {}}}});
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
    sink.set_source_frames({{"content 1", {pattern(1366, 768, 3), {}}}});
    REQUIRE(shows(sink.presenter().surface(QSize(1366, 768), Qt::black)));
    CHECK(sink.presenter().composites_painted_for_test() == before + 1);
}

TEST_CASE("a transport of a fixed size shows the part inside its raster",
          "[render][destinations][offscreen]")
{
    seventhslide::test::ensure_qt_application();
    LoggingSink sink;
    sink.fixed = QSize(1920, 1080);
    const OutputView middle = part(0.25, 0.0, 0.75, 1.0);
    sink.set_view(middle);
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1920, 1080)));
    sink.set_source_frames({{"content 1", {pattern(1920, 1080), {}}}});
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
    seventhslide::test::ensure_qt_application();
    LoggingSink sink;
    sink.set_view(quarters()[0].view);
    REQUIRE(sink.start(QStringLiteral("test"), QSize(1920, 1080)));
    sink.set_source_frames({{"content 1", {pattern(1920, 1080), {}}}});
    sink.present(video_frame(1920, 1080));
    REQUIRE(seventhslide::test::wait_until([&] { return !sink.pictures.empty(); }));

    // A new picture is asked for under the first view, and the view changes
    // (to one of the same size) before it comes.
    sink.set_source_frames({{"content 1", {pattern(1920, 1080, 7), {}}}});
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
