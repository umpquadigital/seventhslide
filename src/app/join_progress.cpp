#include "join_progress.hpp"

#include <seventhslide/library/library.hpp>

#include <algorithm>
#include <exception>

namespace seventhslide::app {

std::int64_t joining_bytes_here(sync::SyncStore& store, const std::filesystem::path& media)
{
    std::int64_t parts = 0;
    try {
        for (const auto& part : store.parts()) {
            parts += part.size;
        }
    } catch (const std::exception&) {
        // a folder that will not list counts as nothing yet
    }
    return parts + library::media_bytes(media, true);
}

std::optional<double> join_progress(std::int64_t here, std::int64_t size, std::int64_t not_coming)
{
    const auto to_come = size - not_coming;
    if (to_come <= 0) {
        return std::nullopt;
    }
    return std::clamp(static_cast<double>(here) / static_cast<double>(to_come), 0.0, 1.0);
}

}  // namespace seventhslide::app
