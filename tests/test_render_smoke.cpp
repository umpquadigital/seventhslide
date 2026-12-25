#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "fixture_files.hpp"
#include "font_fixtures.hpp"
#include "pixel_compare.hpp"
#include "scene_test_helpers.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/layout/qt_text_measurer.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/session/session.hpp>

#include <nlohmann/json.hpp>

#include <QColor>
#include <QImage>
#include <QRect>
#include <QtGlobal>

#include <cstdlib>
#include <string>
#include <utility>

using seventhslide::test::count_ink;
using seventhslide::test::count_ink_in;
using seventhslide::test::ink_box;
using seventhslide::test::load_json;
using seventhslide::test::mean_abs_diff;

namespace {

using seventhslide::test::fixtures_dir;
using seventhslide::test::oracle_dir;
using seventhslide::test::solid_image;

struct RenderedSong {
    seventhslide::scene::SceneFrame frame;
    QImage image;
};

/// The first line of ``oracle``'s song on its output, or the output blanked:
/// in the shipped fonts, the same on every computer.
[[nodiscard]] RenderedSong render_song(const nlohmann::json& oracle, bool blank = false)
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);
    seventhslide::session::Session session(measurer);
    session.set_outputs({seventhslide::test::oc_from_oracle(oracle.at("outputs").at(0))});

    const auto& input = oracle.at("input");
    const seventhslide::model::Song song{.title = input.value("title", ""),
                                         .lyrics = input.at("lyrics").get<std::string>(),
                                         .verse_order = input.value("verse_order", "")};
    session.play_song(song);
    session.set_global_blank(blank);

    auto frames = session.scene_frames();
    REQUIRE_FALSE(frames.empty());
    auto frame = std::move(frames.front());
    // A see-through background still needs a stage to be seen on.
    if (frame.background.type == seventhslide::layout::BackgroundType::Transparent) {
        frame.background.type = seventhslide::layout::BackgroundType::Color;
        frame.background.color = "#000000";
    }
    seventhslide::render::SceneResources resources;
    resources.faces = &measurer.faces();
    QImage image = seventhslide::render::render_scene_frame_image(
        frame, frame.canvas_width, frame.canvas_height, QColor(Qt::black), resources);
    return {std::move(frame), std::move(image)};
}

}  // namespace

TEST_CASE("Render smoke: fixture songs render 1080p with ink", "[render][render_smoke]")
{
    seventhslide::test::ensure_qt_application();
    const auto manifest = load_json(oracle_dir() / "manifest.json");

    for (const auto& id_j : manifest.at("fixtures")) {
        const auto id = id_j.get<std::string>();
        INFO(id);
        const auto oracle = load_json(oracle_dir() / (id + ".json"));
        const auto result = render_song(oracle);

        REQUIRE(result.image.width() == 1920);
        REQUIRE(result.image.height() == 1080);
        REQUIRE(count_ink(result.image) > 200);

        // Text should land inside the lyrics box from the resolved style.
        REQUIRE(result.frame.text);
        const auto& box = result.frame.text->box;
        REQUIRE(count_ink_in(result.image, QRect(box.x, box.y, box.width, box.height)) > 100);

        // Determinism: second render matches the first.
        REQUIRE(render_song(oracle).image == result.image);

        // The golden picture: written when asked to, else compared with.
        const auto golden_path = fixtures_dir("render_smoke") / (id + "_line0.png");
        if (qEnvironmentVariableIntValue("SEVENTHSLIDE_UPDATE_RENDER_SMOKE") != 0) {
            REQUIRE(result.image.save(QString::fromStdString(golden_path.string()), "PNG"));
        } else {
            const QImage golden(QString::fromStdString(golden_path.string()));
            REQUIRE_FALSE(golden.isNull());
            const QRect drawn = ink_box(result.image);
            const QRect wanted = ink_box(golden);
            // Computers draw one font's edges a little apart.
            constexpr int k_margin = 4;
            CHECK(std::abs(drawn.left() - wanted.left()) <= k_margin);
            CHECK(std::abs(drawn.top() - wanted.top()) <= k_margin);
            CHECK(std::abs(drawn.right() - wanted.right()) <= k_margin);
            CHECK(std::abs(drawn.bottom() - wanted.bottom()) <= k_margin);
        }
    }
}

TEST_CASE("Render smoke: blank clears text ink", "[render][render_smoke]")
{
    seventhslide::test::ensure_qt_application();
    const auto oracle = load_json(oracle_dir() / "song_simple_v1.json");
    const auto live = render_song(oracle);
    const auto blank = render_song(oracle, true);

    REQUIRE(count_ink(live.image) > count_ink(blank.image));
    REQUIRE(blank.frame.is_blank);
    // Blank keeps background only - near-zero ink on a solid black stage.
    REQUIRE(count_ink(blank.image) < 50);
}

TEST_CASE("Render smoke: pixel_compare detects differences", "[render]")
{
    seventhslide::test::ensure_qt_application();
    const QImage black = solid_image({64, 64}, Qt::black, QImage::Format_RGB32);
    const QImage white = solid_image({64, 64}, Qt::white, QImage::Format_RGB32);
    REQUIRE(mean_abs_diff(black, black.copy()) == Catch::Approx(0.0));
    REQUIRE(mean_abs_diff(black, white) > 200.0);
}
