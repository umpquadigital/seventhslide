#include "seventhslide/library/timer_run_store.hpp"

#include "seventhslide/json/read.hpp"

#include <utility>

namespace seventhslide::library {
namespace {

constexpr int k_store_version = 1;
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
    : file_(data_dir / std::string{k_timer_runs_filename})
{
}

std::filesystem::path TimerRunStore::file() const
{
    return file_.path();
}

std::optional<nlohmann::json> TimerRunStore::read() const
{
    const auto got = file_.read();
    if (!got.usable()) {
        return std::nullopt;
    }
    return json::object_or_empty(got.doc, "libraries");
}

bool TimerRunStore::write(nlohmann::json libraries) const
{
    nlohmann::json out{{"version", k_store_version}};
    if (!libraries.empty()) {
        out["libraries"] = std::move(libraries);
    }
    return file_.write(out);
}

TimerRuns TimerRunStore::load(std::string_view library_id) const
{
    TimerRuns out;
    const auto libraries = read();
    if (!libraries) {
        return out;
    }
    const auto* lib = json::member(*libraries, library_id);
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
    auto libraries = read();
    if (!libraries) {
        return false;
    }
    const std::string key(library_id);
    if (runs.empty()) {
        return libraries->erase(key) == 0 || write(std::move(*libraries));
    }
    auto lib = nlohmann::json::object();
    for (const auto& [uid, run] : runs) {
        lib[uid] = to_json(run);
    }
    (*libraries)[key] = std::move(lib);
    return write(std::move(*libraries));
}

bool TimerRunStore::remove_library(std::string_view library_id) const
{
    return save(library_id, {});
}

}  // namespace seventhslide::library
