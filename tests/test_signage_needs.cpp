// What an entry needs on a signage machine before it may play
// (signage::needs_of): the files its copy names, by kind of item.

#include <catch2/catch_test_macros.hpp>

#include "scene_object_helpers.hpp"

#include <seventhslide/canvas/parts.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/signage/needs.hpp>

#include <nlohmann/json.hpp>

#include <set>
#include <string>

using seventhslide::freeform::Object;
using seventhslide::freeform::ObjectType;
using seventhslide::freeform::SlideBackgroundKind;
using seventhslide::signage::needs_of;
using seventhslide::test::placed;
namespace model = seventhslide::model;

TEST_CASE("A single file's item needs its file", "[signage][needs]")
{
    CHECK(needs_of(model::k_item_type_image, {{"filename", "a.png"}}).files
          == std::set<std::string>{"images/a.png"});
    CHECK(needs_of(model::k_item_type_video, {{"filename", "v.mp4"}}).files
          == std::set<std::string>{"videos/v.mp4"});
    CHECK(needs_of(model::k_item_type_audio, {{"filename", "s.mp3"}}).files
          == std::set<std::string>{"audio/s.mp3"});
    CHECK(needs_of(model::k_item_type_web, {{"url", "https://example.com/"}}).files.empty());
}

TEST_CASE("A Freeform entry needs every file its document shows", "[signage][needs]")
{
    auto doc = seventhslide::freeform::make_document("Welcome", {"out-main"});
    auto& deck = doc.decks.front();
    deck.slides.resize(2);
    deck.slides[0].background.kind = SlideBackgroundKind::Image;
    deck.slides[0].background.image = "bg.png";
    deck.slides[1].background.kind = SlideBackgroundKind::Video;
    deck.slides[1].background.video = "loop.mp4";

    auto image = placed<Object>(ObjectType::Image, 0, 0, 100, 100);
    image.filename = "pic.png";
    auto video = placed<Object>(ObjectType::Video, 0, 0, 100, 100);
    video.filename = "clip.mp4";
    video.video.poster = "still.png";
    auto shape = placed<Object>(ObjectType::Shape, 0, 0, 100, 100);
    shape.fill.kind = seventhslide::canvas::FillKind::Picture;
    shape.fill.picture.file = "texture.jpg";
    deck.slides[0].objects = {image, video};
    deck.slides[1].objects = {shape};
    seventhslide::freeform::normalize(doc);

    const nlohmann::json data{{"name", "Welcome"}, {"document", doc.to_json()}};
    CHECK(needs_of(model::k_item_type_freeform, data).files
          == std::set<std::string>{"images/bg.png", "images/pic.png", "images/still.png",
                                   "images/texture.jpg", "videos/clip.mp4", "videos/loop.mp4"});
}
