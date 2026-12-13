// The last pictures of stopped videos, kept for the change they went out with.

#include <catch2/catch_test_macros.hpp>

#include "held_pictures.hpp"

#include <QColor>
#include <QImage>

using seventhslide::app::HeldPictures;
using seventhslide::render::SourceFrames;

namespace {

SourceFrames two_pictures()
{
    QImage picture(4, 4, QImage::Format_RGB32);
    picture.fill(QColor(10, 20, 30));
    SourceFrames frames;
    frames["a"].image = picture;
    frames["b"].image = picture;
    return frames;
}

}  // namespace

TEST_CASE("A held picture stays until its moment, then goes", "[app][playback]")
{
    auto frames = two_pictures();
    HeldPictures held;
    held.hold("a", 100);
    REQUIRE_FALSE(held.empty());

    CHECK_FALSE(held.expire(99, frames));
    CHECK(frames.contains("a"));

    CHECK(held.expire(100, frames));
    CHECK_FALSE(frames.contains("a"));
    CHECK(frames.contains("b"));
    CHECK(held.empty());
}

TEST_CASE("A picture no longer going stays", "[app][playback]")
{
    auto frames = two_pictures();
    HeldPictures held;
    held.hold("a", 100);
    held.forget("a");

    CHECK(held.empty());
    CHECK_FALSE(held.expire(1000, frames));
    CHECK(frames.contains("a"));
}

TEST_CASE("A picture held again goes at its new moment", "[app][playback]")
{
    auto frames = two_pictures();
    HeldPictures held;
    held.hold("a", 100);
    held.hold("a", 300);

    CHECK_FALSE(held.expire(200, frames));
    CHECK(frames.contains("a"));
    CHECK(held.expire(300, frames));
    CHECK_FALSE(frames.contains("a"));
}

TEST_CASE("A held picture already gone tells of no change", "[app][playback]")
{
    auto frames = two_pictures();
    frames.erase("a");
    HeldPictures held;
    held.hold("a", 100);

    CHECK_FALSE(held.expire(100, frames));
    CHECK(held.empty());
    CHECK(frames.contains("b"));
}
