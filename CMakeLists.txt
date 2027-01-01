cmake_minimum_required(VERSION 3.24)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" LRC_VERSION LIMIT_COUNT 1)
project(VirtualDJEmbeddedLyrics VERSION "${LRC_VERSION}" LANGUAGES CXX)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum supported macOS version")
    enable_language(OBJCXX)
endif()

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# lyrics_core parses untrusted binary ID3/LRC data from arbitrary audio files,
# so it is the highest-value target for sanitizer coverage. Off by default
# because ASan adds overhead and isn't meant for release artifacts.
option(LRC_ENABLE_SANITIZERS "Build lyrics_core and its tests with AddressSanitizer" OFF)

add_library(lyrics_core STATIC
    src/AsyncLyricsLoader.cpp
    src/Diagnostics.cpp
    src/Id3Lyrics.cpp
    src/LrcParser.cpp
    src/LyricsLoader.cpp
)
target_include_directories(lyrics_core PUBLIC src)
if(WIN32)
    target_link_libraries(lyrics_core PUBLIC shell32)
endif()
if(MSVC)
    # /WX here is deliberately stricter than the plugin targets below: this
    # library has no VirtualDJ SDK or platform headers to generate noise, so
    # warnings-as-errors is cheap insurance on the parsing code specifically.
    target_compile_options(lyrics_core PRIVATE /W4 /permissive- /EHsc /WX)
    if(LRC_ENABLE_SANITIZERS)
        # /Zi is required alongside /fsanitize=address: without it MSVC emits
        # C5072 ("ASan enabled without debug info"), which /WX above turns
        # into a hard error.
        target_compile_options(lyrics_core PUBLIC /fsanitize=address /Zi)
    endif()
endif()

