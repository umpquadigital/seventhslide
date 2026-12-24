#include "seventhslide/session/section_play.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/section.hpp"
#include "seventhslide/session/session.hpp"

#include <algorithm>
#include <iterator>

namespace seventhslide::session {

namespace {

/// ``item`` is video or sound that stops at its end: it plays to it. One
/// that loops, or waits to be played, never ends by itself.
bool plays_to_end(const model::ServiceItem& item)
{
    const auto kind = model::content_kind_from_string(item.item_type);
    return (kind == model::ContentKind::Video || kind == model::ContentKind::Audio)
        && json::bool_or(item.data, "autoplay", true) && !json::bool_or(item.data, "loop", false);
}

} // namespace

SectionPlay::SectionPlay(Session& session, IStepTimer& timer)
    : session_(session)
    , timer_(timer)
{
}

bool SectionPlay::start(std::int64_t divider_id)
{
    stop(divider_id);
    const int divider_row = session_.service_row_of(divider_id);
    if (divider_row < 0
        || session_.service_items()[static_cast<std::size_t>(divider_row)].item_type
               != model::k_item_type_divider) {
        return false;
    }
    Run run;
    if (!land_first(run, rows_under(divider_row), divider_row)) {
        return false;
    }
    runs_.push_back(std::move(run));
    return true;
}

void SectionPlay::stop(std::int64_t divider_id)
{
    const auto it = std::ranges::find(runs_, divider_id, &Run::divider_id);
    if (it == runs_.end()) {
        return;
    }
    const Run gone = *it;
    runs_.erase(it);
    end(gone);
}

std::vector<std::int64_t> SectionPlay::playing() const
{
    std::vector<std::int64_t> out;
    out.reserve(runs_.size());
    for (const auto& run : runs_) {
        out.push_back(run.divider_id);
    }
    return out;
}

void SectionPlay::stepped(const std::vector<StackAdvance>& steps)
{
    if (runs_.empty()) {
        return;
    }
    for (const auto& step : steps) {
        if (step.tick.exhausted) {
            ran_out_.insert(step.stack_id);
        }
    }
}

bool SectionPlay::check()
{
    bool changed = false;
    const auto& items = session_.service_items();
    for (std::size_t i = 0; i < runs_.size();) {
        auto& run = runs_[i];
        const int row = session_.service_row_of(run.item_id);
        const int divider_row = row < 0 ? -1 : divider_over(row);
        const bool held = divider_row >= 0
                       && items[static_cast<std::size_t>(divider_row)].item_id == run.divider_id
                       && session_.service_item_index_on(run.stack_id) == row && paced(run);
        if (held && !done(run)) {
            ++i;
            continue;
        }
        changed = true;
        if (held && go_on(run, row, divider_row)) {
            ++i;
            continue;
        }
        const Run gone = run;
        runs_.erase(runs_.begin() + static_cast<std::ptrdiff_t>(i));
        end(gone);
    }
    ran_out_.clear();
    return changed;
}

bool SectionPlay::land(Run& run, int row, int divider_row)
{
    // Landing changes what stacks show, never the rows.
    const auto& items = session_.service_items();
    const auto& item = items[static_cast<std::size_t>(row)];
    const auto& divider = items[static_cast<std::size_t>(divider_row)];
    if (!item.item_id || !divider.item_id) {
        return false;
    }
    const auto slot = session_.select_service_item(row, false, Land::Section);
    if (!slot || session_.service_item_index_on(slot->stack_id) != row) {
        return false;
    }
    std::ranges::copy(session_.also_play_set(*item.item_id), std::back_inserter(run.companions));
    run.divider_id = *divider.item_id;
    run.item_id = *item.item_id;
    run.stack_id = slot->stack_id;
    run.to_end = plays_to_end(item);
    run.pace = {};
    run.pace.enabled = !run.to_end;
    run.pace.interval_ms = model::section_of(divider).advance_ms;
    session_.set_auto_advance(run.stack_id, run.pace);
    timer_.came_in(run.stack_id);
    ran_out_.erase(run.stack_id);
    return true;
}

bool SectionPlay::land_first(Run& run, std::span<const int> rows, int divider_row)
{
    const auto& items = session_.service_items();
    return std::ranges::any_of(rows, [&](int row) {
        const auto id = items[static_cast<std::size_t>(row)].item_id;
        const bool shown = id && std::ranges::find(run.companions, *id) != run.companions.end();
        return !shown && land(run, row, divider_row);
    });
}

bool SectionPlay::go_on(Run& run, int row, int divider_row)
{
    const auto& items = session_.service_items();
    const auto section = model::section_of(items[static_cast<std::size_t>(divider_row)]);
    auto rows = rows_under(divider_row);
    const auto after = std::next(std::ranges::find(rows, row));
    if (land_first(run, {after, rows.end()}, divider_row)) {
        return true;
    }
    run.companions.clear();
    if (section.loop) {
        return land_first(run, {rows.begin(), after}, divider_row);
    }
    if (!section.play_next) {
        return false;
    }
    while (true) {
        divider_row += 1 + static_cast<int>(rows.size());
        if (divider_row >= static_cast<int>(items.size())) {
            return false;
        }
        const auto next = items[static_cast<std::size_t>(divider_row)].item_id;
        if (next && std::ranges::find(runs_, *next, &Run::divider_id) != runs_.end()) {
            return false;
        }
        rows = rows_under(divider_row);
        if (land_first(run, rows, divider_row)) {
            return true;
        }
    }
}

void SectionPlay::end(const Run& run)
{
    // Settings someone else made stand.
    auto state = session_.auto_advance(run.stack_id);
    if (!state.enabled || state != run.pace
        || std::ranges::find(runs_, run.stack_id, &Run::stack_id) != runs_.end()) {
        return;
    }
    state.enabled = false;
    session_.set_auto_advance(run.stack_id, state);
    timer_.settings_set(run.stack_id);
}

bool SectionPlay::paced(const Run& run) const
{
    auto state = session_.auto_advance(run.stack_id);
    if (ran_out_.contains(run.stack_id)) {
        state.enabled = run.pace.enabled;  // the session switched it off
    }
    return state == run.pace;
}

bool SectionPlay::done(const Run& run) const
{
    return run.to_end ? session_.program_media_ended(run.stack_id) : ran_out_.contains(run.stack_id);
}

int SectionPlay::divider_over(int row) const
{
    const auto& items = session_.service_items();
    for (int r = row - 1; r >= 0; --r) {
        if (items[static_cast<std::size_t>(r)].item_type == model::k_item_type_divider) {
            return r;
        }
    }
    return -1;
}

std::vector<int> SectionPlay::rows_under(int divider_row) const
{
    const auto& items = session_.service_items();
    std::vector<int> rows;
    for (int r = divider_row + 1;
         r < static_cast<int>(items.size())
         && items[static_cast<std::size_t>(r)].item_type != model::k_item_type_divider;
         ++r) {
        rows.push_back(r);
    }
    return rows;
}

} // namespace seventhslide::session
