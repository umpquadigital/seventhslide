# Hardening for every target of a Release build, fetched and vendored code
# included. Release alone: _FORTIFY_SOURCE needs optimization and gets in the
# sanitizers' way (linux-asan is RelWithDebInfo). Position independence is
# the exception, as CMake sets it for every configuration.
#
# _GLIBCXX_ASSERTIONS is left off: it slows the shadows and glows a fade
# paints on every frame. Windows' linker randomizes addresses and keeps data
# from running by itself, and macOS makes every program position independent.
# MSVC builds no package. packaging/linux/check_hardening.sh checks a Linux
# program for these.
if(MSVC)
    return()
endif()

include(CheckCXXCompilerFlag)

set(_ss_hardening -fstack-protector-strong)
if(NOT APPLE)
    # Apple's headers fortify by themselves. The level is the project's,
    # whatever the compiler or CMAKE_CXX_FLAGS defined: undefined first, as
    # Ubuntu's GCC defines it and a second value warns.
    list(APPEND _ss_hardening -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(_ss_flag IN ITEMS -fstack-clash-protection -fcf-protection)
        string(MAKE_C_IDENTIFIER "SEVENTHSLIDE_HAS${_ss_flag}" _ss_has_flag)
        check_cxx_compiler_flag(${_ss_flag} ${_ss_has_flag})
        if(${_ss_has_flag})
            list(APPEND _ss_hardening ${_ss_flag})
        endif()
    endforeach()
    # A program loaded at a random address, with every symbol found and its
    # table made read-only before main.
    include(CheckPIESupported)
    check_pie_supported(LANGUAGES CXX)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_link_options("$<$<CONFIG:Release>:LINKER:-z,relro,-z,now>")
endif()
add_compile_options("$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX,OBJCXX>>:${_ss_hardening}>")
