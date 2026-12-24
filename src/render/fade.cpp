#include <seventhslide/render/fade.hpp>

#include <algorithm>

namespace seventhslide::render {

FadeConfig fade_config_from_spec(const model::Transition& spec) noexcept
{
    FadeConfig cfg;
    cfg.enable = spec.plays();
    cfg.duration_ms = spec.duration_ms;
    return cfg;
}

FadeConfig fade_config_of(const scene::SceneFrame& frame) noexcept
{
    FadeConfig cfg = fade_config_from_spec(frame.content_transition);
    if (frame.builds_end_ms > 0) {
        cfg.duration_ms = std::max(cfg.enable ? cfg.duration_ms : 0, frame.builds_end_ms);
        cfg.enable = true;
    }
    return cfg;
}

namespace {

// The two comparisons below name every field they compare. Each first binds
// every field of its type by name, compared or not: a field added to the type,
// or one taken away, stops that binding compiling, until the comparison says
// whether it counts.

/// ``a`` and ``b`` show the same video, whatever its clock (position,
/// playing): the picture arrives separately, as the player makes it.
[[nodiscard]] bool same_video(const scene::SceneVideoMedia& a, const scene::SceneVideoMedia& b)
{
    [[maybe_unused]] const auto& [source, url, loop, autoplay, position_sec, area] = a;
    return a.source == b.source && a.url == b.url && a.loop == b.loop && a.area == b.area;
}

/// ``a`` and ``b`` are the same but for their title text and objects, which
/// ``difference`` compares. Freeze, the video's playback clock, the timers the
/// clocks read and whether the background blanks are not new content: a change
/// to them fades nothing. The stacks below are layers of their own (the top
/// stack's layer is the output's whole frame).
[[nodiscard]] bool same_but_objects(const scene::SceneFrame& a, const scene::SceneFrame& b)
{
    [[maybe_unused]] const auto& [output_id, output_name, canvas_width, canvas_height, mode,
                                  slide_index, stack_id, transition_key, is_blank, is_frozen,
                                  background, background_blanks, text, overlay, objects, unfilled,
                                  image, video, web, live, media_stand_in, stacked_below,
                                  clock_timers,
                                  content_transition, builds_end_ms, background_transition] = a;
    const bool videos_same = a.video.has_value() == b.video.has_value()
                             && (!a.video || same_video(*a.video, *b.video));
    return a.output_id == b.output_id && a.output_name == b.output_name
           && a.canvas_width == b.canvas_width && a.canvas_height == b.canvas_height
           && a.mode == b.mode && a.slide_index == b.slide_index && a.stack_id == b.stack_id
           && a.transition_key == b.transition_key && a.is_blank == b.is_blank
           && a.background == b.background && a.text == b.text && a.image == b.image
           && videos_same && a.web == b.web && a.live == b.live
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
    return a.unfilled && a.unfilled == b.unfilled ? Difference::Message : Difference::Content;
}

[[nodiscard]] bool paints_nothing(const scene::SceneBackground& bg) noexcept
{
    return bg.type == layout::BackgroundType::Transparent;
}

}  // namespace

FadePresentAction FadePresenter::present(scene::SharedSceneFrame next)
{
    last_config_ = fade_config_of(*next);
    const auto differs = current_ ? difference(*current_, *next) : Difference::Content;
    if (differs == Difference::None) {
        // Keep the latest freeze and video clock.
        current_ = std::move(next);
        return FadePresentAction::Noop;
    }
    if (differs == Difference::Message) {
        // The slide is the one already in: its transition and builds do not
        // play again. A change still under way is finished.
        return change(std::move(next), false);
    }
    // A blank (the operator's) coming or going is a change like any other:
    // it plays the incoming frame's transition, which core makes the
    // slide's own (PlayerController::settle).
    return change(std::move(next), last_config_.enable);
}

FadePresentAction BackgroundFadePresenter::present(scene::SceneBackground next,
                                                   const model::Transition& spec)
{
    // What a blank took paints nothing, whichever it was.
    if (current_ == next || (current_ && paints_nothing(*current_) && paints_nothing(next))) {
        return FadePresentAction::Noop;
    }
    if (spec.plays() && is_fading() && current_ && outgoing() == next
        && (paints_nothing(*current_) || paints_nothing(next))) {
        return turn_back();
    }
    last_spec_ = spec;
    return change(std::move(next), spec.plays());
}

}  // namespace seventhslide::render
