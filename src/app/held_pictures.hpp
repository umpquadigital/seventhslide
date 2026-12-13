#pragma once

// The last pictures of videos that stopped, each kept until a moment of its
// own: the outgoing side of the change the video went out with. Held by key
// into a render::SourceFrames, which keeps the pictures themselves.

#include <seventhslide/render/source_frames.hpp>

#include <QtGlobal>

#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace seventhslide::app {

class HeldPictures {
public:
    /// Keep ``key``'s picture until ``until_ms``, in place of any moment it
    /// was kept until before.
    void hold(const std::string& key, qint64 until_ms) { until_[key] = until_ms; }
    /// ``key``'s video shows again: its picture is no longer going.
    void forget(std::string_view key)
    {
        if (const auto it = until_.find(key); it != until_.end()) {
            until_.erase(it);
        }
    }
    /// Take out of ``frames`` each picture whose moment has come by
    /// ``now_ms``. True when one of them was there.
    bool expire(qint64 now_ms, render::SourceFrames& frames)
    {
        bool dropped = false;
        for (auto it = until_.begin(); it != until_.end();) {
            if (now_ms < it->second) {
                ++it;
                continue;
            }
            dropped = frames.erase(it->first) > 0 || dropped;
            it = until_.erase(it);
        }
        return dropped;
    }
    /// No picture is held: nothing more to expire.
    [[nodiscard]] bool empty() const noexcept { return until_.empty(); }

private:
    std::map<std::string, qint64, std::less<>> until_;
};

}  // namespace seventhslide::app
