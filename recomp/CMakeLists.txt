# halberd-recomp: host application for a statically recompiled Kirby 64.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# One target: halberd-recomp, the program (runtime + RT64 + HALBERD's own
# code). It holds no game code: it recompiles the game from the player's ROM
# when it starts (src/game_code.cpp, N64Recomp's live recompiler), so it
# builds and ships without a ROM. The program's layout follows
# Zelda64Recomp's CMakeLists.txt (GPL-3.0, Copyright (C) Zelda64Recomp
# contributors).
#
# Dependencies are NOT vendored. They are pinned clones under
# HALBERD_DEPS_DIR (default: ../third_party), fetched by recomp/deps.sh:
#   N64ModernRuntime  (librecomp + ultramodern, GPL-3.0; carries N64Recomp)
#   rt64              (renderer, MIT)
#   RecompAchievements (RecompLauncher's achievements, src/achievements.cpp;
#                      Recomp Achievements License 1.0, used under GPL-3.0)
#   librashader's C header (MIT; src/shader_filters.cpp loads the library,
#                      MPL-2.0, at run time: HALBERD_LIBRASHADER below)
# They are used unmodified. Never patch them in place.

cmake_minimum_required(VERSION 3.20)

if (APPLE)
    # C++20 library features (std::filesystem and friends) need macOS 11 at
    # run time, as in Zelda64Recomp.
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()

project(halberd_recomp LANGUAGES C CXX)

if (APPLE)
    # RT64 and plume have Objective-C++ sources (Metal, Cocoa); the languages
    # must be enabled here, above every target that links them.
    enable_language(OBJC OBJCXX)
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if (CMAKE_VERSION VERSION_GREATER_EQUAL "3.24.0")
    cmake_policy(SET CMP0135 NEW)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# Compilers: GCC or Clang on Linux, Apple Clang on macOS, clang-cl (Visual
# Studio's "C++ Clang tools") on Windows -- what the dependencies are built
# with upstream. MSVC's own cl.exe is not tried.
if (MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(HALBERD_CLANG_CL ON)
else()
    set(HALBERD_CLANG_CL OFF)
endif()
if (NOT CMAKE_SYSTEM_NAME MATCHES "Linux|Windows|Darwin")
    message(WARNING "halberd-recomp is built on Linux, Windows and macOS; ${CMAKE_SYSTEM_NAME} is untried.")
endif()
if (MSVC AND NOT HALBERD_CLANG_CL)
    message(WARNING "MSVC cl.exe is untried; configure with -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl.")
endif()

if (WIN32)
    # For every target, dependencies included: windows.h must not define
    # min/max (librecomp, RT64 and plume define this in their own scopes).
    # The constexpr std::mutex constructor of newer MSVC STLs crashes against
    # an older msvcp140.dll on the player's machine; opting out follows
    # Zelda64Recomp's CMakeLists.txt.
    add_compile_definitions(NOMINMAX _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
endif()
if (MSVC)
    # C++ exceptions may leave extern "C" functions. CMake's default /EHsc
    # tells the compiler they never do, but N64ModernRuntime ends a game
    # thread by throwing ultramodern::thread_terminated out of extern "C"
    # osDestroyThread: under /EHsc, clang-cl drops the catch for it in
    # _thread_func as unreachable, and a thread destroyed before it ran (the
    # game does this on scene changes) ended the program through
    # std::terminate. /EHs /EHc- (C++ exceptions, extern "C" may throw) is
    # what GCC and Clang do on Linux and macOS.
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/EHs> $<$<COMPILE_LANGUAGE:CXX>:/EHc->)
endif()
if (HALBERD_CLANG_CL)
    # Line tables and a halberd-recomp.pdb, for every target, so that the
    # crash report Play HALBERD.bat makes can name the functions on a
    # crashed thread's stack (it runs llvm-symbolizer). The generated code
    # stays as it was: /DEBUG alone would turn off unreferenced-code removal
    # and identical-code folding, so both are asked for again.
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-gline-tables-only>)
    add_link_options(/DEBUG /OPT:REF /OPT:ICF)
endif()

# ---------------------------------------------------------------- options

set(HALBERD_DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party" CACHE PATH
    "Directory holding the pinned N64ModernRuntime and rt64 clones (see deps.sh)")
option(HALBERD_WINDOWS_CONSOLE
       "Windows: build a console program (log in the console) instead of a windowed one" OFF)

