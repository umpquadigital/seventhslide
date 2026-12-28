#include <seventhslide/render/source_frames.hpp>

#include <algorithm>

namespace seventhslide::render {

namespace {

void add_layer_sources(const scene::SceneFrame& f, std::vector<std::string>& out)
{
    const auto add = [&out](const std::string& source) {
        if (!source.empty() && std::ranges::find(out, source) == out.end()) {
            out.push_back(source);
        }
    };
    add(std::string(media_source_of(f)));
    for (const auto& obj : f.objects) {
        if (obj.object && obj.object->type == canvas::ObjectType::Video) {
            if (const auto url = canvas::object_media_url(*obj.object)) {
                add(scene::video_object_key(*url));
            }
        }
    }
}

}  // namespace

std::string_view media_source_of(const scene::SceneFrame& frame)
{
    if (frame.mode == scene::SceneMode::Video && frame.video) {
        return frame.video->source;
    }
    if (frame.mode == scene::SceneMode::Web && frame.web) {
        return frame.web->source;
    }
    if (frame.mode == scene::SceneMode::Live && frame.live) {
        return frame.live->source;
    }
    return {};
}

std::string background_source_of(const scene::SceneBackground& bg)
{
    return bg.type == layout::BackgroundType::Video && !bg.video.empty()
               ? scene::background_video_key(bg.video)
               : std::string();
}

std::vector<std::string> layer_sources_of(const scene::SceneFrame& frame)
{
    std::vector<std::string> out;
    add_layer_sources(frame, out);
    return out;
}

std::vector<std::string> frame_sources_of(const scene::SceneFrame& frame)
{
    std::vector<std::string> out;
    add_layer_sources(frame, out);
    for (const auto& below : frame.stacked_below) {
        add_layer_sources(*below, out);
    }
    return out;
}

const QImage* source_image(const SourceFrames* frames, std::string_view key)
{
    if (frames == nullptr || key.empty()) {
        return nullptr;
    }
    const auto it = frames->find(key);
    return it != frames->end() && !it->second.image.isNull() ? &it->second.image : nullptr;
}

bool source_lost(const SourceFrames* frames, std::string_view key)
{
    if (frames == nullptr || key.empty()) {
        return false;
    }
    const auto it = frames->find(key);
    return it != frames->end() && it->second.lost;
}

qint64 source_shown_key(const SourceFrames& frames, std::string_view key)
{
    const auto it = frames.find(key);
    if (it == frames.end()) {
        return 0;
    }
    // A cache key is never negative, so a lost one's mark is no other's.
    const qint64 picture = it->second.image.cacheKey();
    return it->second.lost ? -1 - picture : picture;
}

const SourceClock* video_clock_of(const scene::SceneFrame& frame, const SourceFrames* frames)
{
    if (frames == nullptr || !frame.video || frame.video->source.empty()) {
        return nullptr;
    }
    const auto it = frames->find(frame.video->source);
    return it != frames->end() && it->second.clock ? &*it->second.clock : nullptr;
}

} // namespace seventhslide::render
