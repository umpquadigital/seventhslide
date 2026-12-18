// What an entry needs on a signage machine before it may play
// (signage::needs_of): the files its copy names, by kind of item.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/canvas/parts.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/signage/needs.hpp>

#include <nlohmann/json.hpp>

#include <set>
#include <string>
#include <utility>

using seventhslide::freeform::Object;
using seventhslide::freeform::ObjectType;
using seventhslide::freeform::SlideBackgroundKind;
using seventhslide::signage::needs_of;
namespace model = seventhslide::model;

namespace {

[[nodiscard]] Object placed(std::string id, ObjectType type)
{
    Object obj;
    obj.id = std::move(id);
    obj.type = type;
    return obj;
}

} // namespace

TEST_CASE("A single file's item needs its file", "[signage][needs]")
{
    CHECK(needs_of(model::k_item_type_image, {{"filename", "a.png"}}).files
          == std::set<std::string>{"images/a.png"});
    CHECK(needs_of(model::k_item_type_video, {{"filename", "v.mp4"}}).files
          == std::set<std::string>{"videos/v.mp4"});
    CHECK(needs_of(model::k_item_type_audio, {{"filename", "s.mp3"}}).files
          == std::set<std::string>{"audio/s.mp3"});
    CHECK(needs_of(model::k_item_type_image_folder, {{"images", {"a.png", "b.png"}}}).files
          == std::set<std::string>{"images/a.png", "images/b.png"});
    CHECK(needs_of(model::k_item_type_web, {{"url", "https://example.com/"}}).files.empty());
}

TEST_CASE("A Freeform entry needs every file its document shows", "[signage][needs]")
{
    auto doc = seventhslide::freeform::make_document("Welcome", {"out-main"});
    auto& deck = doc.decks.front();
    deck.slides.resize(2);
    deck.slides[0].id = "s1";
    deck.slides[1].id = "s2";
    deck.slides[0].background.kind = SlideBackgroundKind::Image;
    deck.slides[0].background.image = "bg.png";
    deck.slides[1].background.kind = SlideBackgroundKind::Video;
    deck.slides[1].background.video = "loop.mp4";

    auto image = placed("o1", ObjectType::Image);
    image.filename = "pic.png";
    auto video = placed("o2", ObjectType::Video);
    video.filename = "clip.mp4";
    video.video.poster = "still.png";
    auto shape = placed("o3", ObjectType::Shape);
    shape.fill.kind = seventhslide::canvas::FillKind::Picture;
    shape.fill.picture.file = "texture.jpg";
    // A fill that is no longer a picture shows none.
    auto solid = placed("o4", ObjectType::Shape);
    solid.fill.kind = seventhslide::canvas::FillKind::Solid;
    solid.fill.color = "#336699";
    solid.fill.picture.file = "old.jpg";
    deck.slides[0].objects = {image, video};
    deck.slides[1].objects = {shape, solid};
    seventhslide::freeform::normalize(doc);

    const nlohmann::json data{{"name", "Welcome"}, {"document", doc.to_json()}};
    CHECK(needs_of(model::k_item_type_freeform, data).files
          == std::set<std::string>{"images/bg.png", "images/pic.png", "images/still.png",
                                   "images/texture.jpg", "videos/clip.mp4", "videos/loop.mp4"});
}