get_filename_component(HALBERD_DEPS_DIR "${HALBERD_DEPS_DIR}" ABSOLUTE)
set(N64MODERNRUNTIME_DIR "${HALBERD_DEPS_DIR}/N64ModernRuntime")
set(RT64_DIR "${HALBERD_DEPS_DIR}/rt64")
set(XBRZ_DIR "${HALBERD_DEPS_DIR}/xbrz")
set(RECOMPACHIEVEMENTS_DIR "${HALBERD_DEPS_DIR}/RecompAchievements")
set(LIBRASHADER_DIR "${HALBERD_DEPS_DIR}/librashader")

set(TOMLPLUSPLUS_INCLUDE_DIR "${N64MODERNRUNTIME_DIR}/N64Recomp/lib/tomlplusplus/include")

foreach(dep_file
        "${N64MODERNRUNTIME_DIR}/CMakeLists.txt"
        "${N64MODERNRUNTIME_DIR}/N64Recomp/include/recomp.h"
        "${TOMLPLUSPLUS_INCLUDE_DIR}/toml++/toml.hpp"
        "${N64MODERNRUNTIME_DIR}/thirdparty/xxHash/xxh3.h"
        "${RT64_DIR}/CMakeLists.txt"
        "${RT64_DIR}/src/contrib/plume/CMakeLists.txt"
        "${XBRZ_DIR}/xbrz.cpp"
        "${LIBRASHADER_DIR}/include/librashader.h"
        "${RECOMPACHIEVEMENTS_DIR}/sdk/CMakeLists.txt")
    if (NOT EXISTS "${dep_file}")
        message(FATAL_ERROR
            "Missing ${dep_file}.\n"
            "Fetch the pinned dependencies first:  ${CMAKE_CURRENT_SOURCE_DIR}/deps.sh\n"
            "or point HALBERD_DEPS_DIR at a directory that holds them.")
    endif()
endforeach()

# ---------------------------------------------------------------- xBRZ
# The xBRZ (CPU) 2D texture filter ([graphics] texture_filter_preset =
# "xbrz-cpu", src/texture_upscale.cpp):
# xBRZ (GPL-3.0) as PPSSPP carries it, fetched unmodified by deps.sh. Its own
# library, so its "config.h" never meets N64Recomp's; src/xbrz_shim stands in
# for PPSSPP's platform header.
add_library(halberd_xbrz STATIC "${XBRZ_DIR}/xbrz.cpp" src/xbrz_scale.cpp)
target_include_directories(halberd_xbrz PRIVATE "${XBRZ_DIR}" src/xbrz_shim)

# ---------------------------------------------------------------- RT64

set(RT64_STATIC TRUE)
# Linux: RT64 draws into the SDL window through SDL's Vulkan surface support.
# RT64 only honours this on Linux; on Windows it takes the HWND (D3D12 or
# Vulkan) and on macOS the NSWindow and its CAMetalLayer (Metal), see
# create_window() in src/main.cpp.
set(RT64_SDL_WINDOW_VULKAN TRUE)
add_compile_definitions(HLSL_CPU)
# EXCLUDE_FROM_ALL (here and for the runtime): only what halberd-recomp links
# gets built, and the dependencies' own install rules (zstd's headers and
# programs, ...) stay out of `cmake --install`.
add_subdirectory(${RT64_DIR} ${CMAKE_BINARY_DIR}/rt64 EXCLUDE_FROM_ALL)
target_include_directories(rt64 PRIVATE ${CMAKE_BINARY_DIR}/rt64/src)

# ---------------------------------------------------------------- runtime

