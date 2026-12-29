// Words that scroll on an output: when they set off, what they go on through,
// and what stops them.

#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "scene_frame_helpers.hpp"

#include <seventhslide/canvas/text_link.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/scene/text_metrics.hpp>

#include <QColor>
#include <QImage>
#include <QSize>

#include <memory>
#include <string>
#include <utility>

using seventhslide::layout::OverlayBox;
using seventhslide::model::Transition;
using seventhslide::model::TransitionType;
using seventhslide::render::ScenePresenter;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::scene::SceneObject;

namespace {

constexpr QSize k_canvas{800, 200};

/// Green words across the canvas that scroll left at 100 px a second.
[[nodiscard]] OverlayBox ticker(const std::string& id, const std::string& words = "Hello")
{
    OverlayBox box{{0, 100, 800, 80},
                   {.font_family = seventhslide::test::sans_family(),
                    .font_size = 40,
                    .font_color = "#00ff00"}};
    box.id = id;
    box.lines = {{{words, {}}}};
    box.scroll = {.on = true, .speed = 100};
    return box;
}

/// A slide with ``box`` on it as an object, over ``background``.
[[nodiscard]] SceneFrame slide(OverlayBox box, const std::string& background = "#000000")
{
    auto frame =
        seventhslide::test::plain_frame(SceneMode::Freeform, k_canvas.width(), k_canvas.height(), background);
    SceneObject object;
    object.id = box.id;
    object.text = std::move(box);
    frame.objects = {std::move(object)};
    return frame;
}

struct Output {
    ScenePresenter presenter;

    bool show(SceneFrame frame)
    {
        seventhslide::layout::ApproxTextMeasurer measurer;
        seventhslide::scene::lay_out_frame_text(frame, measurer);
        return presenter.present(seventhslide::scene::share_frame(std::move(frame)));
    }
    /// The left edge of the green words; -1 with none.
    [[nodiscard]] int words_at()
    {
        const QImage shown = presenter.surface(k_canvas, Qt::black);
        for (int x = 0; x < shown.width(); ++x) {
            for (int y = 0; y < shown.height(); ++y) {
                const QRgb px = shown.pixel(x, y);
                if (qGreen(px) > 60 && qRed(px) < 40) {
                    return x;
                }
            }
        }
        return -1;
    }
};

}  // namespace

TEST_CASE("Words that scroll go on over a change of slide", "[render][scroll]")
{
    Output out;
    REQUIRE(out.show(slide(ticker("a"))));
    CHECK(out.presenter.is_moving());
    CHECK_FALSE(out.presenter.is_fading());
    CHECK(out.words_at() == -1);
    out.presenter.scroll_for_test(3000);
    const int before = out.words_at();
    CHECK(before > 490);
    CHECK(before < 520);

    // A copy of the slide has a copy of the box, under an id of its own.
    out.show(slide(ticker("b"), "#200000"));
    CHECK(out.words_at() == before);
    out.presenter.scroll_for_test(1000);
    CHECK(out.words_at() == before - 100);

    // Other words set off from the start.
    out.show(slide(ticker("b", "World")));
    CHECK(out.words_at() == -1);
}

TEST_CASE("Words that scroll move while their slide comes in", "[render][scroll][transition]")
{
    const auto moves = [](SceneFrame next, TransitionType type) {
        Output out;
        out.show(seventhslide::test::plain_frame(SceneMode::Freeform, k_canvas.width(),
                                                 k_canvas.height(), "#000000"));
        next.content_transition = Transition{type, 400};
        out.show(std::move(next));
        out.presenter.scroll_for_test(5000);
        out.presenter.set_fade_progress_for_test(0.8);
        REQUIRE(out.presenter.is_fading());
        const int before = out.words_at();
        REQUIRE(before > 0);
        out.presenter.scroll_for_test(1000);
        CHECK(out.words_at() == before - 100);
    };
    moves(slide(ticker("a")), TransitionType::Fade);
    moves(slide(ticker("a")), TransitionType::Cover);

    // On a title slide, whose text boxes are drawn once for a change.
    auto title = slide(ticker("a"));
    title.overlay.boxes = {*title.objects.front().text};
    title.objects.clear();
    moves(title, TransitionType::Fade);
    moves(title, TransitionType::Cover);
}

