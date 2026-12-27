add_library(seventhslide_audio STATIC
    audio_decoder.cpp
    audio_engine.cpp
    audio_file_player.cpp
    device_sink.cpp
    device_watch.cpp
    drift_buffer.cpp
    ffmpeg.cpp
    ma_devices.cpp
    mixer.cpp
    pipewire_source.cpp
    sound_layout.cpp
    stereo_resampler.cpp
    stream_source.cpp
)

add_library(SeventhSlide::audio ALIAS seventhslide_audio)

target_include_directories(seventhslide_audio PUBLIC include)

target_link_libraries(seventhslide_audio
    PUBLIC
        SeventhSlide::core
    PRIVATE
        SeventhSlide::ffmpeg
        seventhslide_miniaudio
        seventhslide_warnings
)

if(PIPEWIRE_FOUND)
    target_link_libraries(seventhslide_audio PRIVATE PkgConfig::PIPEWIRE)
    target_compile_definitions(seventhslide_audio PRIVATE SEVENTHSLIDE_WITH_PIPEWIRE=1)
endif()

# No Qt here, so nothing for moc.
set_target_properties(seventhslide_audio PROPERTIES AUTOMOC OFF)