add_subdirectory(${N64MODERNRUNTIME_DIR} ${CMAKE_BINARY_DIR}/N64ModernRuntime EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------- game code

# What the game is recompiled with, compiled into the program: N64Recomp's
# configuration and the symbol file (names, addresses and sizes; no code), and
# the pictures of keys and buttons.
set(HALBERD_EMBEDDED_CPP "${CMAKE_BINARY_DIR}/embedded/gamecode_inputs.cpp")
add_custom_command(
    OUTPUT "${HALBERD_EMBEDDED_CPP}"
    COMMAND "${CMAKE_COMMAND}"
            "-DOUT=${HALBERD_EMBEDDED_CPP}"
            "-DNAMES=halberd_embedded_config|halberd_embedded_symbols|halberd_button_icons"
            "-DFILES=${CMAKE_CURRENT_SOURCE_DIR}/kirby64.toml|${CMAKE_CURRENT_SOURCE_DIR}/symbols/kirby.us.syms.toml|${CMAKE_CURRENT_SOURCE_DIR}/src/button_icons.png"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/kirby64.toml"
            "${CMAKE_CURRENT_SOURCE_DIR}/symbols/kirby.us.syms.toml"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/button_icons.png"
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
    COMMENT "Embedding kirby64.toml, the symbol file and the button pictures"
    VERBATIM)

# ---------------------------------------------------------------- app

# SDL2. Linux and macOS: the system's package (libsdl2-dev, Homebrew sdl2).
# Windows: RT64 links SDL2 by name from the SDL2 2.26.3 VC development
# package bundled in its tree (src/contrib/mupen64plus-win32-deps), so that
# is the default here too; point SDL2_DIR at another SDL2-devel-*-VC/cmake
# directory, or use vcpkg's sdl2, for a newer one.
set(HALBERD_RT64_SDL2_WIN "${RT64_DIR}/src/contrib/mupen64plus-win32-deps/SDL2-2.26.3")
if (WIN32 AND NOT SDL2_DIR AND EXISTS "${HALBERD_RT64_SDL2_WIN}/cmake/sdl2-config.cmake")
    set(SDL2_DIR "${HALBERD_RT64_SDL2_WIN}/cmake" CACHE PATH "SDL2 CMake package directory")
endif()
find_package(SDL2 REQUIRED)
set(THREADS_PREFER_PTHREAD_FLAG TRUE)
find_package(Threads REQUIRED)

# Recomp Achievements (src/achievements.cpp): the rl_achievements library,
# without its RetroAchievements part.
set(RL_ACH_RETROACHIEVEMENTS OFF)
add_subdirectory("${RECOMPACHIEVEMENTS_DIR}/sdk" ${CMAKE_BINARY_DIR}/rl_achievements EXCLUDE_FROM_ALL)

# The sources include <SDL2/SDL.h>, which every SDL2 package layout provides
# except SDL's VC development package (SDL.h straight in include/). For that
# one, forwarding headers under <build>/sdl2-forward/SDL2/ bridge the gap.
set(HALBERD_SDL2_INCLUDE_DIRS ${SDL2_INCLUDE_DIRS})
if (TARGET SDL2::SDL2)
    get_target_property(_sdl2_target_includes SDL2::SDL2 INTERFACE_INCLUDE_DIRECTORIES)
    if (_sdl2_target_includes)
        list(APPEND HALBERD_SDL2_INCLUDE_DIRS ${_sdl2_target_includes})
    endif()
endif()
set(HALBERD_SDL2_FORWARD_DIR "")
set(_sdl2_prefixed OFF)
foreach(dir ${HALBERD_SDL2_INCLUDE_DIRS} ${CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES})
    if (NOT dir MATCHES "^\\$<" AND EXISTS "${dir}/SDL2/SDL.h")
        set(_sdl2_prefixed ON)
        break()
    endif()
endforeach()
if (NOT _sdl2_prefixed)
    foreach(dir ${HALBERD_SDL2_INCLUDE_DIRS})
        if (NOT dir MATCHES "^\\$<" AND EXISTS "${dir}/SDL.h")
            set(HALBERD_SDL2_FORWARD_DIR "${CMAKE_BINARY_DIR}/sdl2-forward")
            file(GLOB _sdl2_headers RELATIVE "${dir}" "${dir}/*.h")
            foreach(h ${_sdl2_headers})
                file(CONFIGURE OUTPUT "${HALBERD_SDL2_FORWARD_DIR}/SDL2/${h}"
                     CONTENT "#include \"${dir}/${h}\"\n" @ONLY)
            endforeach()
            message(STATUS "halberd-recomp: SDL2 headers in ${dir}, forwarded as <SDL2/...>")
            break()
        endif()
    endforeach()
endif()

# Mods written in C++ (src/native_mods.hpp): a folder's code is in the program
# if the folder is there.
# HALBERD's own lighting.toml, built in (src/lighting.cpp).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lighting.toml")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/lighting.toml" HALBERD_LIGHTING)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/lighting_defaults.hpp"
     CONTENT "constexpr char kDefaults[] = R\"lighting(@HALBERD_LIGHTING@)lighting\";\n" @ONLY)
