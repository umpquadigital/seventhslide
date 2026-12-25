#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/render/canvas_fit.hpp>

using Catch::Approx;
using seventhslide::render::fit_canvas;

TEST_CASE("The canvas fits whole in the viewport, centered", "[render]")
{
    struct Fit {
        int viewport_w, viewport_h;
        double scale, offset_x, offset_y;
    };
    const auto want = GENERATE(Fit{1920, 1080, 1, 0, 0},
                               Fit{3840, 2160, 2, 0, 0},
                               Fit{1280, 720, 2.0 / 3, 0, 0},
                               // Bars above and below, then at the sides.
                               Fit{1920, 1200, 1, 0, 60},
                               Fit{2560, 1080, 1, 320, 0},
                               // The tighter side sets the scale: the width, then the height.
                               Fit{800, 600, 800.0 / 1920, 0, 75},
                               Fit{1600, 600, 600.0 / 1080, 800.0 / 3, 0},
                               // No size yet: the canvas as it is.
                               Fit{0, 1080, 1, 0, 0});
    CAPTURE(want.viewport_w, want.viewport_h);
    const auto fit = fit_canvas(1920, 1080, want.viewport_w, want.viewport_h);
    CHECK(fit.scale == Approx(want.scale).margin(1e-9));
    CHECK(fit.offset_x == Approx(want.offset_x).margin(1e-9));
    CHECK(fit.offset_y == Approx(want.offset_y).margin(1e-9));
}
