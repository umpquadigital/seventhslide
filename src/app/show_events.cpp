// The library show's events: the keys compared, and the feed that raises
// what differs (see the header).

#include "show_events.hpp"

#include "playback_controller.hpp"
#include "session_facade.hpp"
#include "session_remote_bridge.hpp"
#include "show_console.hpp"

#include <seventhslide/util/find.hpp>

#include <QLoggingCategory>

#include <algorithm>
#include <exception>
#include <utility>

namespace seventhslide::app {
namespace {

// The same category as the server's own log, and the tokens'.
Q_LOGGING_CATEGORY(lc_api_events, "seventhslide.api", QtInfoMsg)

using remote::Event;
using session::StackSide;

/// What changed on one stack between ``was`` and ``now``, onto ``events``:
/// its Program, its Preview, its blank, its freeze.
void stack_events(const StackKeys& was, const StackKeys& now, std::vector<ShowEvent>& events)
{
    const auto add = [&](Event event, StackSide side = StackSide::Program, bool on = false) {
        events.push_back({.event = event, .stack = now.id, .side = side, .on = on});
    };
    // Something new arrived: sent, taken, or sent again.
    if (now.live.holds && now.live.arrival != was.live.arrival) {
        add(Event::ItemLive);
    } else if (was.live.holds && !now.live.holds) {
        add(Event::StackCleared, StackSide::Program);
    } else if (was.live.holds && now.live.holds
               && (was.live.line != now.live.line || was.live.step != now.live.step)) {
        add(Event::SlideChanged);
    }
    if (now.cued.holds && now.cued.arrival != was.cued.arrival) {
        add(Event::ItemCued);
    } else if (was.cued.holds && !now.cued.holds && was.cued.arrival != now.live.arrival) {
        // What was cued and went live at a take was not cleared.
        add(Event::StackCleared, StackSide::Preview);
    }
    if (was.blank != now.blank) {
        add(Event::StackBlanked, StackSide::Program, now.blank);
    }
    if (was.frozen != now.frozen) {
        add(Event::StackFrozen, StackSide::Program, now.frozen);
    }
}

void log_failure(const std::exception& ex)
{
    qCWarning(lc_api_events).noquote() << "Could not read the show for the API's events:" << ex.what();
}

}  // namespace

std::vector<ShowEvent> events_between(const ShowKeys& before, const ShowKeys& after)
{
    std::vector<ShowEvent> events;
    if (before.service != after.service) {
        events.push_back({.event = Event::ServiceOpened});
    } else if (!after.service.empty() && before.rundown != after.rundown) {
        events.push_back({.event = Event::RundownChanged});
    }
    // A stack or an output added, removed, or switched on or off raises
    // nothing: the stacks and outputs sections say so.
    for (const auto& now : after.stacks) {
        if (const auto* was = util::find_by(before.stacks, now.id, &StackKeys::id)) {
            stack_events(*was, now, events);
        }
    }
    for (const auto& now : after.outputs) {
        const auto* was = util::find_by(before.outputs, now.id, &OutputKeys::id);
        if (was == nullptr) {
            continue;
        }
        if (was->blank != now.blank) {
            events.push_back({.event = Event::OutputBlanked, .output = now.id, .on = now.blank});
        }
        if (was->frozen != now.frozen) {
            events.push_back({.event = Event::OutputFrozen, .output = now.id, .on = now.frozen});
        }
    }
    return events;
}

ShowEventFeed::ShowEventFeed(SessionFacade& facade, const SessionRemoteBridge& bridge,
                             Listener listener, QObject* parent)
    : QObject(parent)
    , facade_(facade)
    , bridge_(bridge)
    , listener_(std::move(listener))
{
    auto& show = facade_.library_show();
    connect(&show, &ShowConsole::sessionChanged, this, &ShowEventFeed::follow);
    // The library closing changes the show without a sessionChanged.
    connect(&facade_, &SessionFacade::readyChanged, this, &ShowEventFeed::follow);
    // Media playing to its end is no change to the session.
    connect(show.playback(), &PlaybackController::programMediaEnded, this,
            &ShowEventFeed::media_ended);
}

void ShowEventFeed::listeners_changed()
{
    listening_ = std::ranges::any_of(remote::all_events(),
                                     [this](Event event) { return listener_.wants(event); });
    if (!listening_) {
        keys_.reset();
    } else if (!keys_) {
        follow();
    }
}

void ShowEventFeed::follow()
{
    if (!listening_) {
        return;
    }
    try {
        auto after = bridge_.show_keys();
        const auto events = keys_ ? events_between(*keys_, after) : std::vector<ShowEvent>{};
        // Before the raises: a change made during one is compared with this one.
        keys_ = std::move(after);
        for (const auto& event : events) {
            raise(event);
        }
    } catch (const std::exception& ex) {
        log_failure(ex);
    }
}

void ShowEventFeed::media_ended(const QString& stack_id)
{
    try {
        raise({.event = Event::MediaEnded, .stack = stack_id.toStdString()});
    } catch (const std::exception& ex) {
        log_failure(ex);
    }
}

void ShowEventFeed::raise(const ShowEvent& event)
{
    if (!listener_.wants(event.event)) {
        return;
    }
    if (const auto data = bridge_.event_data(event); !data.is_null()) {
        listener_.raise(event.event, data);
    }
}

}  // namespace seventhslide::app
