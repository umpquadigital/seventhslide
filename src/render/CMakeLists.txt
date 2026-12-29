# Blackmagic DeckLink: the SDK's API headers plus its own dispatch, which loads
# the driver at run time: libDeckLinkAPI.so (dlopen) on Linux,
# /Library/Frameworks/DeckLinkAPI.framework (CFBundle) on macOS. On Windows the
# SDK has its interfaces as IDL, which widl makes the header from, and COM loads
# the driver (bmd_dispatch_win.cpp). Build-time only - no Blackmagic binary is
# linked or shipped. See third_party/decklink/README.md.
# Its headers are SYSTEM: vendored, not held to our warnings.
add_library(seventhslide_decklink INTERFACE)
if(WIN32)
    find_program(SEVENTHSLIDE_WIDL widl REQUIRED)
    set(_idl_dir ${CMAKE_SOURCE_DIR}/third_party/decklink/win/include)
    set(_decklink_dir ${CMAKE_CURRENT_BINARY_DIR}/decklink)
    file(MAKE_DIRECTORY ${_decklink_dir})
    file(GLOB _idl_files CONFIGURE_DEPENDS ${_idl_dir}/*.idl)
    # widl has no "bool", which two interfaces of an older release say for BOOL.
    add_custom_command(
        OUTPUT ${_decklink_dir}/DeckLinkAPI.h
        COMMAND ${SEVENTHSLIDE_WIDL} -h -Dbool=BOOL -o ${_decklink_dir}/DeckLinkAPI.h
                ${_idl_dir}/DeckLinkAPI.idl
        DEPENDS ${_idl_files}
        COMMENT "Generating DeckLinkAPI.h"
        VERBATIM)
    add_custom_target(seventhslide_decklink_header DEPENDS ${_decklink_dir}/DeckLinkAPI.h)
    add_dependencies(seventhslide_decklink seventhslide_decklink_header)
    target_include_directories(seventhslide_decklink SYSTEM INTERFACE ${_decklink_dir} ${_idl_dir})
    target_link_libraries(seventhslide_decklink INTERFACE ole32 oleaut32)
    set(_decklink_dispatch bmd_dispatch_win.cpp)
else()
    if(APPLE)
        set(_decklink_dir ${CMAKE_SOURCE_DIR}/third_party/decklink/mac/include)
    else()
        set(_decklink_dir ${CMAKE_SOURCE_DIR}/third_party/decklink/linux/include)
    endif()
    target_include_directories(seventhslide_decklink SYSTEM INTERFACE ${_decklink_dir})
    set(_decklink_dispatch ${_decklink_dir}/DeckLinkAPIDispatch.cpp)
    # Vendored SDK source: build it, but don't hold it to our warning set.
    set_source_files_properties(${_decklink_dispatch} PROPERTIES COMPILE_OPTIONS "-w")
endif()

# Syphon's server, without what draws through Metal or OpenGL: syphon_output.mm
# writes its surface itself. The tests build its client (tests/CMakeLists.txt).
if(APPLE)
    include(FetchContent)
    # In a folder named Syphon: its headers include each other as <Syphon/...>.
    FetchContent_Declare(
        syphon
        URL        https://github.com/Syphon/Syphon-Framework/archive/f13dd7e56f01ab324f136d8832c2eb8e3d049880.tar.gz
        URL_HASH   SHA256=5e9d4153068634ba95318796d4b7a769fa637c12127c7b7fe7ac6b7e5c2a4545
        SOURCE_DIR ${CMAKE_BINARY_DIR}/_deps/syphon/Syphon
    )
    FetchContent_MakeAvailable(syphon)
    # Syphon frees a receiver that is stopped while it reads a message. In this
    # copy its port retains it until the message is read.
    set(_receiver ${CMAKE_CURRENT_BINARY_DIR}/SyphonCFMessageReceiver.m)
    file(READ ${syphon_SOURCE_DIR}/SyphonCFMessageReceiver.m _receiver_code)
    string(REPLACE "(__bridge void *)(self),NULL,NULL,NULL}" "(__bridge void *)(self),CFRetain,CFRelease,NULL}"
        _receiver_kept "${_receiver_code}")
    if(_receiver_kept STREQUAL _receiver_code)
        message(FATAL_ERROR "SyphonCFMessageReceiver.m has changed: see whether its port retains it now.")
    endif()
    # NSKeyedUnarchiver returns a number or data whatever classes are allowed, and
    # some archives make it throw. In this copy either is read as no payload.
    set(_decode "decoded = [NSKeyedUnarchiver unarchivedObjectOfClasses:classes fromData:(__bridge  NSData *)data error:nil];")
    string(REPLACE "${_decode}" "@try { ${_decode} } @catch (NSException *) { decoded = nil; }
        if (![classes objectsPassingTest:^BOOL(Class c, BOOL *stop) { return [(id)decoded isKindOfClass:c]; }].count) decoded = nil;"
        _receiver_checked "${_receiver_kept}")
    if(_receiver_checked STREQUAL _receiver_kept)
        message(FATAL_ERROR "SyphonCFMessageReceiver.m has changed: see whether it checks what it decodes now.")
    endif()
    file(CONFIGURE OUTPUT ${_receiver} CONTENT "${_receiver_checked}" @ONLY)
    add_library(seventhslide_syphon STATIC
        ${_receiver}
        ${syphon_SOURCE_DIR}/SyphonCFMessageSender.m
        ${syphon_SOURCE_DIR}/SyphonDispatch.c
        ${syphon_SOURCE_DIR}/SyphonMessageQueue.m
        ${syphon_SOURCE_DIR}/SyphonMessageReceiver.m
        ${syphon_SOURCE_DIR}/SyphonMessageSender.m
        ${syphon_SOURCE_DIR}/SyphonMessaging.m
        ${syphon_SOURCE_DIR}/SyphonPrivate.m
        ${syphon_SOURCE_DIR}/SyphonServerBase.m
        ${syphon_SOURCE_DIR}/SyphonServerConnectionManager.m
    )
    # Built as its Xcode project does, and not held to our warnings.
    target_compile_options(seventhslide_syphon PRIVATE -w
        "$<$<COMPILE_LANGUAGE:OBJC>:-fobjc-arc;-include;${syphon_SOURCE_DIR}/Syphon_Prefix.pch>")
    target_include_directories(seventhslide_syphon SYSTEM PUBLIC ${syphon_SOURCE_DIR}/..
                                                          PRIVATE ${syphon_SOURCE_DIR})
    target_link_libraries(seventhslide_syphon PUBLIC "-framework Cocoa" "-framework IOSurface")
    set_target_properties(seventhslide_syphon PROPERTIES AUTOMOC OFF)
endif()

add_library(seventhslide_render STATIC
    ${_decklink_dispatch}
    background_painter.cpp
    bmd_common.cpp
    bmd_input.cpp
    bmd_output.cpp
    bmd_runtime.cpp
    canvas_fit.cpp
    css_color.cpp
    deinterlace.cpp
    destination.cpp
    destination_registry.cpp
    device_catalog.cpp
    effects_painter.cpp
    element_raster_cache.cpp
    fade.cpp
    frame_rate.cpp
    image_painter.cpp
    media_painter.cpp
    mpv_media_player.cpp
    ndi_output.cpp
    ndi_runtime.cpp
    ndi_receive.cpp
    object_fit.cpp
    offscreen_sink.cpp
    output_part.cpp
    output_view.cpp
    picture_painter.cpp
    picture_texture.cpp
    table_painter.cpp
    pixel_pack.cpp
    output_window.cpp
    output_surfaces.cpp
    output_window_host.cpp
    presenter_view.cpp
    scene_compositor.cpp
    scene_presenter.cpp
    shape_painter.cpp
    sound_device_sink.cpp
    stream_output.cpp
    static_assets.cpp
    text_painter.cpp
    source_frames.cpp
    virtual_camera.cpp
    # Listed so AUTOMOC sees Q_OBJECT in headers that do not sit beside their
    # translation unit.
    include/seventhslide/render/bmd_output.hpp
    include/seventhslide/render/frame_rate.hpp
    include/seventhslide/render/ndi_output.hpp
    include/seventhslide/render/offscreen_sink.hpp
    include/seventhslide/render/output_surfaces.hpp
    include/seventhslide/render/output_window_host.hpp
    include/seventhslide/render/output_window.hpp
    include/seventhslide/render/presenter_view.hpp
    include/seventhslide/render/sound_device_sink.hpp
    include/seventhslide/render/stream_output.hpp
    include/seventhslide/render/virtual_camera.hpp
)

add_library(SeventhSlide::render ALIAS seventhslide_render)

# macOS: output windows over the menu bar and the Dock, and the Mac kept awake
# while presenting (AppKit); screens known by their display's UUID (ColorSync);
# the DeckLink dispatch's CFBundle and CFString (CoreFoundation); Syphon.
if(APPLE)
    target_sources(seventhslide_render PRIVATE
        output_window_mac.mm
        syphon_output.mm
        include/seventhslide/render/syphon_output.hpp)
    set_source_files_properties(syphon_output.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_link_libraries(seventhslide_render PRIVATE seventhslide_syphon
                                                      "-framework AppKit"
                                                      "-framework ApplicationServices"
                                                      "-framework ColorSync"
                                                      "-framework CoreFoundation")
endif()

# A desktop output window keeping its output's shape as it is resized
# (output_window_shape.hpp): X11's window manager hint, through Xlib, and
# Windows' WM_SIZING. macOS's is in output_window_mac.mm.
if(QT_FEATURE_xcb AND XLIB_FOUND)
    target_sources(seventhslide_render PRIVATE output_window_x11.cpp)
    target_link_libraries(seventhslide_render PRIVATE PkgConfig::XLIB)
    target_compile_definitions(seventhslide_render PRIVATE SEVENTHSLIDE_RENDER_X11=1)
endif()
if(WIN32)
    target_sources(seventhslide_render PRIVATE output_window_win.cpp)
endif()

target_include_directories(seventhslide_render PUBLIC include)

target_link_libraries(seventhslide_render
    PUBLIC
        # NDI and the other destinations carry their output's sound from the
        # Audio Mixer (OutputAudioSink).
        SeventhSlide::audio
        # SRT, RTMP and recording destinations stream through it.
        SeventhSlide::stream
        Qt6::Quick
        SeventhSlide::mpv
    PRIVATE
        seventhslide_decklink
        Qt6::GuiPrivate
        # The certificates the system trusts, for RTMPS.
        Qt6::Network
        # dlopen/dlsym for the optional NDI runtime and for the DeckLink
        # dispatch.
        ${CMAKE_DL_LIBS}
)
target_link_libraries(seventhslide_render PRIVATE seventhslide_warnings)

# Optional: check ndi_abi.hpp against the real SDK (docs/BUILDING.md, "NDI").
# Never in CI.
if(SEVENTHSLIDE_NDI_VERIFY_ABI)
    find_path(NDI_SDK_INCLUDE_DIR
        NAMES Processing.NDI.Lib.h
        HINTS
            ${NDI_SDK_DIR}/include
            $ENV{NDI_SDK_DIR}/include
            "/usr/include/ndi-sdk"
            "/usr/include/ndi"
            "/usr/local/include"
            "/Library/NDI SDK for Apple/include"
            "$ENV{ProgramFiles}/NDI/NDI 6 SDK/Include"
    )
    if(NOT NDI_SDK_INCLUDE_DIR)
        message(FATAL_ERROR
            "SEVENTHSLIDE_NDI_VERIFY_ABI=ON but Processing.NDI.Lib.h was not found. "
            "Install the NDI SDK and pass -DNDI_SDK_DIR=/path/to/sdk.")
    endif()
    message(STATUS "SeventhSlide: NDI ABI check against ${NDI_SDK_INCLUDE_DIR}")
    add_library(seventhslide_ndi_abi_check OBJECT ndi_abi_check.cpp)
    target_include_directories(seventhslide_ndi_abi_check
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${NDI_SDK_INCLUDE_DIR}
    )
    set_target_properties(seventhslide_ndi_abi_check PROPERTIES AUTOMOC OFF)
endif()
