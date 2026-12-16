# halberd-recomp: host application for a statically recompiled Kirby 64.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Two targets: halberd-recomp, the program (runtime + RT64 + HALBERD's own
# code, no game code), and halberd-game, the game-code module it loads
# (N64Recomp's and RSPRecomp's output for a ROM, built only when that output
# is present; players get it built by the installer instead, see
# src/game_builder.cpp). The program's layout follows Zelda64Recomp's
# CMakeLists.txt (GPL-3.0, Copyright (C) Zelda64Recomp contributors).
#
# Dependencies are NOT vendored. They are pinned clones under
# HALBERD_DEPS_DIR (default: ../third_party), fetched by recomp/deps.sh:
#   N64ModernRuntime  (librecomp + ultramodern, GPL-3.0; carries N64Recomp)
#   rt64              (renderer, MIT)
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

# ---------------------------------------------------------------- options

set(HALBERD_DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party" CACHE PATH
    "Directory holding the pinned N64ModernRuntime and rt64 clones (see deps.sh)")
set(HALBERD_RECOMPILED_FUNCS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/RecompiledFuncs" CACHE PATH
    "N64Recomp output directory for the game code (funcs.h, funcs_*.c, lookup.cpp, recomp_overlays.inl)")
set(HALBERD_RSP_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/rsp/generated" CACHE PATH
    "RSPRecomp output directory (aspMain.cpp)")
option(HALBERD_WINDOWS_CONSOLE
       "Windows: build a console program (log in the console) instead of a windowed one" OFF)
option(HALBERD_HOST_ONLY
    "Build only the program, not the game-code module, even if RecompiledFuncs/ is populated" OFF)
if (HALBERD_FORCE_STUB_FUNCS)  # the option's old name
    set(HALBERD_HOST_ONLY ON)
endif()

get_filename_component(HALBERD_DEPS_DIR "${HALBERD_DEPS_DIR}" ABSOLUTE)
set(N64MODERNRUNTIME_DIR "${HALBERD_DEPS_DIR}/N64ModernRuntime")
set(RT64_DIR "${HALBERD_DEPS_DIR}/rt64")

set(TOMLPLUSPLUS_INCLUDE_DIR "${N64MODERNRUNTIME_DIR}/N64Recomp/lib/tomlplusplus/include")

foreach(dep_file
        "${N64MODERNRUNTIME_DIR}/CMakeLists.txt"
        "${N64MODERNRUNTIME_DIR}/N64Recomp/include/recomp.h"
        "${TOMLPLUSPLUS_INCLUDE_DIR}/toml++/toml.hpp"
        "${N64MODERNRUNTIME_DIR}/thirdparty/xxHash/xxh3.h"
        "${RT64_DIR}/CMakeLists.txt"
        "${RT64_DIR}/src/contrib/plume/CMakeLists.txt")
    if (NOT EXISTS "${dep_file}")
        message(FATAL_ERROR
            "Missing ${dep_file}.\n"
            "Fetch the pinned dependencies first:  ${CMAKE_CURRENT_SOURCE_DIR}/deps.sh\n"
            "or point HALBERD_DEPS_DIR at a directory that holds them.")
    endif()
endforeach()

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

# What the game-code module is generated from. The program carries a
# fingerprint of these files (HALBERD_GAMECODE_ID) and loads only a module
# built with the same one; the installer passes it to the compiler, so after
# an update that changes any of them the module is rebuilt from the ROM.
set(HALBERD_GAMECODE_INPUTS
    kirby64.toml symbols/kirby.us.syms.toml rsp/aspMain.toml
    module/halberd_module.h module/module_glue.cpp)
set(_halberd_gamecode_hashes "")
foreach(f ${HALBERD_GAMECODE_INPUTS})
    file(SHA1 "${CMAKE_CURRENT_SOURCE_DIR}/${f}" _h)
    string(APPEND _halberd_gamecode_hashes "${_h}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${f}")
endforeach()
string(SHA1 _halberd_gamecode_sha "${_halberd_gamecode_hashes}")
string(SUBSTRING "${_halberd_gamecode_sha}" 0 16 HALBERD_GAMECODE_ID)
message(STATUS "halberd-recomp: game-code id ${HALBERD_GAMECODE_ID}")

# Developer builds: when tools/generate.py has filled RecompiledFuncs/, the
# module is built here too, next to the program, from the same sources the
# installer compiles on a player's machine. See README.md, "Game code".
set(HALBERD_RECOMPILED_REQUIRED funcs.h lookup.cpp recomp_overlays.inl)
set(HALBERD_BUILD_MODULE ON)
if (HALBERD_HOST_ONLY)
    set(HALBERD_BUILD_MODULE OFF)
endif()
foreach(f ${HALBERD_RECOMPILED_REQUIRED})
    if (NOT EXISTS "${HALBERD_RECOMPILED_FUNCS_DIR}/${f}")
        set(HALBERD_BUILD_MODULE OFF)
    endif()
endforeach()

set(HALBERD_ASPMAIN_CPP "${HALBERD_RSP_GENERATED_DIR}/aspMain.cpp")

