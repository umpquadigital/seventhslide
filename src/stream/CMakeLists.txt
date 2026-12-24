# seventhslide_stream - live streams sent out over the network: pictures and
# sound encoded with FFmpeg (H.264 / H.265 and AAC, hardware encoders first)
# and sent as MPEG-TS over SRT. Plain C++20: no Qt in its code, so it is
# tested headless. Depends on core and audio (the sound comes from the mixer
# through a DriftBuffer); render links it.

add_library(seventhslide_stream STATIC
    audio_encoder.cpp
    encoder_catalog.cpp
    srt_streamer.cpp
    stream_settings.cpp
    video_encoder.cpp
)

add_library(SeventhSlide::stream ALIAS seventhslide_stream)

target_include_directories(seventhslide_stream PUBLIC include)

target_link_libraries(seventhslide_stream
    PUBLIC
        SeventhSlide::core
        SeventhSlide::audio
    PRIVATE
        SeventhSlide::ffmpeg
        seventhslide_warnings
        ${CMAKE_DL_LIBS}
)

# No Qt here, so nothing for moc.
set_target_properties(seventhslide_stream PROPERTIES AUTOMOC OFF)
