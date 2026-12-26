#include <catch2/catch_test_macros.hpp>

#include <seventhslide/model/content_kind.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <set>
#include <string>

using seventhslide::scene::SceneMode;
using seventhslide::model::to_string;

TEST_CASE("scene mode names", "[scene][scene_frame]")
{
    // Window titles and the kinds switched off for an output go by these. An
    // empty frame is of no kind, and a title says so itself.
    REQUIRE(to_string(SceneMode::Song) == "song");
    REQUIRE(to_string(SceneMode::Bible) == "bible");
    REQUIRE(to_string(SceneMode::Freeform) == "freeform");
    REQUIRE(to_string(SceneMode::Image) == "image");
    REQUIRE(to_string(SceneMode::Video) == "video");
    REQUIRE(to_string(SceneMode::Empty).empty());
}

TEST_CASE("A frame's media is every file it paints from", "[scene][scene_frame]")
{
    using namespace seventhslide::scene;
    using namespace seventhslide::canvas;
    const auto filled = [](const char* picture) {
        Fill fill;
        fill.kind = FillKind::Picture;
        fill.picture.file = picture;
        return fill;
    };
    SceneFrame below;
    below.background.image = "/static/theme_backgrounds/below.png";
    SceneFrame frame;
    frame.background.video = "/static/theme_backgrounds/loop.mp4";
    frame.image = SceneImageMedia{.url = "/static/images/shown.png"};
    frame.text.emplace().box.fill = filled("words.png");
    Object shape;
    shape.type = ObjectType::Shape;
    shape.fill = filled("shape.png");
    Object video;
    video.type = ObjectType::Video;
    video.filename = "clip.mp4";
    video.video.poster = "poster.png";
    frame.objects = {{.object = shape}, {.object = video}};
    frame.stacked_below.push_back(share_frame(below));

    std::set<std::string> urls;
    note_frame_media(frame, urls);
    CHECK(urls
          == std::set<std::string>{
              "/static/images/poster.png", "/static/images/shape.png", "/static/images/shown.png",
              "/static/images/words.png", "/static/theme_backgrounds/below.png",
              "/static/theme_backgrounds/loop.mp4", "/static/videos/clip.mp4"});
}