if (HALBERD_BUILD_MODULE)
    file(GLOB HALBERD_FUNC_SOURCES CONFIGURE_DEPENDS
        "${HALBERD_RECOMPILED_FUNCS_DIR}/*.c"
        "${HALBERD_RECOMPILED_FUNCS_DIR}/*.cpp")
    add_library(halberd-game SHARED ${HALBERD_FUNC_SOURCES} module/module_glue.cpp)
    set_target_properties(halberd-game PROPERTIES
        PREFIX ""
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    if (EXISTS "${HALBERD_ASPMAIN_CPP}")
        target_sources(halberd-game PRIVATE "${HALBERD_ASPMAIN_CPP}")
        message(STATUS "halberd-recomp: module with game code from ${HALBERD_RECOMPILED_FUNCS_DIR} "
                       "and audio microcode ${HALBERD_ASPMAIN_CPP}")
    else()
        target_compile_definitions(halberd-game PRIVATE HALBERD_MODULE_NO_ASPMAIN=1)
        message(STATUS "halberd-recomp: module with game code from ${HALBERD_RECOMPILED_FUNCS_DIR}; "
                       "no audio microcode (audio tasks complete silently)")
    endif()
    target_compile_definitions(halberd-game PRIVATE HALBERD_GAMECODE_ID="${HALBERD_GAMECODE_ID}")
    target_include_directories(halberd-game PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/module"
        "${HALBERD_RECOMPILED_FUNCS_DIR}"
        "${N64MODERNRUNTIME_DIR}/N64Recomp/include"
        "${N64MODERNRUNTIME_DIR}/ultramodern/include"
        "${N64MODERNRUNTIME_DIR}/librecomp/include"
        "${N64MODERNRUNTIME_DIR}/thirdparty")
    # N64Recomp's C relies on type punning through RDRAM. clang-cl takes
    # these GCC-style spellings as well.
    if (MSVC AND NOT HALBERD_CLANG_CL)
        target_compile_options(halberd-game PRIVATE /wd4101 /wd4189 /wd4013)
    else()
        target_compile_options(halberd-game PRIVATE
            -fno-strict-aliasing -Wno-unused-variable -Wno-unused-but-set-variable
            -Wno-implicit-function-declaration)
    endif()
    # The audio microcode's vector unit needs SSSE3/SSE4.1 (see the program).
    if (CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
        if (HALBERD_CLANG_CL)
            target_compile_options(halberd-game PRIVATE /clang:-march=nehalem)
        elseif (NOT MSVC)
            target_compile_options(halberd-game PRIVATE -march=nehalem)
        endif()
    endif()
else()
    message(STATUS "halberd-recomp: program only (no game-code module: "
                   "the installer builds it from the player's ROM)")
endif()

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

add_executable(halberd-recomp
    src/main.cpp
    src/app_state.cpp
    src/app_icon.cpp
    src/settings.cpp
    src/test_pads.cpp
    src/rom.cpp
    src/sha1.cpp
    src/rt64_context.cpp
    src/s2dex_bg_copy.cpp
    src/frame_margins.cpp
    src/input.cpp
    src/input_script.cpp
    src/test_aids.cpp
    src/rom_picker.cpp
    src/menu.cpp
    src/menu_render.cpp
    src/audio.cpp
    src/rsp_ucode.cpp
    src/game_registration.cpp
    src/game_module.cpp
)

target_compile_definitions(halberd-recomp PRIVATE HALBERD_GAMECODE_ID="${HALBERD_GAMECODE_ID}")
if (HALBERD_BUILD_MODULE)
    add_dependencies(halberd-recomp halberd-game)
endif()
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
    "${CMAKE_CURRENT_SOURCE_DIR}/module"
    "${N64MODERNRUNTIME_DIR}/N64Recomp/include"
    "${N64MODERNRUNTIME_DIR}/thirdparty"
    "${RT64_DIR}/src"
    "${RT64_DIR}/src/rhi"
    "${RT64_DIR}/src/render"
    "${RT64_DIR}/src/contrib"
    "${RT64_DIR}/src/contrib/imgui"   # ImGui's backends include "imgui.h" (src/menu_render.cpp)
    "${RT64_DIR}/src/contrib/hlslpp/include"
    "${RT64_DIR}/src/contrib/dxc/inc"
    "${RT64_DIR}/src/contrib/plume"
    "${CMAKE_BINARY_DIR}/rt64/src"
    # toml++ (MIT, header-only) for settings.toml, from N64ModernRuntime's
    # N64Recomp submodule: no extra dependency to fetch.
    "${TOMLPLUSPLUS_INCLUDE_DIR}"
    ${HALBERD_SDL2_FORWARD_DIR}
    ${SDL2_INCLUDE_DIRS}
)

if (NOT (MSVC AND NOT HALBERD_CLANG_CL))
    target_compile_options(halberd-recomp PRIVATE -fno-strict-aliasing)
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
    ultramodern
    rt64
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
)
if (WIN32)
    # SDL2.dll is shipped next to the executable on Windows (see above).
    list(APPEND HALBERD_THIRD_PARTY_LICENSES "SDL2.txt|${SDL2_DIR}/../COPYING.txt")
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
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/dist/halberd-recomp.svg"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
endif()