TEST_CASE("Words that scroll stand still while frozen, and go on from there", "[render][scroll][freeze]")
{
    Output out;
    out.show(slide(ticker("a")));
    out.presenter.scroll_for_test(3000);
    const int before = out.words_at();
    auto frozen = slide(ticker("a"));
    frozen.is_frozen = true;
    out.show(frozen);
    CHECK_FALSE(out.presenter.is_moving());
    out.presenter.scroll_for_test(1000);
    CHECK(out.words_at() == before);

    // The destinations, asleep, are told.
    CHECK(out.show(slide(ticker("a"))));
    CHECK(out.presenter.is_moving());
    CHECK(out.words_at() == before);
}

TEST_CASE("Words that scroll go on beside a stack that is frozen", "[render][scroll][freeze]")
{
    const auto two = [](bool frozen) {
        auto top = slide(ticker("a"));
        top.stack_id = "top";
        top.background = {};
        top.is_frozen = frozen;
        auto words = ticker("b");
        words.y = 10;
        words.font_color = "#0000ff";
        auto below = slide(words);
        below.stack_id = "below";
        seventhslide::layout::ApproxTextMeasurer measurer;
        seventhslide::scene::lay_out_frame_text(below, measurer);
        top.stacked_below.push_back(seventhslide::scene::share_frame(std::move(below)));
        return top;
    };
    Output out;
    out.show(two(false));
    out.presenter.scroll_for_test(3000);
    out.show(two(true));
    const int before = out.words_at();
    const QImage shown = out.presenter.surface(k_canvas, Qt::black);
    CHECK(out.presenter.is_moving());
    out.presenter.scroll_for_test(1000);
    CHECK(out.words_at() == before);
    CHECK(out.presenter.surface(k_canvas, Qt::black) != shown);
}

TEST_CASE("Words that scroll out of sight, or are through, move nothing", "[render][scroll]")
{
    Output out;
    auto once = ticker("a");
    once.scroll.repeat = false;
    out.show(slide(once));
    CHECK(out.presenter.is_moving());
    out.presenter.scroll_for_test(20000);
    CHECK_FALSE(out.presenter.is_moving());
    CHECK(out.words_at() == -1);

    auto over = seventhslide::test::plain_frame(SceneMode::Freeform, k_canvas.width(),
                                                k_canvas.height(), "#101010");
    over.stack_id = "front";
    auto under = slide(ticker("a"));
    under.stack_id = "back";
    over.stacked_below = {seventhslide::scene::share_frame(under)};
    out.show(over);
    CHECK_FALSE(out.presenter.is_moving());
}

TEST_CASE("Words that build in set off as they do", "[render][scroll][builds]")
{
    Output out;
    out.show(slide(ticker("before", "World")));
    auto frame = slide(ticker("a"));
    frame.objects.front().builds = {{.effect = seventhslide::canvas::AnimationEffect::Appear,
                                     .start_ms = 1000}};
    frame.builds_end_ms = 1000;
    frame.unfilled.emplace();
    out.show(frame);
    out.presenter.scroll_for_test(1000);
    out.presenter.set_fade_progress_for_test(1.0);
    CHECK(out.words_at() == -1);
    out.presenter.scroll_for_test(2000);
    CHECK(out.words_at() > 590);
    CHECK(out.words_at() < 620);

    // Other words read once it is in set off at once.
    frame.objects.front().text = ticker("a", "World");
    frame.linked = std::make_shared<seventhslide::canvas::LinkedWords>();
    out.show(frame);
    CHECK_FALSE(out.presenter.is_fading());
    out.presenter.scroll_for_test(2000);
    CHECK(out.words_at() > 590);
    CHECK(out.words_at() < 620);
}
