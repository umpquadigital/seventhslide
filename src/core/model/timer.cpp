#include "seventhslide/model/timer.hpp"

#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>

namespace seventhslide::model {
namespace {

using util::Named;

constexpr Named<TimerKind> k_timer_kinds[] = {
    {TimerKind::Countdown, "countdown"},
    {TimerKind::CountdownTo, "countdown_to"},
    {TimerKind::Elapsed, "elapsed"},
};

} // namespace

std::string_view to_string(TimerKind kind) noexcept
{
    return util::name_of(k_timer_kinds, kind);
}

TimerKind timer_kind_from_string(std::string_view name) noexcept
{
    return util::value_of(k_timer_kinds, name);
}

Timer normalized(Timer timer)
{
    timer.name = util::trim(timer.name);
    timer.length_s = std::clamp(timer.length_s, 1, k_timer_max_length_s);
    timer.limit_s = std::clamp(timer.limit_s, 0, k_timer_max_length_s);
    timer.time_of_day_s = std::clamp(timer.time_of_day_s, 0, k_seconds_a_day - 1);
    return timer;
}

} // namespace seventhslide::model
