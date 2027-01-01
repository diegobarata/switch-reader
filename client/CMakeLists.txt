cmake_minimum_required(VERSION 3.16)
project(switch-reader LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Detect Nintendo Switch cross-compilation
set(IS_SWITCH OFF)
if(NINTENDO_SWITCH OR CMAKE_SYSTEM_NAME STREQUAL "NintendoSwitch" OR SWITCH)
    set(IS_SWITCH ON)
endif()

# Third-party static library (miniz + pugixml + sqlite3 amalgamation)
add_library(sr_third_party STATIC
    third_party/miniz.c
    third_party/pugixml.cpp
    third_party/sqlite3.c
)
target_include_directories(sr_third_party PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
if(IS_SWITCH)
    target_compile_definitions(sr_third_party PUBLIC
        __SWITCH__
        MINIZ_NO_ARCHIVE_WRITING_APIS
        MINIZ_NO_ZLIB_APIS
        _FILE_OFFSET_BITS=64
        SQLITE_OS_UNIX=1
        SQLITE_THREADSAFE=0
        SQLITE_OMIT_WAL=1
        SQLITE_MAX_MMAP_SIZE=0
        SQLITE_OMIT_LOAD_EXTENSION=1
        SQLITE_TEMP_STORE=3
        SQLITE_NO_SYNC=1
    )
    target_compile_options(sr_third_party PRIVATE -w)
else()
    target_compile_definitions(sr_third_party PUBLIC
        MINIZ_NO_ARCHIVE_WRITING_APIS
        MINIZ_NO_ZLIB_APIS
        SQLITE_OMIT_LOAD_EXTENSION=1
    )
    target_compile_options(sr_third_party PRIVATE -w)
endif()

# Source files
set(SR_SOURCES
    src/main.cpp
    src/core/Config.cpp
    src/core/Database.cpp
    src/core/ApiClient.cpp
    src/epub/XhtmlParser.cpp
    src/epub/EpubDocument.cpp
    src/epub/LayoutEngine.cpp
    src/render/GlyphAtlas.cpp
    src/render/Renderer.cpp
    src/ui/LibraryView.cpp
    src/ui/ReaderView.cpp
    src/ui/SettingsView.cpp
    src/ui/App.cpp
)

if(IS_SWITCH)
    list(APPEND SR_SOURCES src/platform/SwitchPlatform.cpp)
else()
    list(APPEND SR_SOURCES src/platform/DesktopPlatform.cpp)
endif()

add_executable(switch-reader ${SR_SOURCES})

target_include_directories(switch-reader PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_compile_options(switch-reader PRIVATE
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
)

# Dependencies via pkg-config
if(IS_SWITCH)
    if(DEFINED ENV{DEVKITPRO})
        set(DKP_ROOT "$ENV{DEVKITPRO}")
    else()
        set(DKP_ROOT "/opt/devkitpro")
    endif()
    set(ENV{PKG_CONFIG_LIBDIR} "${DKP_ROOT}/portlibs/switch/lib/pkgconfig")
    set(ENV{PKG_CONFIG_PATH} "${DKP_ROOT}/portlibs/switch/lib/pkgconfig")
    if(EXISTS "${DKP_ROOT}/portlibs/switch/bin/aarch64-none-elf-pkg-config")
        set(PKG_CONFIG_EXECUTABLE "${DKP_ROOT}/portlibs/switch/bin/aarch64-none-elf-pkg-config" CACHE FILEPATH "" FORCE)
    endif()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED sdl2)
    pkg_check_modules(FREETYPE REQUIRED freetype2)
    pkg_check_modules(HARFBUZZ REQUIRED harfbuzz)
    pkg_check_modules(LIBCURL REQUIRED libcurl)

    target_compile_definitions(switch-reader PRIVATE __SWITCH__)
    target_include_directories(switch-reader PRIVATE
        ${SDL2_INCLUDE_DIRS}
        ${FREETYPE_INCLUDE_DIRS}
        ${HARFBUZZ_INCLUDE_DIRS}
        ${LIBCURL_INCLUDE_DIRS}
        "${DKP_ROOT}/libnx/include"
        "${DKP_ROOT}/portlibs/switch/include"
    )
    target_link_directories(switch-reader PRIVATE
        ${SDL2_LIBRARY_DIRS}
        ${FREETYPE_LIBRARY_DIRS}
        ${HARFBUZZ_LIBRARY_DIRS}
        ${LIBCURL_LIBRARY_DIRS}
        "${DKP_ROOT}/libnx/lib"
        "${DKP_ROOT}/portlibs/switch/lib"
    )
    target_link_libraries(switch-reader PRIVATE
        sr_third_party
        -Wl,--start-group
        ${SDL2_STATIC_LDFLAGS}
        ${HARFBUZZ_STATIC_LDFLAGS}
        ${FREETYPE_STATIC_LDFLAGS}
        ${LIBCURL_STATIC_LDFLAGS}
        nx
        m
        -Wl,--end-group
    )

    # Package NACP + NRO with icon and romfs
    set(NACP_PATH "${CMAKE_CURRENT_BINARY_DIR}/switch-reader.nacp")
    set(NRO_PATH "${CMAKE_CURRENT_BINARY_DIR}/switch-reader.nro")
    set(ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/res/icon.jpg")
    set(ROMFS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/romfs")

    add_custom_command(TARGET switch-reader POST_BUILD
        COMMAND "${DKP_ROOT}/tools/bin/nacptool" --create "Switch Reader" "Diego" "1.0.0" "${NACP_PATH}"
        COMMAND "${DKP_ROOT}/tools/bin/elf2nro" "$<TARGET_FILE:switch-reader>" "${NRO_PATH}"
            "--nacp=${NACP_PATH}"
            "--icon=${ICON_PATH}"
            "--romfsdir=${ROMFS_DIR}"
        COMMENT "Packaging switch-reader.nro (with icon and romfs)..."
        VERBATIM
    )
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
    pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
    pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
    pkg_check_modules(LIBCURL REQUIRED IMPORTED_TARGET libcurl)

    target_link_libraries(switch-reader PRIVATE
        sr_third_party
        PkgConfig::SDL2
        PkgConfig::FREETYPE
        PkgConfig::HARFBUZZ
        PkgConfig::LIBCURL
    )
endif()
