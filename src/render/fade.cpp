#include <seventhslide/render/fade.hpp>

#include <algorithm>

namespace seventhslide::render {

namespace {

/// ``a`` and ``b`` paint the same, however a video of theirs comes round to
/// its start: that is the player's, in the pictures it makes. It binds every
/// field, as ``same_but_objects`` does.
[[nodiscard]] bool same_background(const scene::SceneBackground& a, const scene::SceneBackground& b)
{
    [[maybe_unused]] const auto& [type, color, image, video, video_loop_fade_ms] = a;
    return a.type == b.type && a.color == b.color && a.image == b.image && a.video == b.video;
}

/// ``a`` and ``b`` are the same but for their title text and objects, which
/// ``difference`` compares. Freeze, the timers the clocks read and whether the
/// background blanks are not new content: a change to them fades nothing. The
/// stacks below are layers of their own (the top stack's layer is the output's
/// whole frame).
///
/// It names every field it compares, and first binds every field a frame has
/// by name, compared or not: a field added to the frame, or one taken away,
/// stops that binding compiling, until this says whether it counts.
[[nodiscard]] bool same_but_objects(const scene::SceneFrame& a, const scene::SceneFrame& b)
{
    [[maybe_unused]] const auto& [output_id, output_name, canvas_width, canvas_height, mode,
                                  slide_index, stack_id, is_blank, is_frozen,
                                  background, background_blanks, text, overlay, objects, unfilled,
                                  linked, image, video, web, live, media_stand_in, stacked_below,
                                  clock_timers,
                                  content_transition, builds_end_ms, background_transition] = a;
    return a.output_id == b.output_id && a.output_name == b.output_name
           && a.canvas_width == b.canvas_width && a.canvas_height == b.canvas_height
           && a.mode == b.mode && a.slide_index == b.slide_index && a.stack_id == b.stack_id
           && a.is_blank == b.is_blank
           && same_background(a.background, b.background) && a.text == b.text && a.image == b.image
           && a.video == b.video && a.web == b.web && a.live == b.live
           && a.media_stand_in == b.media_stand_in
           && a.content_transition == b.content_transition
           && a.builds_end_ms == b.builds_end_ms
           && a.background_transition == b.background_transition;
}

/// How ``b`` differs from ``a``, the frame before it.
enum class Difference {
    None,
    /// The stage message alone: sent, changed or taken down.
    Message,
    /// The words of linked boxes, read or read again.
    Linked,
    Content,
};

[[nodiscard]] Difference difference(const scene::SceneFrame& a, const scene::SceneFrame& b)
{
    if (!same_but_objects(a, b)) {
        return Difference::Content;
    }
    if (a.overlay == b.overlay && a.objects == b.objects) {
        return Difference::None;
    }
    if (!a.unfilled || a.unfilled != b.unfilled) {
        return Difference::Content;
    }
    return a.linked == b.linked ? Difference::Message : Difference::Linked;
}

[[nodiscard]] bool paints_nothing(const scene::SceneBackground& bg) noexcept
{
    return bg.type == layout::BackgroundType::Transparent;
}

}  // namespace

FadePresentAction FadePresenter::present(scene::SharedSceneFrame next)
{
    duration_ms_ = std::max(next->content_transition.length_ms(), next->builds_end_ms);
    const auto differs = current_ ? difference(*current_, *next) : Difference::Content;
    if (differs == Difference::None) {
        // Keep the latest freeze and timers.
        current_ = std::move(next);
        return FadePresentAction::Noop;
    }
    if (differs == Difference::Linked && is_fading()) {
        current_ = std::move(next);
        return FadePresentAction::Reword;
    }
    if (differs == Difference::Message || differs == Difference::Linked) {
        // The slide is the one already in: its transition and builds do not
        // play again. A change still under way is finished.
        return change(std::move(next), false);
    }
    // A blank (the operator's) coming or going is a change like any other:
    // it plays the incoming frame's transition, which core makes the
    // slide's own (PlayerController::settle).
    return change(std::move(next), duration_ms_ > 0);
}

FadePresentAction BackgroundFadePresenter::present(scene::SceneBackground next,
                                                   const model::Transition& spec)
{
    // What a blank took paints nothing, whichever it was.
    if (current_
        && (same_background(*current_, next)
            || (paints_nothing(*current_) && paints_nothing(next)))) {
        return FadePresentAction::Noop;
    }
    if (spec.plays() && current_ && outgoing() && same_background(*outgoing(), next)
        && (paints_nothing(*current_) || paints_nothing(next))) {
        return turn_back();
    }
    last_spec_ = spec;
    return change(std::move(next), spec.plays());
}

}  // namespace seventhslide::render
