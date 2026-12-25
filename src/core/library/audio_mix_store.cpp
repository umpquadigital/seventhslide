#include "seventhslide/library/audio_mix_store.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/media/audio_levels.hpp"

#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr std::string_view k_silence = "-inf";

using Strips = std::map<std::string, ChannelMix, std::less<>>;

nlohmann::json strips_to_json(const Strips& strips)
{
    nlohmann::json out = nlohmann::json::object();
    for (const auto& [id, strip] : strips) {
        if (strip != ChannelMix{}) {
            out[id] = strip.to_json();
        }
    }
    return out;
}

Strips strips_from_json(const nlohmann::json& j, const char* key)
{
    Strips out;
    const auto* strips = json::find(j, key);
    if (strips == nullptr || !strips->is_object()) {
        return out;
    }
    for (const auto& [id, strip] : strips->items()) {
        if (!id.empty()) {
            out.emplace(id, ChannelMix::from_json(strip));
        }
    }
    return out;
}

ChannelMix strip_or_default(const Strips& strips, std::string_view id)
{
    const auto it = strips.find(id);
    return it == strips.end() ? ChannelMix{} : it->second;
}

}  // namespace

nlohmann::json ChannelMix::to_json() const
{
    const double db = media::normalize_gain_db(gain_db);
    nlohmann::json level = std::isinf(db) ? nlohmann::json(k_silence) : nlohmann::json(db);
    return {{"gain_db", std::move(level)}, {"muted", muted}, {"listen", listen}};
}

ChannelMix ChannelMix::from_json(const nlohmann::json& j)
{
    ChannelMix out;
    if (const auto* gain = json::find(j, "gain_db")) {
        if (gain->is_number()) {
            out.gain_db = media::normalize_gain_db(gain->get<double>());
        } else if (gain->is_string() && gain->get<std::string>() == k_silence) {
            out.gain_db = -std::numeric_limits<double>::infinity();
        }
    }
    out.muted = json::bool_or(j, "muted", out.muted);
    out.listen = json::bool_or(j, "listen", out.listen);
    return out;
}

ChannelMix LibraryMix::stack(std::string_view id) const
{
    return strip_or_default(stacks, id);
}

ChannelMix LibraryMix::output(std::string_view id) const
{
    return strip_or_default(outputs, id);
}

nlohmann::json LibraryMix::to_json() const
{
    return {{"stacks", strips_to_json(stacks)}, {"outputs", strips_to_json(outputs)}};
}

LibraryMix LibraryMix::from_json(const nlohmann::json& j)
{
    LibraryMix out;
    out.stacks = strips_from_json(j, "stacks");
    out.outputs = strips_from_json(j, "outputs");
    return out;
}

LibraryMix LibraryMix::first_use(const std::vector<std::string>& output_ids)
{
    LibraryMix out;
    if (!output_ids.empty() && !output_ids.front().empty()) {
        out.outputs[output_ids.front()].listen = true;
    }
    return out;
}

AudioMixStore::AudioMixStore(const std::filesystem::path& data_dir)
    : PerLibraryStore(data_dir / "audio_mixer.json")
{
}

std::optional<LibraryMix> AudioMixStore::load(std::string_view library_id) const
{
    const auto doc = read();
    const auto* lib = doc ? json::member(doc->at("libraries"), library_id) : nullptr;
    if (lib == nullptr || !lib->is_object()) {
        return std::nullopt;
    }
    return LibraryMix::from_json(*lib);
}

bool AudioMixStore::save(std::string_view library_id, const LibraryMix& mix) const
{
    auto doc = read();
    if (!doc) {
        return false;
    }
    doc->at("libraries")[library_id] = mix.to_json();
    return write(*doc);
}

}  // namespace seventhslide::library
