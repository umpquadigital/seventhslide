# seventhslide_stream - live streams and recordings: pictures and sound encoded
# with FFmpeg (H.264 / H.265 and AAC, hardware encoders first) and sent over
# SRT or RTMP, or written to a file. Plain C++20: no Qt in its code, so it is
# tested headless. Depends on core and audio (the sound comes from the mixer
# through a DriftBuffer); render links it.

add_library(seventhslide_stream STATIC
    audio_encoder.cpp
    encoder_catalog.cpp
    muxer.cpp
    streamer.cpp
    stream_settings.cpp
    video_encoder.cpp
)

add_library(SeventhSlide::stream ALIAS seventhslide_stream)

target_include_directories(seventhslide_stream PUBLIC include)

target_link_libraries(seventhslide_stream
    PUBLIC
        SeventhSlide::audio
    PRIVATE
        SeventhSlide::ffmpeg
        seventhslide_warnings
        ${CMAKE_DL_LIBS}
)

set_target_properties(seventhslide_stream PROPERTIES AUTOMOC OFF)
