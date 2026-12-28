// SessionRemoteBridge's timers: what they read, and the commands that make,
// change and work them.

#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "qml_ids.hpp"
#include "qvariant_json.hpp"
#include "refusals.hpp"
#include "session_facade.hpp"
#include "timers_controller.hpp"

#include <seventhslide/model/timer.hpp>
#include <seventhslide/session/timer_board.hpp>
#include <seventhslide/util/enum_names.hpp>
#include <seventhslide/util/find.hpp>

#include <QDateTime>
#include <QString>
#include <QVariantMap>

#include <optional>
#include <string>
#include <utility>

namespace seventhslide::app {

using namespace bridge_internal;

namespace {

constexpr util::Named<session::TimerState> k_states[] = {
    {session::TimerState::Idle, "idle"},
    {session::TimerState::Running, "running"},
    {session::TimerState::Paused, "paused"},
};

/// Put in ``fields`` (timer_fields.hpp) what ``args`` has of them.
void put_sent(QVariantMap& fields, const nlohmann::json& args)
{
    static constexpr std::pair<const char*, const char*> k_fields[] = {{"name", "name"},
                                                                       {"kind", "kind"},
                                                                       {"lengthSec", "lengthS"},
                                                                       {"limitSec", "limitS"},
                                                                       {"timeOfDaySec", "timeOfDayS"}};
    for (const auto& [arg, field] : k_fields) {
        if (sent(args, arg)) {
            fields.insert(QString::fromLatin1(field), to_qvariant(args.at(arg)));
        }
    }
}

} // namespace

nlohmann::json SessionRemoteBridge::section_timers() const
{
    const auto& timers = *facade_.timers();
    const auto board = timers.snapshot();
    const auto now = timers.time();
    nlohmann::json library = nlohmann::json::array();
    nlohmann::json service = nlohmann::json::array();
    for (const auto& timer : board->timers()) {
        const auto reading = board->read(timer.uid, now);
        if (!reading || (timer.service_id && timer.service_id != board->open_service())) {
            continue;
        }
        (timer.service_id ? service : library)
            .push_back({{"id", timer.uid},
                        {"name", timer.name},
                        {"kind", model::to_string(timer.kind)},
                        {"lengthSec", timer.length_s},
                        {"limitSec", timer.limit_s > 0 ? nlohmann::json(timer.limit_s) : nlohmann::json()},
                        {"timeOfDaySec", timer.time_of_day_s},
                        {"state", util::name_of(k_states, reading->state)},
                        {"text", session::clock_reading(timer, *reading).text},
                        {"shownSec", session::shown_seconds(timer, *reading)}});
    }
    return {{"library", std::move(library)}, {"service", std::move(service)}};
}

CommandResult SessionRemoteBridge::invoke_timer_command(remote::Command command, const nlohmann::json& a)
{
    auto& timers = *facade_.timers();
    const QString uid = qs(a, "timer");
    switch (command) {
    case Command::TimerCreate: {
        auto fields = timers.newFields();
        put_sent(fields, a);
        WireIds ids(facade_.open_library().database());
        std::string made;
        const auto error = timers.keep_timer(fields, optional_id(id_arg(ids, a, "service", "services")), made);
        return error.isEmpty() ? CommandResult::good(nlohmann::json{{"timer", std::move(made)}}) : refused(error);
    }
    case Command::TimerUpdate: {
        QVariantMap fields{{QStringLiteral("uid"), uid}};
        put_sent(fields, a);
        std::string kept;
        return from_error(timers.keep_timer(fields, std::nullopt, kept));
    }
    case Command::TimerMove:
        return from_error(timers.place_timer(uid, arg_int(a, "index")));
    case Command::TimerDelete:
        return from_error(timers.deleteTimer(uid));
    case Command::TimerStart:
    case Command::TimerPause:
    case Command::TimerReset: {
        const auto board = timers.snapshot();
        const auto* timer = util::find_by(board->timers(), uid.toStdString(), &model::Timer::uid);
        if (timer == nullptr) {
            return not_found(refusal::timer_gone());
        }
        if (timer->kind == model::TimerKind::CountdownTo) {
            return refused(tr("A timer that counts to a time of day runs by itself."));
        }
        if (command == Command::TimerReset) {
            timers.resetTimer(uid);
        } else {
            timers.set_running(uid, command == Command::TimerStart);
        }
        return CommandResult::good();
    }
    default:
        break;
    }
    return refused(refusal::unknown_command());
}

} // namespace seventhslide::app
