// SessionRemoteBridge's outputs and where they go: the destinations section,
// and the commands that turn an output, a destination or Live on and off.

#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "destination_rows.hpp"
#include "destinations_controller.hpp"
#include "output_settings_controller.hpp"
#include "refusals.hpp"
#include "session_facade.hpp"
#include "show_console.hpp"

#include <seventhslide/model/output_library.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/util/find.hpp>

#include <QString>

#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {

using remote::CommandResult;
using namespace bridge_internal;

namespace {

/// Whether to switch ``dest`` to ``on``. One that is on is left alone, as
/// starting it again breaks its picture, unless it should send and does not.
bool switch_acts(const DestinationState& dest, bool on)
{
    return dest.on != on
           || (on
               && (dest.state == QLatin1String("closed") || dest.state == QLatin1String("stopped")
                   || dest.state == QLatin1String("failed")));
}

} // namespace

nlohmann::json SessionRemoteBridge::section_destinations() const
{
    auto& show = facade_.library_show();
    const auto& session = show.session();
    const std::vector<DestinationState> states = show.destinations()->states();
    nlohmann::json outputs = nlohmann::json::array();
    for (const auto& output : session.outputs()) {
        const QString id = QString::fromStdString(output.id);
        nlohmann::json list = nlohmann::json::array();
        for (const auto& dest : states) {
            if (dest.output_id != id) {
                continue;
            }
            list.push_back({{"id", dest.id.toStdString()},
                            {"name", dest.name.toStdString()},
                            {"type", dest.type.toStdString()},
                            {"target", or_null(dest.target)},
                            {"on", dest.on},
                            {"ignoreLive", dest.ignore_live},
                            {"state", dest.state.toStdString()},
                            {"problem", or_null(dest.problem)}});
        }
        outputs.push_back({{"id", output.id},
                           {"name", output.name},
                           {"on", session.output_is_on(output.id)},
                           {"destinations", std::move(list)}});
    }
    return {{"live", show.destinations()->liveOn()}, {"outputs", std::move(outputs)}};
}

CommandResult SessionRemoteBridge::invoke_setup_command(remote::Command command,
                                                        const nlohmann::json& a)
{
    using remote::Command;
    auto& show = facade_.library_show();
    const bool on = qb(a, "on");
    if (command == Command::OutputSetOn) {
        const auto* output = model::find_output_by_id(show.session().outputs(),
                                                      qs(a, "output").toStdString());
        if (output == nullptr) {
            return not_found(refusal::output_gone());
        }
        return from_error(
            show.outputSettings()->setOutputOn(QString::fromStdString(output->name), on));
    }

    auto* destinations = show.destinations();
    if (!destinations->has_output_host()) {
        return refused(refusal::outputs_not_running());
    }
    if (command == Command::ShowSetLive) {
        destinations->setLiveOn(on);
        return CommandResult::good();
    }
    if (command != Command::DestinationSetOn) {
        return refused(refusal::unknown_command());
    }
    const QString id = qs(a, "destination");
    const auto states = destinations->states();
    const auto* dest = util::find_by(states, id, &DestinationState::id);
    if (dest == nullptr) {
        return not_found(refusal::destination_gone());
    }
    return switch_acts(*dest, on) ? from_error(destinations->setEnabled(id, on))
                                  : CommandResult::good();
}

} // namespace seventhslide::app