file(GLOB HALBERD_MOD_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mods/*/src/*.cpp")

# Which source this is, for Online (cmake/build_id.cmake): looked at in every build.
set(HALBERD_BUILD_ID_CPP "${CMAKE_CURRENT_BINARY_DIR}/build_id.cpp")
add_custom_target(halberd-build-id
    COMMAND ${CMAKE_COMMAND} "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUTPUT=${HALBERD_BUILD_ID_CPP}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_id.cmake"
    BYPRODUCTS "${HALBERD_BUILD_ID_CPP}"
    VERBATIM)

add_executable(halberd-recomp
    "${HALBERD_BUILD_ID_CPP}"
    src/main.cpp
    src/app_state.cpp
    src/app_icon.cpp
    src/asset_dump.cpp
    src/model_files.cpp
    src/picture_packs.cpp
    src/asset_packs.cpp
    src/settings.cpp
    src/test_pads.cpp
    src/japanese.cpp
    src/texture_seams.cpp
    src/rom.cpp
    src/rom_image.cpp
    src/sha1.cpp
    src/rt64_context.cpp
    src/s2dex_bg_copy.cpp
    src/texture_filter.cpp
    src/kirby_looks.cpp
    src/lighting.cpp
    src/kirby_draw.cpp
    src/native_mods.cpp
    ${HALBERD_MOD_SOURCES}
    src/mod_exports.cpp
    src/achievements.cpp
    src/border_zoom.cpp
    src/interp_guard.cpp
    src/list_guard.cpp
    src/texture_upscale.cpp
    src/cheats.cpp
    src/mods.cpp
    src/portable.cpp
    src/restart.cpp
    src/frame_margins.cpp
    src/menu_widescreen.cpp
    src/path_trace_capture.cpp
    src/input.cpp
    src/add_ons.cpp
    src/online.cpp
    src/online_net.cpp
    src/online_sync.cpp
    src/visitors.cpp
    src/input_script.cpp
    src/test_aids.cpp
    src/rom_picker.cpp
    src/menu.cpp
    src/menu_render.cpp
    src/path_trace_render.cpp
    src/button_icons.cpp
    src/picture_effects.cpp
    src/picture_tap.cpp
    src/shader_filters.cpp
    src/audio.cpp
    src/sound_files.cpp
    src/sound_packs.cpp
    src/game_audio.cpp
    src/model_packs.cpp
    "${RT64_DIR}/src/contrib/stb/stb_vorbis.c"
    src/rsp_ucode.cpp
    src/rsp_interp.cpp
    src/game_registration.cpp
    src/game_code.cpp
    "${HALBERD_EMBEDDED_CPP}"
    # N64Recomp's reader for its configuration and symbol files, which its
    # library leaves to the command-line tools (unmodified source).
    "${N64MODERNRUNTIME_DIR}/N64Recomp/src/config.cpp"
)

add_dependencies(halberd-recomp halberd-build-id)

if (WIN32)
    add_subdirectory(installer)
endif()

# ---------------------------------------------------------------- shaders
# Path tracing's shaders (shaders/, src/path_trace_render.cpp), compiled as
# RT64 compiles its own: its build_shader() runs RT64's DXC (SPIR-V
# everywhere, DXIL on Windows, Metal on macOS) and file_to_c makes C arrays
# of them. The DXC variables it reads are RT64's directory's, so they are
# set again here the way RT64 sets them.
if (WIN32)
    set(DXC "${RT64_DIR}/src/contrib/dxc/bin/x64/dxc.exe")
elseif (APPLE)
    if (CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
        find_library(ZLIB_LIBRARY NAMES z)
        get_filename_component(ZLIB_PATH ${ZLIB_LIBRARY} DIRECTORY)
        set(DXC "DYLD_LIBRARY_PATH=${RT64_DIR}/src/contrib/dxc/lib/x64:${ZLIB_PATH}" "${RT64_DIR}/src/contrib/dxc/bin/x64/dxc-macos")
    else()
        set(DXC "DYLD_LIBRARY_PATH=${RT64_DIR}/src/contrib/dxc/lib/arm64:${ZLIB_PATH}" "${RT64_DIR}/src/contrib/dxc/bin/arm64/dxc-macos")
    endif()
else()
    if (CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
        set(DXC "LD_LIBRARY_PATH=${RT64_DIR}/src/contrib/dxc/lib/x64" "${RT64_DIR}/src/contrib/dxc/bin/x64/dxc-linux")
    else()
        set(DXC "LD_LIBRARY_PATH=${RT64_DIR}/src/contrib/dxc/lib/arm64" "${RT64_DIR}/src/contrib/dxc/bin/arm64/dxc-linux")
    endif()
endif()
set(DXC_DXIL_OPTS "-Wno-ignored-attributes")
set(DXC_SPV_OPTS "-spirv" "-fspv-target-env=vulkan1.0" "-fvk-use-dx-layout")
set(HALBERD_DXC_CS_OPTS "-E" "CSMain" "-T" "cs_6_3")
set(HALBERD_DXC_VS_OPTS "-E" "VSMain" "-T" "vs_6_3" "-fvk-invert-y")
set(HALBERD_DXC_PS_OPTS "-E" "PSMain" "-T" "ps_6_3")
# -> <build>/halberd_shaders/<name>.hlsl.{spirv,dxil,metal}.h, <name>Blob{SPIRV,DXIL,MSL}
function(halberd_shader name)
    build_shader(halberd-recomp "shaders/${name}.hlsl" "${ARGN}" "halberd_shaders/${name}.hlsl")
    # build_shader() only knows the .hlsl itself.
    set(out "${CMAKE_BINARY_DIR}/halberd_shaders/${name}.hlsl")
    if (name MATCHES "^Effect")
        string(REPLACE "MSPS" "PS" common "${name}")
        set(common "${CMAKE_CURRENT_SOURCE_DIR}/shaders/EffectCommon.hlsli" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/EffectFaces.hlsli" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${common}.hlsl")
    else()
        set(common "${CMAKE_CURRENT_SOURCE_DIR}/shaders/PathTraceCommon.hlsli" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/PathTraceLightPS.hlsl")
    endif()
    add_custom_command(OUTPUT "${out}.spv" APPEND DEPENDS ${common})
    if (WIN32)
        add_custom_command(OUTPUT "${out}.dxil" APPEND DEPENDS ${common})
    endif()
endfunction()
halberd_shader(PathTraceTraceCS ${HALBERD_DXC_CS_OPTS})
halberd_shader(PathTraceTemporalCS ${HALBERD_DXC_CS_OPTS})
halberd_shader(PathTraceFilterCS ${HALBERD_DXC_CS_OPTS})
halberd_shader(PathTraceLightVS ${HALBERD_DXC_VS_OPTS})
halberd_shader(PathTraceLightPS ${HALBERD_DXC_PS_OPTS})
halberd_shader(PathTraceLightMSPS ${HALBERD_DXC_PS_OPTS})
halberd_shader(PathTraceLightWholePS ${HALBERD_DXC_PS_OPTS})
halberd_shader(PathTraceFarVS ${HALBERD_DXC_VS_OPTS})
halberd_shader(PathTraceFarPS ${HALBERD_DXC_PS_OPTS})
# The picture's effects (src/picture_effects.cpp).
halberd_shader(EffectMotionVS ${HALBERD_DXC_VS_OPTS})
foreach (pass Behind BehindMS BlurLay Blur Bright BrightMS Copy CopyMS Down EdgesNear Edges Focus FocusMS Glass GlassMS GlassAround GlassBlur GlassNear GlassLay Glow GlowMS Grow Half HalfMS Halo HaloCut Lay Mirror MirrorMS MotionAround MotionLay MotionNear Motion MotionMS OcclusionLay OcclusionLayMS Occlusion OcclusionMS Nearest Parts PartsMS Seam Shrink ShrinkMS Up)
    halberd_shader(Effect${pass}PS ${HALBERD_DXC_PS_OPTS})
endforeach()
# The screen filter's source image (src/shader_filters.cpp).
halberd_shader(FilterSourceVS ${HALBERD_DXC_VS_OPTS})
halberd_shader(FilterSourcePS ${HALBERD_DXC_PS_OPTS})
target_include_directories(halberd-recomp PRIVATE "${CMAKE_BINARY_DIR}")

if (CMAKE_SYSTEM_NAME MATCHES "Linux")
    # Must match how RT64 was built (its headers depend on it).
    target_compile_definitions(halberd-recomp PRIVATE RT64_SDL_WINDOW_VULKAN)
endif()
if (WIN32)
    # getenv, fopen, ... are fine here; keep the build log readable.
    target_compile_definitions(halberd-recomp PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

target_include_directories(halberd-recomp PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${N64MODERNRUNTIME_DIR}/N64Recomp/include"
    "${N64MODERNRUNTIME_DIR}/N64Recomp/src"        # config.h (src/game_code.cpp)
    "${N64MODERNRUNTIME_DIR}/thirdparty"
    "${RT64_DIR}/src"
    "${RT64_DIR}/src/rhi"
    "${RT64_DIR}/src/render"
    "${RT64_DIR}/src/contrib"
    "${RT64_DIR}/src/contrib/imgui"   # ImGui's backends include "imgui.h" (src/menu_render.cpp)
    "${RT64_DIR}/src/contrib/hlslpp/include"
    "${RT64_DIR}/src/contrib/dxc/inc"
    "${RT64_DIR}/src/contrib/plume"
    "${LIBRASHADER_DIR}/include"
    "${CMAKE_BINARY_DIR}/rt64/src"
    # toml++ (MIT, header-only) for settings.toml, from N64ModernRuntime's
    # N64Recomp submodule: no extra dependency to fetch.
    "${TOMLPLUSPLUS_INCLUDE_DIR}"
    ${HALBERD_SDL2_FORWARD_DIR}
    ${SDL2_INCLUDE_DIRS}
)

if (NOT (MSVC AND NOT HALBERD_CLANG_CL))
    target_compile_options(halberd-recomp PRIVATE -fno-strict-aliasing $<IF:$<BOOL:${HALBERD_CLANG_CL}>,/clang:-ffp-contract=off,-ffp-contract=off>)  # (same_math.hpp)
endif()

# librecomp's RSP vector unit (rsp_vu_impl.hpp, used by the recompiled
# aspMain) is written with SSSE3/SSE4.1 intrinsics. Nehalem (2008) is the
# baseline Zelda64Recomp builds its executable for as well. clang-cl has no
# /arch: value for SSE4.1, so the clang option goes through /clang:; cl.exe
# compiles intrinsics without a flag. On arm64 (Apple silicon) librecomp
# maps them to NEON through sse2neon.
if (CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
    if (HALBERD_CLANG_CL)
        target_compile_options(halberd-recomp PRIVATE /clang:-march=nehalem)
    elseif (NOT MSVC)
        target_compile_options(halberd-recomp PRIVATE -march=nehalem)
    endif()
endif()

target_link_libraries(halberd-recomp PRIVATE
    librecomp
    N64Recomp      # the recompiler (N64ModernRuntime's N64Recomp submodule)
    LiveRecomp     # its native-code generator (sljit)
    rabbitizer
    fmt
    ultramodern
    rt64
    halberd_xbrz
    rl_achievements
    nfd
    SDL2::SDL2
    Threads::Threads
    ${CMAKE_DL_LIBS}
)

if (CMAKE_SYSTEM_NAME MATCHES "Linux")
    target_link_libraries(halberd-recomp PRIVATE atomic)
    # Portable packages (tools/package.py) put SDL2 in lib/ next to the
    # program; without that folder the system's copy is used as before.
    set_target_properties(halberd-recomp PROPERTIES
        BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "\$ORIGIN/lib")
endif()

if (APPLE)
    # The menu (src/menu_render.cpp) uses RT64's Metal types and ImGui's
    # metal-cpp backend, built into rt64 with IMGUI_IMPL_METAL_CPP.
    target_include_directories(halberd-recomp PRIVATE "${RT64_DIR}/src/contrib/plume/contrib/metal-cpp")
    target_compile_definitions(halberd-recomp PRIVATE IMGUI_IMPL_METAL_CPP)
    # plume's Cocoa/Metal code (static, inside rt64) messages Foundation and
    # AppKit classes; CAMetalLayer comes from QuartzCore.
    target_link_libraries(halberd-recomp PRIVATE
        "-framework Foundation" "-framework AppKit" "-framework Metal" "-framework QuartzCore")
endif()

if (WIN32)
    # RT64 links "SDL2" and "SDL2main" by name, expecting its bundled
    # package's lib/x64 on the library path (SDL2main is never pulled in:
    # SDL_MAIN_HANDLED, console main()).
    target_link_directories(halberd-recomp PRIVATE "${HALBERD_RT64_SDL2_WIN}/lib/x64")
    target_link_libraries(halberd-recomp PRIVATE ws2_32)  # (Online)
    # The DLLs the executable loads at start: SDL2 and RT64's shader
    # compiler (dxcompiler.dll, which loads dxil.dll), next to the .exe.
    set(HALBERD_WIN_RUNTIME_DLLS
        "${RT64_DIR}/src/contrib/dxc/bin/x64/dxcompiler.dll"
        "${RT64_DIR}/src/contrib/dxc/bin/x64/dxil.dll")
    add_custom_command(TARGET halberd-recomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:SDL2::SDL2>" ${HALBERD_WIN_RUNTIME_DLLS}
                "$<TARGET_FILE_DIR:halberd-recomp>"
        VERBATIM)
    # A windowed program: started from Explorer or a launcher no console
    # window opens, and the log goes to halberd.log in the data directory
    # (src/main.cpp). Output that is redirected (a pipe, a file) still
    # arrives. main() stays the entry point.
    if (NOT HALBERD_WINDOWS_CONSOLE)
        set_target_properties(halberd-recomp PROPERTIES WIN32_EXECUTABLE ON)
        target_link_options(halberd-recomp PRIVATE "/ENTRY:mainCRTStartup")
    endif()
endif()

# ---------------------------------------------------------------- filters
# The shader presets shipped with HALBERD (filters/, each shader's licence
# beside it) are copied next to the program, where src/shader_filters.cpp
# looks for them (and the packages put them, tools/package.py).
# HALBERD_LIBRASHADER: a librashader library (tools/librashader.sh builds or
# fetches the pinned one) to put next to the program as well; without it the
# filters are off unless the system has librashader.
set(HALBERD_FILTERS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/filters")
add_custom_command(TARGET halberd-recomp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E remove_directory "$<TARGET_FILE_DIR:halberd-recomp>/filters"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${HALBERD_FILTERS_DIR}" "$<TARGET_FILE_DIR:halberd-recomp>/filters"
    VERBATIM)
# The mods HALBERD comes with (mods/): next to the program too, from where
# src/mods.cpp puts them in the player's mods folder. Its cheats (cheats/)
# are read from there (src/cheats.cpp).
set(HALBERD_MODS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/mods")
add_custom_command(TARGET halberd-recomp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E remove_directory "$<TARGET_FILE_DIR:halberd-recomp>/mods"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${HALBERD_MODS_DIR}" "$<TARGET_FILE_DIR:halberd-recomp>/mods"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "$<TARGET_FILE_DIR:halberd-recomp>/cheats"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/cheats" "$<TARGET_FILE_DIR:halberd-recomp>/cheats"
    VERBATIM)
set(HALBERD_LIBRASHADER "" CACHE FILEPATH "librashader library to ship next to halberd-recomp (tools/librashader.sh)")
if (HALBERD_LIBRASHADER)
    if (NOT EXISTS "${HALBERD_LIBRASHADER}")
        message(FATAL_ERROR "HALBERD_LIBRASHADER: ${HALBERD_LIBRASHADER} does not exist")
    endif()
    if (WIN32)
        set(HALBERD_LIBRASHADER_NAME "librashader.dll")
    elseif (APPLE)
        set(HALBERD_LIBRASHADER_NAME "librashader.dylib")
    else()
        set(HALBERD_LIBRASHADER_NAME "librashader.so")
    endif()
    add_custom_command(TARGET halberd-recomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HALBERD_LIBRASHADER}"
                "$<TARGET_FILE_DIR:halberd-recomp>/${HALBERD_LIBRASHADER_NAME}"
        VERBATIM)
    message(STATUS "halberd-recomp: librashader from ${HALBERD_LIBRASHADER}")
else()
    message(STATUS "halberd-recomp: no HALBERD_LIBRASHADER; shader filters need a system librashader")
endif()

# ---------------------------------------------------------------- install
#
#   cmake --install recomp/build --prefix ~/.local     (or /usr/local, ...)
#
# bin/halberd-recomp, the README and licences under share/doc/halberd-recomp,
# and on Linux a desktop entry and icon. Nothing derived from the ROM is
# installed: the game code is compiled into the binary, and the player
# supplies the ROM at run time.

include(GNUInstallDirs)
# Not CMAKE_INSTALL_DOCDIR: a subproject's include(GNUInstallDirs) may have
# cached it with its own project name first.
set(HALBERD_INSTALL_DOCDIR "${CMAKE_INSTALL_DATADIR}/doc/halberd-recomp")

install(TARGETS halberd-recomp RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
if (WIN32)
    install(FILES "$<TARGET_FILE:SDL2::SDL2>" ${HALBERD_WIN_RUNTIME_DLLS}
            DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
# The filters folder, and librashader where src/shader_filters.cpp looks
# from bin/: share/halberd-recomp/filters and lib/halberd-recomp (Linux).
install(DIRECTORY "${HALBERD_FILTERS_DIR}/" DESTINATION "${CMAKE_INSTALL_DATADIR}/halberd-recomp/filters")
install(DIRECTORY "${HALBERD_MODS_DIR}/" DESTINATION "${CMAKE_INSTALL_DATADIR}/halberd-recomp/mods" PATTERN "src" EXCLUDE)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/cheats/" DESTINATION "${CMAKE_INSTALL_DATADIR}/halberd-recomp/cheats")
if (HALBERD_LIBRASHADER)
    if (WIN32 OR APPLE)
        install(FILES "${HALBERD_LIBRASHADER}" DESTINATION "${CMAKE_INSTALL_BINDIR}" RENAME "${HALBERD_LIBRASHADER_NAME}")
    else()
        install(FILES "${HALBERD_LIBRASHADER}" DESTINATION "lib/halberd-recomp" RENAME "${HALBERD_LIBRASHADER_NAME}")
    endif()
endif()
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/README.md" DESTINATION "${HALBERD_INSTALL_DOCDIR}")
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../COPYING" DESTINATION "${HALBERD_INSTALL_DOCDIR}")

# Licences of the code linked into the executable.
set(HALBERD_THIRD_PARTY_LICENSES
    "N64ModernRuntime.txt|${N64MODERNRUNTIME_DIR}/COPYING"
    "N64Recomp.txt|${N64MODERNRUNTIME_DIR}/N64Recomp/LICENSE"
    "tomlplusplus.txt|${N64MODERNRUNTIME_DIR}/N64Recomp/lib/tomlplusplus/LICENSE"
    "miniz.txt|${N64MODERNRUNTIME_DIR}/thirdparty/miniz/LICENSE"
    "o1heap.txt|${N64MODERNRUNTIME_DIR}/thirdparty/o1heap/LICENSE"
    "xxHash.txt|${N64MODERNRUNTIME_DIR}/thirdparty/xxHash/LICENSE"
    "rt64.txt|${RT64_DIR}/LICENSE"
    "plume.txt|${RT64_DIR}/src/contrib/plume/LICENSE"
    "re-spirv.txt|${RT64_DIR}/src/contrib/re-spirv/LICENSE"
    "zstd.txt|${RT64_DIR}/src/contrib/zstd/LICENSE"
    "nativefiledialog-extended.txt|${RT64_DIR}/src/contrib/nativefiledialog-extended/LICENSE"
    "imgui.txt|${RT64_DIR}/src/contrib/imgui/LICENSE.txt"
    "implot.txt|${RT64_DIR}/src/contrib/implot/LICENSE"
    "im3d.txt|${RT64_DIR}/src/contrib/im3d/LICENSE"
    "hlslpp.txt|${RT64_DIR}/src/contrib/hlslpp/LICENSE"
    "ddspp.txt|${RT64_DIR}/src/contrib/ddspp/LICENSE"
    "stb.txt|${RT64_DIR}/src/contrib/stb/LICENSE"
    "LuckiestGuy.txt|${CMAKE_CURRENT_SOURCE_DIR}/dist/licenses/LuckiestGuy.txt"   # the menu's title font
    "XeluControllerPrompts.txt|${CMAKE_CURRENT_SOURCE_DIR}/dist/licenses/XeluControllerPrompts.txt"   # the menu's keys and buttons
    "xBRZ.txt|${XBRZ_DIR}/xbrz.h"   # GPL-3.0 notice at its top (as HALBERD's COPYING)
    "RecompAchievements.txt|${RECOMPACHIEVEMENTS_DIR}/LICENSE"
    "rcheevos.txt|${RECOMPACHIEVEMENTS_DIR}/sdk/third_party/rcheevos/LICENSE"
    "cJSON.txt|${RECOMPACHIEVEMENTS_DIR}/sdk/third_party/cjson/LICENSE"
    "librashader-header.txt|${LIBRASHADER_DIR}/include/librashader.h"   # MIT notice at its top
)
if (HALBERD_LIBRASHADER)
    # The library itself (MPL-2.0); where its source is: the notice file.
    list(APPEND HALBERD_THIRD_PARTY_LICENSES
         "librashader.txt|${LIBRASHADER_DIR}/LICENSE.md"
         "librashader-source.txt|${CMAKE_CURRENT_SOURCE_DIR}/dist/librashader-source.txt")
endif()
if (WIN32)
    # SDL2.dll is shipped next to the executable on Windows (see above).
    list(APPEND HALBERD_THIRD_PARTY_LICENSES "SDL2.txt|${SDL2_DIR}/../COPYING.txt")
    # dxcompiler.dll and dxil.dll too (DXC 1.7.2212, as RT64 vendors it;
    # RT64 carries no copy of their licence).
    list(APPEND HALBERD_THIRD_PARTY_LICENSES
         "DirectXShaderCompiler.txt|${CMAKE_CURRENT_SOURCE_DIR}/dist/licenses/DirectXShaderCompiler.txt"
         "DirectXShaderCompiler-ThirdPartyNotices.txt|${CMAKE_CURRENT_SOURCE_DIR}/dist/licenses/DirectXShaderCompiler-ThirdPartyNotices.txt")
endif()
foreach(entry ${HALBERD_THIRD_PARTY_LICENSES})
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 name)
    list(GET parts 1 file)
    if (EXISTS "${file}")
        install(FILES "${file}" DESTINATION "${HALBERD_INSTALL_DOCDIR}/licenses" RENAME "${name}")
    endif()
endforeach()

if (CMAKE_SYSTEM_NAME MATCHES "Linux")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/dist/halberd-recomp.desktop"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/dist/halberd-recomp.png"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps")
endif()
