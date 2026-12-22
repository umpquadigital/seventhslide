#pragma once

// ShowEventFeed - what happens in the library show, raised as the API's
// events for the programs that listen (docs/API.md, Events).
//
// The show is read as a few keys (ShowKeys) after each change, and the events
// are what differs from the keys before it (events_between). Each event's
// data is read from the show as the change left it (SessionRemoteBridge::
// event_data), records named by uid. While no one listens, nothing is read.

#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/session/stack_runtime.hpp>

#include <nlohmann/json.hpp>

#include <QObject>
#include <QString>

#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::app {

class SessionFacade;
class SessionRemoteBridge;

/// One side of a stack, as events compare it.
struct SideKeys {
    std::uint64_t arrival = 0;  ///< StackRuntime::arrival
    bool holds = false;         ///< StackRuntime::occupied
    int line = 0;               ///< a picture folder's picture, else the line cursor
    int step = 0;               ///< 0 in a picture folder
};

struct StackKeys {
    std::string id;
    SideKeys live;
    SideKeys cued;  ///< empty for a stack with no Preview
    bool blank = false;
    bool frozen = false;
};

struct OutputKeys {
    std::string id;
    bool blank = false;
    bool frozen = false;
};

/// What events compare of the show: before a change and after it.
struct ShowKeys {
    std::string service;        ///< the open service's uid; empty for none
    std::uint64_t rundown = 0;  ///< Session::service_items_revision
    std::vector<StackKeys> stacks;    ///< in stack_defs order
    std::vector<OutputKeys> outputs;  ///< the outputs that are on, in order
};

/// One event to raise, and what names its subject. Its data is read from
/// the show when it is raised (SessionRemoteBridge::event_data).
struct ShowEvent {
    remote::Event event = remote::Event::ItemLive;
    std::string stack;   ///< stack events, item.*, slide.changed, media.ended
    std::string output;  ///< output.*
    session::StackSide side = session::StackSide::Program;  ///< stack.cleared
    bool on = false;     ///< *.blanked, *.frozen: the new state
};

/// The events between ``before`` and ``after``, in the order clients get
/// them: the service's, then each stack's (its Program, its Preview, its
/// blank, its freeze), then each output's. A stack or an output that is in
/// only one of the two raises nothing. Pure.
[[nodiscard]] std::vector<ShowEvent> events_between(const ShowKeys& before,
                                                    const ShowKeys& after);

/// Raises the library show's events for whoever listens (the API's server).
/// Reads nothing while no one listens; starts from the show as it is when
/// someone starts listening, so nothing from before then is raised.
class ShowEventFeed final : public QObject {
    Q_OBJECT

public:
    struct Listener {
        /// Whether anyone listens for an event.
        std::function<bool(remote::Event)> wants;
        /// Tell those who listen for an event, with its data.
        std::function<void(remote::Event, const nlohmann::json& data)> raise;
    };

    ShowEventFeed(SessionFacade& facade, const SessionRemoteBridge& bridge,
                  Listener listener, QObject* parent = nullptr);

    /// Whether anyone listens, or for what, changed: begin from the show as
    /// it is now, or stop reading it.
    void listeners_changed();

private:
    /// The show changed, or the library closed or opened: raise what that
    /// did.
    void follow();
    /// What stack ``stack_id``'s Program plays reached its end.
    void media_ended(const QString& stack_id);
    /// Take the keys from the show as it is now; none, should reading it
    /// fail (the next change tries again).
    void take_keys();
    /// Reading the show for an event failed: say so, and begin again from
    /// the show as it is.
    void start_over(const std::exception& ex);

    SessionFacade& facade_;
    const SessionRemoteBridge& bridge_;
    Listener listener_;
    /// Someone listens for something.
    bool listening_ = false;
    /// The show as last read; empty while no one listens.
    std::optional<ShowKeys> keys_;
};

}  // namespace seventhslide::app
