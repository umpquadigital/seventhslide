#include "freeform_slide_render.hpp"

#include <seventhslide/freeform/tokens.hpp>
#include <seventhslide/scene/scene_builder.hpp>

#include <limits>
#include <string>
#include <utility>

namespace seventhslide::app {

build::SlideBuildResult build_freeform_slides(const freeform::Document& doc,
                                              const std::vector<model::OutputConfig>& outputs,
                                              const std::vector<std::string>& theme_priority,
                                              std::string_view organization_name,
                                              PreviewResources& previews)
{
    build::SlideBuildInput in;
    in.kind = build::BuildKind::Freeform;
    in.selection.kind = model::ContentKind::Freeform;
    in.selection.theme_priority = theme_priority;
    in.freeform = doc;
    freeform::set_organization_name(in.freeform, organization_name);
    return build::build_slides(in, outputs, previews.measurer());
}

render::StillPaint freeform_slide_still(const build::OutputRuntime& rt,
                                        geom::CanvasSize canvas,
                                        int slide_index,
                                        QSize size,
                                        PreviewResources& previews)
{
    auto frame = scene::build_scene_frame({
        .runtime = rt,
        .mode = scene::SceneMode::Freeform,
        .canvas_width = canvas.width,
        .canvas_height = canvas.height,
        .slide_index = slide_index,
        .extras = {.message = std::string(scene::k_sample_message)},
        .measurer = &previews.measurer(),
        // A slide's picture is the slide fully built.
        .step = std::numeric_limits<int>::max(),
    });
    return previews.still(std::move(frame), size);
}

}  // namespace seventhslide::app
