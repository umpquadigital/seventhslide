#include "seventhslide/session/player_controller.hpp"

#include "seventhslide/util/find.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::session {

const OutputNavState* PlayerController::find_output(std::string_view output_id) const noexcept
{
    return util::find_by(outputs_, output_id, &OutputNavState::output_id);
}

void PlayerController::set_line_cursor(int line_index)
{
    line_cursor_ = line_index;
    for (auto& oc : outputs_) {
        oc.index = slide_at(oc, line_index);
    }
}

void PlayerController::reset_maps(std::vector<OutputNavState> outputs, int total_lines)
{
    outputs_ = std::move(outputs);
    total_lines_ = std::max(0, total_lines);
    set_line_cursor(0);
}

void PlayerController::apply_build_result(const build::SlideBuildResult& built)
{
    std::vector<OutputNavState> next;
    next.reserve(built.outputs.size());
    for (const auto& rt : built.outputs) {
        std::vector<int> steps;
        steps.reserve(rt.compiled_slides.size());
        for (const auto& slide : rt.compiled_slides) {
            steps.push_back(std::max(1, static_cast<int>(slide.steps.size())));
        }
        next.push_back({
            .output_id = rt.output_id,
            .line_to_slide = rt.line_to_slide,
            .index = rt.index,
            .slide_steps = std::move(steps),
        });
    }

    reset_maps(std::move(next), built.player.total_lines());
}

std::optional<int> PlayerController::find_next_change_line(int start, int direction) const
{
    for (int line = start + direction; line >= 0 && line < total_lines_; line += direction) {
        if (std::ranges::any_of(outputs_, [&](const OutputNavState& oc) {
                return slide_at(oc, line) != slide_at(oc, start);
            })) {
            return line;
        }
    }
    return std::nullopt;
}

int PlayerController::slide_at(const OutputNavState& oc, int line) noexcept
{
    const int* slide = util::at(oc.line_to_slide, line);
    return slide != nullptr ? *slide : oc.index;
}

int PlayerController::steps_of(const OutputNavState& oc, int slide) noexcept
{
    const int* steps = util::at(oc.slide_steps, slide);
    return steps != nullptr ? std::max(1, *steps) : 1;
}

int PlayerController::steps_at(int line) const noexcept
{
    int most = 1;
    for (const auto& oc : outputs_) {
        most = std::max(most, steps_of(oc, slide_at(oc, line)));
    }
    return most;
}

int PlayerController::step() const noexcept
{
    int most = 0;
    int step = 0;
    for (const auto& oc : outputs_) {
        const int n = steps_of(oc, oc.index);
        if (n > most) {
            most = n;
            step = oc.step;
        }
    }
    return step;
}

void PlayerController::move_to(int line, Arrive arrive)
{
    line_cursor_ = line;
    for (auto& oc : outputs_) {
        const int was = std::exchange(oc.index, slide_at(oc, line));
        oc.within = false;
        oc.transition.reset();
        if (oc.index == was) {
            // Its slide stays: as it was left, nothing playing again.
            oc.animate = false;
            continue;
        }
        oc.step = arrive == Arrive::Start ? 0 : steps_of(oc, oc.index) - 1;
        oc.animate = arrive == Arrive::Start;
    }
}

bool PlayerController::next_slide()
{
    if (outputs_.empty() || total_lines_ <= 0) {
        return false;
    }
    // A step first: each output whose slide has one left takes it.
    const bool stepping = std::any_of(outputs_.begin(), outputs_.end(), [](const OutputNavState& oc) {
        return oc.step + 1 < steps_of(oc, oc.index);
    });
    if (stepping) {
        for (auto& oc : outputs_) {
            oc.animate = oc.step + 1 < steps_of(oc, oc.index);
            oc.step += oc.animate ? 1 : 0;
            oc.within = true;
            oc.transition.reset();
        }
        return true;
    }
    const auto target = find_next_change_line(line_cursor_, 1);
    if (!target) {
        return false;
    }
    move_to(*target, Arrive::Start);
    return true;
}

bool PlayerController::prev_slide()
{
    if (outputs_.empty() || total_lines_ <= 0) {
        return false;
    }
    const bool stepping = std::any_of(outputs_.begin(), outputs_.end(), [](const OutputNavState& oc) {
        return oc.step > 0;
    });
    if (stepping) {
        for (auto& oc : outputs_) {
            oc.step = std::max(0, oc.step - 1);
            oc.animate = false;
            oc.within = true;
            oc.transition.reset();
        }
        return true;
    }
    if (line_cursor_ <= 0) {
        return false;
    }
    auto target = find_next_change_line(line_cursor_, -1);
    if (!target) {
        target = 0;
    }
    // The slide before, as it was left: fully built.
    move_to(*target, Arrive::Built);
    return true;
}

bool PlayerController::jump_to_line(int line_index)
{
    if (outputs_.empty() || line_index < 0 || line_index >= total_lines_) {
        return false;
    }
    move_to(line_index, Arrive::Start);
    return true;
}

void PlayerController::arrive(std::optional<model::Transition> how)
{
    for (auto& oc : outputs_) {
        oc.within = false;
        oc.animate = oc.step == 0;
        oc.transition = how;
    }
}

void PlayerController::settle(std::string_view output_id)
{
    for (auto& oc : outputs_) {
        if (output_id.empty() || oc.output_id == output_id) {
            oc.animate = false;
            oc.within = false;
            oc.transition.reset();
        }
    }
}

bool PlayerController::jump_to_step(int line, int step)
{
    if (outputs_.empty() || line < 0 || line >= total_lines_ || step < 0
        || step >= steps_at(line)) {
        return false;
    }
    line_cursor_ = line;
    for (auto& oc : outputs_) {
        const int was = std::exchange(oc.index, slide_at(oc, line));
        oc.within = oc.index == was;
        oc.step = std::min(step, steps_of(oc, oc.index) - 1);
        oc.animate = false;
        oc.transition.reset();
    }
    return true;
}

std::vector<std::pair<std::string, int>> PlayerController::steps() const
{
    std::vector<std::pair<std::string, int>> out;
    out.reserve(outputs_.size());
    for (const auto& oc : outputs_) {
        out.emplace_back(oc.output_id, oc.step);
    }
    return out;
}

void PlayerController::restore(int line, const std::vector<std::pair<std::string, int>>& steps)
{
    if (outputs_.empty() || total_lines_ <= 0) {
        return;
    }
    set_line_cursor(std::clamp(line, 0, total_lines_ - 1));
    for (auto& oc : outputs_) {
        const auto it = std::find_if(steps.begin(), steps.end(), [&oc](const auto& s) {
            return s.first == oc.output_id;
        });
        oc.step = it != steps.end() ? std::clamp(it->second, 0, steps_of(oc, oc.index) - 1) : 0;
        oc.animate = false;
        oc.within = false;
        oc.transition.reset();
    }
}

} // namespace seventhslide::session
