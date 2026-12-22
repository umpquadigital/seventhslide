// SessionRemoteBridge's Audio Mixer: its section, and the commands that set a
// strip's level, mute and Listen.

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
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/util/find.hpp>

#include <QString>

#include <algorithm>
#include <string>
#include <utility>

namespace seventhslide::app {

using remote::CommandResult;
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

/// Stack ``id``'s cue strip, for its Preview; null for a stack with none.
const MixerChannelModel::Row* cue_strip(const MixerChannelModel& stacks, const std::string& id)
{
    return util::find_by(stacks.rows(), audio::cue_strip_id(id), &MixerChannelModel::Row::id);
}

} // namespace

nlohmann::json SessionRemoteBridge::section_mixer() const
{
    auto* mixer = facade_.library_show().mixer();
    nlohmann::json stacks = nlohmann::json::object();
    for (const auto& row : mixer->stacks()->rows()) {
        if (row.cue) {
            continue;
        }
        nlohmann::json strip = strip_state(row.mix);
        const auto* cue = cue_strip(*mixer->stacks(), row.id);
        strip["preview"] = cue != nullptr ? strip_state(cue->mix) : nlohmann::json();
        stacks[row.id] = std::move(strip);
    }
    nlohmann::json outputs = nlohmann::json::object();
    for (const auto& row : mixer->outputs()->rows()) {
        outputs[row.id] = strip_state(row.mix);
    }
    return {{"stacks", std::move(stacks)}, {"outputs", std::move(outputs)}};
}

CommandResult SessionRemoteBridge::invoke_mixer_command(remote::Command command,
                                                        const nlohmann::json& a)
{
    using remote::Command;
    auto& show = facade_.library_show();
    auto* mixer = show.mixer();
    const bool of_output = command == Command::OutputSetGain || command == Command::OutputMute
                           || command == Command::OutputListen;
    const std::string named = qs(a, of_output ? "output" : "stack").toStdString();

    const MixerChannelModel::Row* strip = nullptr;
    if (of_output) {
        strip = util::find_by(mixer->outputs()->rows(), named, &MixerChannelModel::Row::id);
        if (strip == nullptr) {
            // One switched off on this computer has no strip.
            return refused(model::find_output_by_id(show.session().outputs(), named) != nullptr
                               ? tr("That output is switched off.")
                               : refusal::output_gone());
        }
    } else if (qs(a, "side") == QLatin1String("preview")) {
        strip = cue_strip(*mixer->stacks(), named);
        if (strip == nullptr) {
            return refused(refusal::no_preview());
        }
    } else {
        strip = util::find_by(mixer->stacks()->rows(), named, &MixerChannelModel::Row::id);
        if (strip == nullptr) {
            return refused(refusal::stack_gone());
        }
    }

    const QString kind = of_output ? QStringLiteral("output") : QStringLiteral("stack");
    const QString id = QString::fromStdString(strip->id);
    if (command == Command::StackSetGain || command == Command::OutputSetGain) {
        return from_error(mixer->setGainDb(kind, id, qd(a, "gainDb")));
    }
    if (command == Command::StackMute || command == Command::OutputMute) {
        return from_error(mixer->setMuted(kind, id, qb(a, "on", !strip->mix.muted)));
    }
    return from_error(mixer->setListen(kind, id, qb(a, "on", !strip->mix.listen)));
}

} // namespace seventhslide::app
