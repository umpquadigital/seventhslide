#pragma once

// Content and background transitions of one stack's picture.
// Content changes by the incoming frame's transition whatever changed: a slide,
// or the item, content kind and all, or a blank coming or going.
// A stage message alone comes and goes at once.
// Backgrounds change only when the fill payload does.
// Seam: plain C++20 (no Qt).

#include "seventhslide/model/transition.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace seventhslide::render {

struct FadeConfig {
    bool enable = false;
    int duration_ms = 500;

    [[nodiscard]] bool operator==(const FadeConfig&) const noexcept = default;
};

[[nodiscard]] FadeConfig fade_config_from_spec(const model::Transition& spec) noexcept;
/// How ``frame`` comes in: its transition, and as long as its builds take
/// when they outlast it. Builds alone still make it a change.
[[nodiscard]] FadeConfig fade_config_of(const scene::SceneFrame& frame) noexcept;

enum class FadePresentAction {
    Noop,       // identical to current settled frame
    Snap,       // show next immediately
    StartFade,  // crossfade outgoing -> next
};

/**
 * What shows, and while it changes also what it changes from. A change that
 * plays starts a fade from one to the other; one that does not, or the first
 * thing shown, is there at once.
 *
 * ``progress`` 0 = fully outgoing, 1 = fully current. ``T`` is empty (tests
 * false) for nothing.
 */
template <class T>
class Crossfade {
public:
    /// 1 finishes it.
    void set_progress(double t) noexcept
    {
        hold_progress(t);
        if (progress_ >= 1.0) {
            finish();
        }
    }
    /// ``t`` without finishing at 1: the transition is in, its builds play on.
    void hold_progress(double t) noexcept
    {
        if (fading_) {
            progress_ = std::clamp(t, 0.0, 1.0);
        }
    }
    void finish() noexcept
    {
        outgoing_ = T{};
        fading_ = false;
        progress_ = 1.0;
    }

    [[nodiscard]] bool is_fading() const noexcept { return fading_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] const T& current() const noexcept { return current_; }
    [[nodiscard]] const T& outgoing() const noexcept { return outgoing_; }

protected:
    /// Show ``next``, fading to it when the change ``plays``.
    [[nodiscard]] FadePresentAction change(T next, bool plays)
    {
        finish();
        if (plays && current_) {
            outgoing_ = std::move(current_);
            fading_ = true;
            progress_ = 0.0;
        }
        current_ = std::move(next);
        return fading_ ? FadePresentAction::StartFade : FadePresentAction::Snap;
    }

    /// Go back to what it is changing from, from where it stands: over
    /// already when it had not set out.
    [[nodiscard]] FadePresentAction turn_back() noexcept
    {
        std::swap(current_, outgoing_);
        set_progress(1.0 - progress_);
        return fading_ ? FadePresentAction::StartFade : FadePresentAction::Snap;
    }

    T current_{};

private:
    T outgoing_{};
    bool fading_ = false;
    double progress_ = 1.0;
};

/**
 * One stack's content fade on an output. A frame handed in may carry the
 * stacks below it (the top stack's is the output's whole frame); they are
 * layers of their own, and do not count here.
 *
 * A frame plays its own transition, whatever changed: another slide, another
 * item or content kind, a blank. A stage message alone comes and goes at once.
 */
class FadePresenter : public Crossfade<scene::SharedSceneFrame> {
public:
    [[nodiscard]] FadePresentAction present(scene::SharedSceneFrame next);

    [[nodiscard]] FadeConfig last_config() const noexcept { return last_config_; }

private:
    FadeConfig last_config_;
};

/// The background's own fade: only when what it paints changes. One coming
/// from nothing or going to it, asked back, turns back where it stands by the
/// transition it was playing; its ``progress`` is then above 0 from the start.
class BackgroundFadePresenter : public Crossfade<std::optional<scene::SceneBackground>> {
public:
    [[nodiscard]] FadePresentAction present(scene::SceneBackground next,
                                            const model::Transition& spec);

    /// The transition the background is changing by.
    [[nodiscard]] const model::Transition& last_spec() const noexcept { return last_spec_; }

private:
    model::Transition last_spec_;
};

}  // namespace seventhslide::render
