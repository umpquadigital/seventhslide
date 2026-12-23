#pragma once

// The one vocabulary for "what kind of content is this".
// Persisted item_type strings, scene mode, build kind, theme category and
// stack-type keys are views of ContentKind, not separate enums to keep in sync.

#include "seventhslide/util/enum_names.hpp"

#include <cstdint>
#include <string_view>

namespace seventhslide::model {

enum class ContentKind : std::uint8_t {
    Empty,
    Song,
    Bible,
    Freeform,
    Image,
    ImageFolder,
    Video,
    Audio,
    /// A web page (``model::WebPage``), drawn off screen and shown like an image.
    Web,
    /// A live video source (``model::LiveSource``): NDI, a capture device,
    /// DeckLink, a stream.
    Live,
    Divider,
};

/// Wire / database form. Empty has no item_type string.
inline constexpr util::Named<ContentKind> k_content_kind_names[] = {
    {ContentKind::Empty, ""},
    {ContentKind::Song, "song"},
    {ContentKind::Bible, "bible"},
    {ContentKind::Freeform, "freeform"},
    {ContentKind::Image, "image"},
    {ContentKind::ImageFolder, "image_folder"},
    {ContentKind::Video, "video"},
    {ContentKind::Audio, "audio"},
    {ContentKind::Web, "web"},
    {ContentKind::Live, "live"},
    {ContentKind::Divider, "divider"},
};

[[nodiscard]] constexpr std::string_view to_string(ContentKind kind) noexcept
{
    return util::name_of(k_content_kind_names, kind);
}

/// Unknown and empty strings are Empty.
[[nodiscard]] constexpr ContentKind content_kind_from_string(std::string_view s) noexcept
{
    return util::value_of(k_content_kind_names, s);
}

} // namespace seventhslide::model
