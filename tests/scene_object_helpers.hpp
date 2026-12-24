#pragma once

// Canvas objects the tests place by hand.

#include <seventhslide/canvas/object.hpp>

#include <string>
#include <utility>

namespace seventhslide::test {

/// An object of ``type`` at ``x``, ``y``, ``w`` by ``h``: ``freeform::Object``
/// for one on a slide.
template <class Object = canvas::Object>
[[nodiscard]] Object placed(canvas::ObjectType type, double x, double y, double w, double h,
                            std::string id = {})
{
    Object obj;
    obj.id = std::move(id);
    obj.type = type;
    obj.x = x;
    obj.y = y;
    obj.w = w;
    obj.h = h;
    return obj;
}

/// A clock object laid out from the top left, as a theme's chrome is.
[[nodiscard]] inline canvas::Object scene_clock()
{
    canvas::Object clock;
    clock.type = canvas::ObjectType::Clock;
    clock.text_align = "left";
    clock.vertical_align = "top";
    return clock;
}

}  // namespace seventhslide::test
