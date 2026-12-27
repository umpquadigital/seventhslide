// SessionRemoteBridge's Audio Mixer: its section, its meters, and the commands
// that set a strip's level, mute and Listen.

#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "mixer_channel_model.hpp"
#include "mixer_controller.hpp"
#include "refusals.hpp"
#include "session_facade.hpp"
#include "show_console.hpp"

#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/library/audio_mix_store.hpp>
#include <seventhslide/media/audio_levels.hpp>
#include <seventhslide/util/find.hpp>

#include <QString>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>

namespace seventhslide::app {

using namespace bridge_internal;

namespace {

/// A strip as the wire has it. JSON has no infinity: silence is the bottom of
/// the fader, which setGainDb reads as silence again.
nlohmann::json strip_state(const library::ChannelMix& mix)
{
    return {
        {"gainDb", std::max(mix.gain_db, media::k_fader_floor_db)},
        {"muted", mix.muted},
        {"listen", mix.listen},
    };
}

/// How loud a strip is, as the wire has it: to a tenth of a decibel, and
/// silence as strip_state has it.
nlohmann::json strip_meter(const audio::MeterReading& reading)
{
    const auto sides = [](const std::array<float, audio::k_channels>& db) {
        nlohmann::json out = nlohmann::json::array();
        for (const float side : db) {
            const double level = std::max<double>(side, media::k_fader_floor_db);
            // Adding 0 turns -0 into 0.
            out.push_back(std::round(level * 10.0) / 10.0 + 0.0);
        }
        return out;
    };
    return {{"levelDb", sides(reading.level_db)}, {"peakHoldDb", sides(reading.peak_hold_db)}};
}

/// Every strip of ``mixer`` by its stack's or output's id, each as ``read``
/// has it: a stack's with its Preview's in ``preview``, null for none.
template <class Read>
nlohmann::json strips_of(MixerController& mixer, Read read)
{
    nlohmann::json stacks = nlohmann::json::object();
    for (const auto& row : mixer.stacks()->rows()) {
        if (row.cue) {
            continue;
        }
        nlohmann::json strip = read(audio::StripKind::Stack, row);
        const auto* cue = util::find_by(mixer.stacks()->rows(), audio::cue_strip_id(row.id),
                                        &MixerChannelModel::Row::id);
        strip["preview"] = cue != nullptr ? read(audio::StripKind::Stack, *cue) : nlohmann::json();
        stacks[row.id] = std::move(strip);
    }
    nlohmann::json outputs = nlohmann::json::object();
    for (const auto& row : mixer.outputs()->rows()) {
        outputs[row.id] = read(audio::StripKind::Output, row);
    }
    return {{"stacks", std::move(stacks)}, {"outputs", std::move(outputs)}};
}

} // namespace

nlohmann::json SessionRemoteBridge::section_mixer() const
{
    return strips_of(*facade_.library_show().mixer(),
                     [](audio::StripKind, const MixerChannelModel::Row& row) {
                         return strip_state(row.mix);
                     });
}

nlohmann::json SessionRemoteBridge::meters() const
{
    auto& mixer = *facade_.library_show().mixer();
    return strips_of(mixer, [&mixer](audio::StripKind kind, const MixerChannelModel::Row& row) {
        return strip_meter(mixer.meter(kind, row.id));
    });
}

CommandResult SessionRemoteBridge::invoke_mixer_command(remote::Command command,
                                                        const nlohmann::json& a)
{
    using remote::Command;
    auto& show = facade_.library_show();
    auto* mixer = show.mixer();
    const bool of_output = command == Command::OutputSetGain || command == Command::OutputMute
                           || command == Command::OutputListen;
    const std::string named = json::str_or(a, of_output ? "output" : "stack");
    const bool cue = !of_output && qs(a, "side") == QLatin1String("preview");

    const auto& rows = (of_output ? mixer->outputs() : mixer->stacks())->rows();
    const auto* strip = util::find_by(rows, cue ? audio::cue_strip_id(named) : named,
                                      &MixerChannelModel::Row::id);
    if (strip == nullptr) {
        return refused(of_output ? tr("That output is switched off.")
                       : cue     ? refusal::no_preview()
                                 : refusal::stack_gone());
    }

    const QString kind = of_output ? QStringLiteral("output") : QStringLiteral("stack");
    const QString id = QString::fromStdString(strip->id);
    if (command == Command::StackSetGain || command == Command::OutputSetGain) {
        return from_error(mixer->setGainDb(kind, id, json::num_or(a, "gainDb", 0.0)));
    }
    if (command == Command::StackMute || command == Command::OutputMute) {
        return from_error(mixer->setMuted(kind, id, qb(a, "on", !strip->mix.muted)));
    }
    return from_error(mixer->setListen(kind, id, qb(a, "on", !strip->mix.listen)));
}

} // namespace seventhslide::app
