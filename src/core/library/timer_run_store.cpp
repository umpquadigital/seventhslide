#include "seventhslide/library/timer_run_store.hpp"

#include "seventhslide/json/read.hpp"

#include <cstdint>
#include <optional>
#include <utility>

namespace seventhslide::library {
namespace {

/// The largest time a run holds, some three thousand years: past any real
/// one, and far enough from the type's own limit to add and subtract.
constexpr std::int64_t k_max_ms = 100'000'000'000'000;

/// ``run[key]``, a whole number from 0 to ``k_max_ms``.
[[nodiscard]] std::optional<std::int64_t> ms_in(const nlohmann::json& run, const char* key)
{
    const auto* v = json::find(run, key);
    if (v == nullptr || !v->is_number_integer()) {
        return std::nullopt;
    }
    // One past int64 reads as unsigned, and would wrap.
    if (v->is_number_unsigned() && v->get<std::uint64_t>() > static_cast<std::uint64_t>(k_max_ms)) {
        return std::nullopt;
    }
    const auto ms = v->get<std::int64_t>();
    return ms >= 0 && ms <= k_max_ms ? std::optional(ms) : std::nullopt;
}

[[nodiscard]] std::optional<TimerRun> run_from_json(const nlohmann::json& j)
{
    const auto at = ms_in(j, "at_ms");
    const auto elapsed = ms_in(j, "elapsed_ms");
    if (!at || !elapsed) {
        return std::nullopt;
    }
    return TimerRun{.running = json::bool_or(j, "running", false),
                    .counts_up = json::bool_or(j, "counts_up", false),
                    .at_ms = *at,
                    .elapsed_ms = *elapsed};
}

[[nodiscard]] nlohmann::json to_json(const TimerRun& run)
{
    return {{"running", run.running},
            {"counts_up", run.counts_up},
            {"at_ms", run.at_ms},
            {"elapsed_ms", run.elapsed_ms}};
}

}  // namespace

TimerRunStore::TimerRunStore(const std::filesystem::path& data_dir)
    : PerLibraryStore(data_dir / "timers.json")
{
}

TimerRuns TimerRunStore::load(std::string_view library_id) const
{
    TimerRuns out;
    const auto doc = read();
    const auto* lib = doc ? json::member(doc->at("libraries"), library_id) : nullptr;
    if (lib == nullptr || !lib->is_object()) {
        return out;
    }
    for (const auto& [uid, value] : lib->items()) {
        if (const auto run = run_from_json(value)) {
            out.emplace(uid, *run);
        }
    }
    return out;
}

bool TimerRunStore::save(std::string_view library_id, const TimerRuns& runs) const
{
    if (runs.empty()) {
        return remove_library(library_id);
    }
    auto doc = read();
    if (!doc) {
        return false;
    }
    auto lib = nlohmann::json::object();
    for (const auto& [uid, run] : runs) {
        lib[uid] = to_json(run);
    }
    doc->at("libraries")[library_id] = std::move(lib);
    return write(*doc);
}

}  // namespace seventhslide::library
