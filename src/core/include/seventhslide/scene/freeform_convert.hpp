#pragma once

// Snapshot a live song/Bible build, or library pictures, into a Freeform
// document. One-way: the original is untouched.
//
// It lives beside the scene builder because it bakes what the scene paints:
// each object is a frame's text box, rows and chrome, read through the same
// builder calls the audience frame uses.

#include "seventhslide/build/slide_builder.hpp"
#include "seventhslide/freeform/document.hpp"
#include "seventhslide/layout/text_measurer.hpp"
#include "seventhslide/model/library.hpp"
#include "seventhslide/model/output_config.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::scene {

struct FreeformConvertOptions {
    std::string name;
    /// The song's or passage's values (``SceneExtras::values``). The snapshot
    /// fills them in: a Freeform document has no song to read them from later.
    std::map<std::string, std::string> values;
};

/// Bake ``built`` slides (already wrapped) into objects. Always line-control,
/// title overlays, and on each slide its own copy of the background it was
/// built with (freeform::background_copy_of): a song's theme chips may change
/// it from one slide to the next. A picture or video a theme owns is named by
/// its ``/static/theme_backgrounds/...`` URL, which the caller copies into the
/// library before saving.
[[nodiscard]] freeform::Document document_from_build(
    const build::SlideBuildResult& built,
    const std::vector<model::OutputConfig>& outputs,
    layout::ITextMeasurer& measurer,
    const FreeformConvertOptions& opts);

/// ``pictures`` as a document called ``name``: a slide for each on every
/// output, in order, as the picture plays there by itself, but numbered among
/// them. That is on black, in the theme's image area, among the theme's other
/// elements and changing by its image transition. ``built`` is the build an
/// image plays with: no content, its themes picked for an image.
/// ``organization_name`` fills its token.
[[nodiscard]] freeform::Document document_from_pictures(
    const build::SlideBuildResult& built,
    const std::vector<model::OutputConfig>& outputs,
    layout::ITextMeasurer& measurer,
    std::string name,
    std::string_view organization_name,
    const std::vector<model::MediaFile>& pictures);

}  // namespace seventhslide::scene
