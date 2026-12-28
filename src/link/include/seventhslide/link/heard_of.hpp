#pragma once

#include "seventhslide/sync/sync_pass.hpp"

namespace seventhslide::link {

/// What the computers connected said of a library (``Link::heard``).
struct HeardOf {
    /// Of one that shares it, what it has is still to be heard: no sync is to
    /// start until it is (``Peer::awaited``).
    bool yet_to_say = false;
    /// One that holds it is connected.
    bool connected = false;
    /// ``members`` is not the link's to say.
    sync::Heard heard;
};

}  // namespace seventhslide::link
