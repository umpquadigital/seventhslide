#pragma once

#include <string_view>

namespace seventhslide::media {

/// The containers a video or a sound of the library is opened as, by FFmpeg's
/// names. Not those that list other files (a playlist, a concat script, a DASH
/// manifest), whatever the file is called: one would play any file on the
/// computer.
inline constexpr std::string_view k_media_containers =
    "aac,ac3,aiff,asf,avi,caf,dv,eac3,flac,flv,h264,hevc,loas,m4v,matroska,mov,mp3,mpeg,mpegts,"
    "mxf,nut,ogg,w64,wav";

/// And a picture. ``jpeg_mpf`` is a phone's photo with a second one in it.
inline constexpr std::string_view k_picture_containers =
    "apng,bmp_pipe,gif,image2,jpeg_mpf,jpeg_pipe,png_pipe,svg_pipe,webp_anim,webp_pipe";

} // namespace seventhslide::media
