#pragma once

// Receives the live sources (cameras) on any side of any stack. A device has
// one reader, so a source on two stacks, or cued and live, shares one receiver
// (by ``model::live_source_key``).

#include "live_receiver.hpp"
#include "source_routing.hpp"

#include <seventhslide/session/session.hpp>

#include <QObject>

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::audio {
class Mixer;
}

namespace seventhslide::app {

class LiveSources : public QObject {
    Q_OBJECT

public:
    /// Sources' sound plays on ``mixer``'s stack strips; null leaves them
    /// silent (tests). ``mixer`` must outlive this.
    LiveSources(const session::Session& session, audio::Mixer* mixer, QObject* parent = nullptr);

    /// How sources are received.
    void set_factory(LiveReceiverFactory factory);
    /// ``SourceRouting::set_output_host``.
    void set_output_host(render::OutputWindowHost* host);

    /// Start a receiver for every source on a side of a stack, stop the
    /// rest, and route each by the sides it is on.
    void sync();

    /// The sources' pictures, by key, and where each one's sound plays.
    [[nodiscard]] const SourceRouting& routing() const noexcept { return routing_; }
    /// ``source``'s receiver; null when no side shows it.
    [[nodiscard]] LiveReceiver* receiver(std::string_view source) const;
    /// The sources received now, by key.
    [[nodiscard]] std::vector<std::string> keys() const;

signals:
    /// ``source`` is about to be received: whatever else holds it (a device
    /// opens for one reader) lets go now.
    void aboutToReceive(const QString& source);
    /// A source sent a new picture, was lost or came back, started or stopped.
    void framesChanged();
    /// A source started, stopped, or its ``problem()`` or ``lost()`` changed.
    void stateChanged();

private:
    /// A new picture, or the signal lost or back: hand it to the routing, and
    /// tell the outputs.
    void take_frame(const std::string& source, const LiveReceiver& receiver);

    const session::Session& session_;
    LiveReceiverFactory factory_;
    std::map<std::string, std::unique_ptr<LiveReceiver>, std::less<>> receivers_;
    /// After the receivers, so it takes their sounds off the mixer before
    /// they go.
    SourceRouting routing_;
};

} // namespace seventhslide::app