if(APPLE)
    set(VDJ_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sdk/VirtualDJ8_SDK_20211003" CACHE PATH "VirtualDJ SDK headers")
    function(add_mac_vdj_plugin target source output_name)
        add_library(${target} MODULE ${source} ${ARGN})
        target_include_directories(${target} PRIVATE src)
        target_include_directories(${target} SYSTEM PRIVATE "${VDJ_SDK_DIR}")
        target_compile_definitions(${target} PRIVATE
            NODLLEXPORT LRC_PLUGIN_VERSION="${PROJECT_VERSION}")
        target_compile_options(${target} PRIVATE -Wall -Wextra -fobjc-arc)
        target_link_libraries(${target} PRIVATE lyrics_core
            "-framework Cocoa" "-framework Metal" "-framework CoreText")
        set_target_properties(${target} PROPERTIES
            PREFIX "" OUTPUT_NAME "${output_name}" BUNDLE TRUE BUNDLE_EXTENSION "bundle")
    endfunction()
    set(LRC_MAC_LYRICS_SOURCES
        src/MacTextLayer.mm src/MacLyricsWindow.mm src/LrclibLookup.cpp src/LrclibHttpMac.mm)
    add_mac_vdj_plugin(EmbeddedLyricsMaster src/MacLyricsPlugin.mm LRCMaster ${LRC_MAC_LYRICS_SOURCES})
    # Same source as LRC Master, built as an ordinary deck video FX (Plugins*/VideoEffect).
    add_mac_vdj_plugin(EmbeddedLyricsDeck src/MacLyricsPlugin.mm LRCDeck ${LRC_MAC_LYRICS_SOURCES})
    target_compile_definitions(EmbeddedLyricsDeck PRIVATE LRC_DECK_VARIANT=1)
    add_mac_vdj_plugin(Blackout src/MacBlackoutPlugin.mm LRCBlackOut)
endif()

option(BUILD_TESTING "Build parser tests" ON)
if(BUILD_TESTING)
    enable_testing()
    add_executable(lyrics_tests tests/LyricsTests.cpp)
    target_link_libraries(lyrics_tests PRIVATE lyrics_core)
    if(MSVC AND LRC_ENABLE_SANITIZERS)
        target_compile_options(lyrics_tests PRIVATE /fsanitize=address)
    endif()
    add_test(NAME lyrics_tests COMMAND lyrics_tests)
    if(WIN32)
        add_executable(renderer_tests
            tests/RendererTests.cpp
            src/BlackoutRenderer.cpp
            src/VideoRenderer.cpp
        )
        target_include_directories(renderer_tests PRIVATE src)
        target_compile_definitions(renderer_tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        if(MSVC)
            target_compile_options(renderer_tests PRIVATE /W4 /permissive- /EHsc)
        endif()
        target_link_libraries(renderer_tests PRIVATE d3d11 d3dcompiler)
        add_test(NAME renderer_tests COMMAND renderer_tests)
    endif()
    # Built-in LRCLIB fallback: shared matching code plus each platform's HTTPS layer.
    if(WIN32)
        add_executable(lrclib_tests tests/LrclibTests.cpp src/LrclibLookup.cpp src/LrclibHttpWin.cpp)
        target_compile_definitions(lrclib_tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        if(MSVC)
            target_compile_options(lrclib_tests PRIVATE /W4 /permissive- /EHsc /utf-8)
        endif()
        target_link_libraries(lrclib_tests PRIVATE winhttp)
    elseif(APPLE)
        add_executable(lrclib_tests tests/LrclibTests.cpp src/LrclibLookup.cpp src/LrclibHttpMac.mm)
        target_compile_options(lrclib_tests PRIVATE -Wall -Wextra -fobjc-arc)
        target_link_libraries(lrclib_tests PRIVATE "-framework Foundation")
    endif()
    # LRC timestamp shifting ("Start here" / "Shift timing"): header-only, every platform.
    add_executable(lrcshift_tests tests/LrcShiftTests.cpp)
    target_include_directories(lrcshift_tests PRIVATE src)
    if(MSVC)
        target_compile_options(lrcshift_tests PRIVATE /W4 /permissive- /EHsc /utf-8)
    endif()
    add_test(NAME lrcshift_tests COMMAND lrcshift_tests)
    # Untimed line position shared between plugin instances: header-only, every platform.
    find_package(Threads REQUIRED)
    add_executable(sharedline_tests tests/SharedLineTests.cpp)
    target_include_directories(sharedline_tests PRIVATE src)
    target_link_libraries(sharedline_tests PRIVATE Threads::Threads)
    if(MSVC)
        target_compile_options(sharedline_tests PRIVATE /W4 /permissive- /EHsc /utf-8)
    endif()
    add_test(NAME sharedline_tests COMMAND sharedline_tests)
    # Lyrics waiting for their MP3 to be unloaded, kept across restarts: header-only.
    add_executable(pendingjobs_tests tests/PendingJobsTests.cpp)
    target_include_directories(pendingjobs_tests PRIVATE src)
    target_link_libraries(pendingjobs_tests PRIVATE Threads::Threads)
    if(MSVC)
        target_compile_options(pendingjobs_tests PRIVATE /W4 /permissive- /EHsc /utf-8)
    endif()
    add_test(NAME pendingjobs_tests COMMAND pendingjobs_tests)
    if(TARGET lrclib_tests)
        target_include_directories(lrclib_tests PRIVATE src)
        add_test(NAME lrclib_tests COMMAND lrclib_tests)
    endif()
endif()

if(WIN32)
    set(VDJ_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sdk/VirtualDJ8_SDK_20211003" CACHE PATH "VirtualDJ SDK headers")
    if(EXISTS "${VDJ_SDK_DIR}/vdjPlugin8.h" AND EXISTS "${VDJ_SDK_DIR}/vdjVideo8.h")
        # Same source, two plugins: LRC Master (master-only overlay) and LRC Deck (an
        # ordinary Video FX for a single deck's FX chain, see LRC_DECK_VARIANT in Plugin.cpp).
        function(add_win_lyrics_plugin target output_name)
            add_library(${target} SHARED
                src/AdvancedDialog.cpp
                src/EmbeddedLyricsEditor.cpp
                src/LrclibHttpWin.cpp
                src/LrclibLookup.cpp
                src/LyricsPlugin.cpp
                src/TextTexture.cpp
                src/VideoRenderer.cpp
                src/PluginExports.def
            )
            target_include_directories(${target} PRIVATE src)
            target_include_directories(${target} SYSTEM PRIVATE "${VDJ_SDK_DIR}")
            target_compile_definitions(${target} PRIVATE
                UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN NODLLEXPORT
                LRC_PLUGIN_VERSION="${PROJECT_VERSION}" ${ARGN}
            )
            if(MSVC)
                target_compile_options(${target} PRIVATE /W4 /external:W0 /permissive- /EHsc)
                set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
            endif()
            target_link_libraries(${target} PRIVATE lyrics_core d3d11 d3dcompiler gdi32 comctl32 winhttp)
            set_target_properties(${target} PROPERTIES PREFIX "" OUTPUT_NAME "${output_name}")
        endfunction()
        add_win_lyrics_plugin(EmbeddedLyricsMaster LRCMaster)
        add_win_lyrics_plugin(EmbeddedLyricsDeck LRCDeck LRC_DECK_VARIANT=1)

        # Render-cost benchmark for the lyrics bitmap (not a test; run by hand).
        add_executable(texture_bench tests/TextureBench.cpp src/TextTexture.cpp src/VideoRenderer.cpp)
        target_include_directories(texture_bench PRIVATE src)
        target_include_directories(texture_bench SYSTEM PRIVATE "${VDJ_SDK_DIR}")
        target_compile_definitions(texture_bench PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        if(MSVC)
            target_compile_options(texture_bench PRIVATE /EHsc /utf-8)
        endif()
        target_link_libraries(texture_bench PRIVATE lyrics_core d3d11 d3dcompiler gdi32)

        add_library(Blackout SHARED
            src/BlackoutRenderer.cpp
            src/BlackoutPlugin.cpp
            src/PluginExports.def
        )
        target_include_directories(Blackout PRIVATE src)
        target_include_directories(Blackout SYSTEM PRIVATE "${VDJ_SDK_DIR}")
        target_compile_definitions(Blackout PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN NODLLEXPORT)
        target_compile_definitions(Blackout PRIVATE LRC_PLUGIN_VERSION="${PROJECT_VERSION}")
        if(MSVC)
            target_compile_options(Blackout PRIVATE /W4 /external:W0 /permissive- /EHsc)
            set_property(TARGET Blackout PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        endif()
        target_link_libraries(Blackout PRIVATE lyrics_core d3d11 d3dcompiler)
        set_target_properties(Blackout PROPERTIES PREFIX "" OUTPUT_NAME "LRCBlackOut")
    else()
        message(FATAL_ERROR "VirtualDJ SDK headers were not found")
    endif()
endif()