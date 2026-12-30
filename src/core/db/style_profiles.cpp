#include "seventhslide/db/style_profiles.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/model/app_settings.hpp"
#include "seventhslide/model/theme_keys.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"

#include <algorithm>

namespace seventhslide::db {
namespace {

/// Profile blob keys beside ``outputs`` / ``songs``.
constexpr std::string_view k_profile_key_theme_priority = "theme_priority";
constexpr std::string_view k_profile_key_song_verse_orders = "song_verse_orders";

[[nodiscard]] bool listed(const std::vector<model::StyleProfile>& profiles, std::int64_t id)
{
    return std::ranges::any_of(profiles, [&](const auto& p) { return p.id == id; });
}

} // namespace

nlohmann::json snapshot_live(const std::vector<model::OutputConfig>& outputs,
                             const std::vector<model::Song>& songs,
                             const std::vector<std::string>& theme_priority)
{
    nlohmann::json out = model::StyleProfile::empty_data();
    for (const auto& oc : outputs) {
        out["outputs"][oc.id] = json::as_object(oc.category_defaults);
    }
    auto verse_orders = nlohmann::json::object();
    for (const auto& song : songs) {
        if (!song.id) {
            continue;
        }
        const auto key = std::to_string(*song.id);
        if (song.theme_map.is_object() && !song.theme_map.empty()) {
            out["songs"][key] = song.theme_map;
        }
        if (!song.verse_order.empty()) {
            verse_orders[key] = song.verse_order;
        }
    }
    out[k_profile_key_song_verse_orders] = std::move(verse_orders);
    out[k_profile_key_theme_priority] = model::normalize_theme_priority(theme_priority);
    return out;
}

nlohmann::json blank_profile_data(nlohmann::json live_snapshot)
{
    // With no verse orders every song keeps its own.
    live_snapshot["songs"] = nlohmann::json::object();
    live_snapshot[k_profile_key_song_verse_orders] = nlohmann::json::object();
    return live_snapshot;
}

void apply_output_defaults(std::vector<model::OutputConfig>& outputs,
                           const nlohmann::json& profile_outputs)
{
    for (auto& oc : outputs) {
        json::read_object(profile_outputs, oc.id, oc.category_defaults);
    }
}

std::vector<std::pair<std::int64_t, std::string>> verse_order_deltas(
    const std::vector<model::Song>& songs, const nlohmann::json& snapshot_by_str_id)
{
    std::vector<std::pair<std::int64_t, std::string>> deltas;
    for (const auto& song : songs) {
        if (!song.id) {
            continue;
        }
        auto want = json::str_or(snapshot_by_str_id, std::to_string(*song.id));
        if (parse::has_verse_order(want) && want != song.verse_order) {
            deltas.emplace_back(*song.id, std::move(want));
        }
    }
    return deltas;
}

std::vector<std::pair<std::int64_t, nlohmann::json>> theme_map_deltas(
    const std::vector<model::Song>& songs, const nlohmann::json& snapshot_by_str_id)
{
    // Anything but an object is no theme map, on either side: a live null and
    // a live {} are the same map.
    std::vector<std::pair<std::int64_t, nlohmann::json>> deltas;
    for (const auto& song : songs) {
        if (!song.id) {
            continue;
        }
        auto want = json::object_or_empty(snapshot_by_str_id, std::to_string(*song.id));
        if (json::as_object(song.theme_map) != want) {
            deltas.emplace_back(*song.id, std::move(want));
        }
    }
    return deltas;
}

StyleProfileService::StyleProfileService(StyleProfileRepository& profiles,
                                         SongRepository& songs,
                                         ConfigRepository& config,
                                         std::vector<model::OutputConfig>& outputs)
    : profiles_(profiles)
    , songs_(songs)
    , config_(config)
    , outputs_(outputs)
{
}

nlohmann::json StyleProfileService::snapshot_live() const
{
    return db::snapshot_live(config_.load_outputs(), songs_.list_summaries(), live_theme_priority());
}

void StyleProfileService::apply_snapshot(const nlohmann::json& data)
{
    apply_output_defaults(outputs_, json::object_or_empty(data, "outputs"));

    const auto songs = songs_.list_summaries();
    songs_.set_theme_maps(theme_map_deltas(songs, json::object_or_empty(data, "songs")));

    auto orders =
        verse_order_deltas(songs, json::object_or_empty(data, k_profile_key_song_verse_orders));
    // An order naming a verse the song no longer has is not used.
    std::erase_if(orders, [&](const auto& kept) {
        const auto song = songs_.get(kept.first);
        return !song || parse::validate_verse_order(kept.second, song->lyrics);
    });
    songs_.set_verse_orders(orders);
    const auto priority =
        model::normalize_theme_priority(json::strings_or_empty(data, k_profile_key_theme_priority));
    if (priority != live_theme_priority()) {
        config_.set_setting(model::k_setting_theme_priority, priority);
    }
}

std::vector<std::string> StyleProfileService::live_theme_priority() const
{
    const auto stored = config_.get_setting(model::k_setting_theme_priority);
    return model::normalize_theme_priority(json::strings_in(stored.value_or(nullptr)));
}

void StyleProfileService::capture_active()
{
    const auto aid = active_profile_id();
    if (!aid) {
        return;
    }
    // Nothing changed since it was last captured: the profile is left as it is,
    // so that sync has nothing to send.
    auto live = snapshot_live();
    if (const auto stored = profiles_.get(*aid); stored && stored->data != live) {
        profiles_.save_data(*aid, live);
    }
}

bool StyleProfileService::activate(std::int64_t target_id)
{
    // Capture, apply and persist are one switch: a failure half-way must not
    // leave the outgoing profile's overrides on the incoming profile. The
    // database rolls back on its own; the live outputs, changed first, are
    // put back here, so the screens never show a switch that did not happen.
    const auto outputs_before = outputs_;
    try {
        db::Transaction tx(profiles_.database());
        const auto prof = profiles_.get(target_id);
        if (!prof) {
            return false;
        }
        // The one in use already is what is live, and its stored data may be behind.
        if (active_profile_id() == target_id) {
            return true;
        }
        capture_active();
        outputs_ = config_.load_outputs();
        apply_snapshot(prof->data);
        config_.set_setting(k_active_profile_setting, target_id);
        config_.save_outputs(outputs_);
        tx.commit();
    } catch (...) {
        outputs_ = outputs_before;
        throw;
    }
    return true;
}

std::int64_t StyleProfileService::create_blank(std::string_view name)
{
    return profiles_.create(name, blank_profile_data(snapshot_live()));
}

std::optional<std::int64_t> StyleProfileService::duplicate(std::int64_t source_id,
                                                           std::string_view name)
{
    db::Transaction tx(profiles_.database());
    const auto src = profiles_.get(source_id);
    if (!src) {
        return std::nullopt;
    }
    // The one in use may be behind what is live. It is copied from that, and
    // left as it is itself.
    const auto id = profiles_.create(name, active_profile_id() == source_id ? snapshot_live() : src->data);
    tx.commit();
    return id;
}

void StyleProfileService::ensure_seeded()
{
    auto profs = profiles_.list_summaries();
    const auto seeded = [&] {
        const auto active = active_profile_id();
        return active && listed(profs, *active);
    };
    // Looked at first without the lock: a library is seeded once.
    if (seeded()) {
        return;
    }
    Transaction tx(profiles_.database());
    profs = profiles_.list_summaries();
    if (seeded()) {
        return;
    }
    if (profs.empty()) {
        config_.set_setting(k_active_profile_setting, profiles_.create("Default", snapshot_live()));
        tx.commit();
        return;
    }
    // Repairing a stale id does NOT apply the blob, so the live tables do not
    // mirror the newly chosen profile - capturing here would clobber it.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): list_summaries gives every profile its id
    config_.set_setting(k_active_profile_setting, *profs.front().id);
    tx.commit();
}

StyleProfileService::Removal StyleProfileService::remove(std::int64_t id)
{
    // The live outputs are put back as in ``activate``: what follows the
    // switch may fail too.
    const auto outputs_before = outputs_;
    try {
        db::Transaction tx(profiles_.database());
        const auto profs = profiles_.list_summaries();
        const auto other = std::ranges::find_if(profs, [&](const auto& p) { return p.id != id; });
        if (other == profs.end() || !listed(profs, id)) {
            return Removal::None;
        }
        const bool in_use = active_profile_id() == id;
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): list_summaries gives every profile its id
        if ((in_use && !activate(*other->id)) || !profiles_.remove(id)) {
            return Removal::None;
        }
        tx.commit();
        return in_use ? Removal::Switched : Removal::Removed;
    } catch (...) {
        outputs_ = outputs_before;
        throw;
    }
}

std::optional<std::int64_t> StyleProfileService::active_profile_id() const
{
    const auto raw = config_.get_setting(k_active_profile_setting);
    return raw && raw->is_number_integer() ? std::optional(raw->get<std::int64_t>()) : std::nullopt;
}

} // namespace seventhslide::db
