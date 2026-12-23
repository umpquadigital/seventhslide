#include "seventhslide/link/media_plan.hpp"

#include "peer_internal.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::link {
namespace {

bool has_room(const MediaSource& source, std::int64_t size)
{
    return source.files < k_media_at_once && (size < k_large_media || source.large < k_large_at_once);
}

/// Whether a file on its way over ``over`` since ``since``, ``unwritten`` bytes of
/// it not written yet, may go to another.
bool may_leave(const MediaSource& over, FetchTable::Time since, std::int64_t unwritten, FetchTable::Time now)
{
    if (now - since < k_media_stretch) {
        return false;
    }
    const auto a_second = over.route.per_second.value_or(0);
    constexpr auto stretch = static_cast<double>(k_media_stretch.count());
    return static_cast<double>(unwritten) <= k_media_lost_seconds * a_second
           && (!over.route.per_second || static_cast<double>(over.left) >= stretch * a_second);
}

/// The one of ``may`` a file goes to; null when there is none.
MediaSource* best_of(const std::vector<MediaSource*>& may)
{
    MediaSource* best = nullptr;
    for (auto* source : may) {
        const bool outdone = std::ranges::any_of(may, [&](const MediaSource* s) { return goes_before(*s, *source); });
        if (!outdone && (best == nullptr || source->files < best->files)) {
            best = source;
        }
    }
    return best;
}

}  // namespace

bool goes_before(const MediaSource& a, const MediaSource& b)
{
    if (clearly_better(a.route, b.route)) {
        return true;
    }
    return !a.route.per_second && a.files == 0 && b.route.per_second && !clearly_better(b.route, a.route);
}

std::vector<MediaAsk> plan_media(MediaPlanAsk ask)
{
    std::vector<MediaAsk> out;
    const auto given = [&](const std::string& library, const std::string& path) {
        return std::ranges::any_of(out, [&](const MediaAsk& a) { return a.file.path == path && a.library == library; });
    };
    const auto any_room = [&] {
        return std::ranges::any_of(ask.sources, [](const MediaSource& s) { return has_room(s, 0); });
    };
    // To the best of the sources with room that may have it: ``only``, when
    // given, and those that go before ``over``, when given.
    const auto give = [&](const std::string& library, db::MediaDigest& file, const std::string& name,
                          FetchTable::Owner only, const MediaSource* over) {
        std::vector<MediaSource*> may;
        for (auto& source : ask.sources) {
            if (has_room(source, file.size) && source.libraries.contains(library)
                && !ask.table.blocked(library, source.by, name) && (only == nullptr || source.by == only)
                && (over == nullptr || goes_before(source, *over))) {
                may.push_back(&source);
            }
        }
        auto* to = best_of(may);
        if (to == nullptr) {
            return;
        }
        ++to->files;
        to->large += file.size >= k_large_media ? 1 : 0;
        out.push_back({to->by, library, std::move(file), over != nullptr ? over->by : nullptr});
    };
    for (auto& [library, files, only] : ask.wanted) {
        for (auto& file : files) {
            if (!any_room()) {
                return out;
            }
            const auto name = item("media", file.path);
            if (!ask.table.claimed(library, name) && !ask.at_work.contains({library, file.path})
                && !given(library, file.path)) {
                give(library, file, name, only, nullptr);
            }
        }
    }
    for (auto& [library, file, unwritten] : ask.on_way) {
        const auto name = item("media", file.path);
        const auto* fetch = ask.table.find(library, name);
        const auto over = fetch != nullptr ? std::ranges::find(ask.sources, fetch->owner, &MediaSource::by)
                                           : ask.sources.end();
        if (over != ask.sources.end() && may_leave(*over, fetch->since, unwritten, ask.now)) {
            give(library, file, name, nullptr, &*over);
        }
    }
    return out;
}

}  // namespace seventhslide::link
