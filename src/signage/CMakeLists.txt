# seventhslide_signage - SeventhSlide as a signage machine: `seventhslide --signage`.
#
# Rules:
#   - Over core, the link, render, audio and the app's show engine: never the
#     operator UI (ShowConsole, the library controllers, Main.qml).
#   - Its QML is its own screens alone (SeventhSlide.Signage), drawn with the
#     SeventhSlide module's controls and Style.

qt_add_library(seventhslide_signage STATIC)
add_library(SeventhSlide::signage ALIAS seventhslide_signage)

target_sources(seventhslide_signage PRIVATE
    machine.cpp
    hardware.cpp
    player.cpp
    machine_controller.cpp
    run.cpp
    updater.cpp
    $<$<PLATFORM_ID:Linux>:unattended_install.cpp>
    # Listed so AUTOMOC sees Q_OBJECT in headers that do not sit beside their
    # translation unit.
    include/seventhslide/machine/machine.hpp
    include/seventhslide/machine/player.hpp
    include/seventhslide/machine/updater.hpp
)

# Its screens sit in qml/; Qt gives that folder a qmldir importing the module,
# so they see its C++ type.
qt_policy(SET QTP0004 NEW)

# The project's logo, the README's for a dark page, beside the screens that
# show it.
set(_ss_signage_logo "${CMAKE_SOURCE_DIR}/docs/images/logo-dark.svg")
set_source_files_properties("${_ss_signage_logo}" PROPERTIES QT_RESOURCE_ALIAS "qml/logo.svg")

qt_add_qml_module(seventhslide_signage
    URI SeventhSlide.Signage
    VERSION 1.0
    OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/qml/SeventhSlide/Signage"
    IMPORTS SeventhSlide
    SOURCES
        machine_controller.hpp
    QML_FILES
        qml/SignageWindow.qml
        qml/MachineScreen.qml
        qml/StatusScreen.qml
    RESOURCES
        "${_ss_signage_logo}"
)

# Its QML type's header sits beside its source, where the generated type
# registration and the tests find it by name, as applib's do.
target_include_directories(seventhslide_signage
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

target_link_libraries(seventhslide_signage
    PUBLIC
        SeventhSlide::core
        SeventhSlide::link
        SeventhSlide::render
        SeventhSlide::audio
        SeventhSlide::applib
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Qt6::Qml
        Qt6::Quick
)
target_link_libraries(seventhslide_signage PRIVATE seventhslide_warnings)
target_compile_features(seventhslide_signage PUBLIC cxx_std_20)
