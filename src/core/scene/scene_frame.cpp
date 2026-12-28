#include <seventhslide/scene/scene_frame.hpp>

#include <cmath>
#include <string>

namespace seventhslide::scene {

std::string web_source_key(std::string_view url, int width, int height, double zoom)
{
    // Whole percent: the dialog offers no finer zoom, and a key that differs
    // in the tenth decimal would start a second renderer for the same page.
    const auto percent = static_cast<long>(std::lround(zoom * 100.0));
    return std::to_string(width) + "x" + std::to_string(height) + "@" + std::to_string(percent)
           + " " + std::string(url);
}

std::string web_tab_key(std::uint64_t tab)
{
    return "tab " + std::to_string(tab);
}

std::string video_object_key(std::string_view url)
{
    return "video " + std::string(url);
}

std::string content_video_key(std::uint64_t media_instance)
{
    return "content " + std::to_string(media_instance);
}

std::string background_video_key(std::string_view url)
{
    return "background " + std::string(url);
}

const SceneMediaArea* media_area(const SceneFrame& frame) noexcept
{
    const auto area_of = [](const auto& media) { return media ? &media->area : nullptr; };
    switch (frame.mode) {
    case SceneMode::Image:
        return area_of(frame.image);
    case SceneMode::Video:
        return area_of(frame.video);
    case SceneMode::Web:
        return area_of(frame.web);
    case SceneMode::Live:
        return area_of(frame.live);
    case SceneMode::Empty:
    case SceneMode::Song:
    case SceneMode::Bible:
    case SceneMode::Freeform:
    case SceneMode::Audio:
    case SceneMode::Divider:
        break;
    }
    return nullptr;
}

void note_frame_media(const SceneFrame& frame, std::set<std::string>& urls)
{
    const auto note = [&](const std::string& url) {
        if (url.starts_with("/static/")) {
            urls.insert(url);
        }
    };
    note(frame.background.image);
    note(frame.background.video);
    if (frame.image) {
        note(frame.image->url);
    }
    if (frame.video) {
        note(frame.video->url);
    }
    const auto note_fill = [&](const canvas::Fill& fill) {
        if (const auto url = canvas::fill_picture_url(fill)) {
            note(*url);
        }
    };
    if (frame.text) {
        note_fill(frame.text->box.fill);
    }
    for (const auto& object : frame.objects) {
        if (!object.object) {
            continue;
        }
        if (const auto url = canvas::object_media_url(*object.object)) {
            note(*url);
        }
        if (const auto url = canvas::video_poster_url(*object.object)) {
            note(*url);
        }
        note_fill(object.object->fill);
    }
    for (const auto& below : frame.stacked_below) {
        note_frame_media(*below, urls);
    }
}

}  // namespace seventhslide::scene
