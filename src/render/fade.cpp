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

// The two comparisons below name every field they compare, and leave out
// those that do not change what paints. Each first binds every field of its
// type by name, compared or not: a field added to the type, or one taken
// away, stops that binding compiling, until the comparison says whether it
// counts.

/// ``a`` and ``b`` show the same video, whatever its clock (position,
/// playing): the picture arrives separately, as the player makes it.
[[nodiscard]] bool same_video(const scene::SceneVideoMedia& a, const scene::SceneVideoMedia& b)
{
    [[maybe_unused]] const auto& [source, url, loop, autoplay, position_sec, area] = a;
    return a.source == b.source && a.url == b.url && a.loop == b.loop && a.area == b.area;
}

/// ``a`` and ``b`` differ at most in freeze, the video's playback clock, the
/// timers its clocks read, whether the background blanks and the stacks below.
/// The first four are not new content: a playing video, a timer started and a
/// freeze toggle fade nothing. The stacks below are layers of their own (the
/// top stack's layer is the output's whole frame).
[[nodiscard]] bool paints_same(const scene::SceneFrame& a, const scene::SceneFrame& b)
{
    [[maybe_unused]] const auto& [output_id, output_name, canvas_width, canvas_height, mode,
                                  slide_index, stack_id, transition_key, is_blank, is_frozen,
                                  background, background_blanks, text, overlay, objects, image,
                                  video, web, live, media_stand_in, stacked_below, clock_timers,
                                  content_transition, builds_end_ms, background_transition] = a;
    const bool videos_same = a.video.has_value() == b.video.has_value()
                             && (!a.video || same_video(*a.video, *b.video));
    return a.output_id == b.output_id && a.output_name == b.output_name
           && a.canvas_width == b.canvas_width && a.canvas_height == b.canvas_height
           && a.mode == b.mode && a.slide_index == b.slide_index && a.stack_id == b.stack_id
           && a.transition_key == b.transition_key && a.is_blank == b.is_blank
           && a.background == b.background && a.text == b.text && a.overlay == b.overlay
           && a.objects == b.objects && a.image == b.image && videos_same && a.web == b.web
           && a.live == b.live && a.media_stand_in == b.media_stand_in
           && a.content_transition == b.content_transition
           && a.builds_end_ms == b.builds_end_ms
           && a.background_transition == b.background_transition;
}

[[nodiscard]] bool paints_nothing(const scene::SceneBackground& bg) noexcept
{
    return bg.type == layout::BackgroundType::Transparent;
}

}  // namespace

FadePresentAction FadePresenter::present(scene::SharedSceneFrame next)
{
    last_config_ = fade_config_of(*next);
    if (current_ && paints_same(*current_, *next)) {
        // Keep the latest freeze and video clock.
        current_ = std::move(next);
        return FadePresentAction::Noop;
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
