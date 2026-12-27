#pragma once

// Theme designer draft preview: SceneFrame from in-memory style +
// fixture sample content, laid out as a live slide is.

#include "seventhslide/geom/canvas.hpp"
#include "seventhslide/layout/text_measurer.hpp"
#include "seventhslide/scene/scene_frame.hpp"
#include "seventhslide/theme/theme_elements.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::scene {

/**
 * Build a paint frame for the theme designer stage.
 *
 * A text theme's ``style`` comes through ``isolate_text_preview_style`` (a
 * transparent surface) or ``text_over_background_style``. Without a
 * ``context`` the frame is a background theme's fill alone.
 *
 * A media design's area (``Image``, ``Video``, ``Web``, ``Live``) is placed as
 * at showtime (``place_frame_media``), with a ``media_stand_in`` naming what
 * plays there.
 *
 * ``designer_stage`` marks the live designer preview rather than a gallery
 * thumbnail: a picture element with no picture yet gets a stand-in so it can
 * be seen and picked, and ``suppress_id`` leaves out the one element the
 * designer is drawing itself. ``organization_name`` fills its token on a
 * gallery thumbnail.
 */
[[nodiscard]] SceneFrame build_theme_draft_frame(
    const nlohmann::json& style,
    std::optional<theme::ElementContext> context,
    layout::ITextMeasurer& measurer,
    int canvas_width = geom::k_reference_canvas.width,
    int canvas_height = geom::k_reference_canvas.height,
    std::string_view output_name = "preview",
    bool designer_stage = false,
    std::string_view suppress_id = {},
    std::string_view organization_name = {});


/// A draft frame in three layers, for a drag on the designer stage: what
/// paints under the elements being dragged (the background with it), those
/// elements alone, and what paints over them. The stage moves the middle
/// layer with the pointer, so a drag shows the elements going with it.
struct DraftLayers {
    SceneFrame under;
    SceneFrame lifted;
    SceneFrame over;
};

/**
 * ``frame`` (a draft built from ``elements``) split around the elements
 * ``lifted_ids`` names, so the three paint exactly as the frame does.
 *
 * An object is found in the frame by its id; the body, a title box and the
 * media area by the z of the element they are laid out in. ``lifted`` and
 * ``over`` have no background of their own. None when a moved layer would
 * not show the drag truly: nothing in the frame is lifted, something not
 * lifted stacks between lifted elements, or a lifted element reaches past
 * the canvas (painting clips it).
 */
[[nodiscard]] std::optional<DraftLayers> split_draft_layers(
    const SceneFrame& frame,
    const std::vector<theme::Element>& elements,
    const std::set<std::string>& lifted_ids);

/// Drop background-surface keys so a text theme previews on transparency
/// (gallery thumbs checkerboard that; the designer stage paints the grid in QML),
/// not a partner song background.
[[nodiscard]] nlohmann::json isolate_text_preview_style(nlohmann::json text_style);

/// A text theme on a background theme's surface, as an output shows the pair
/// (``theme::resolve_styles``): ``text_style``'s own surface keys give way to
/// ``bg_style``'s. A ``bg_style`` with no surface keys leaves the default fill.
[[nodiscard]] nlohmann::json text_over_background_style(nlohmann::json text_style,
                                                        const nlohmann::json& bg_style);

}  // namespace seventhslide::scene
