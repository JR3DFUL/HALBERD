# halberd-recomp: host application for a statically recompiled Kirby 64.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The target layout (RecompiledFuncs static library + runtime + RT64 linked
# into one executable) follows Zelda64Recomp's CMakeLists.txt (GPL-3.0,
# Copyright (C) Zelda64Recomp contributors), cut down to what a game with no
# launcher UI needs.
#
# Dependencies are NOT vendored. They are pinned clones under
# HALBERD_DEPS_DIR (default: ../third_party), fetched by recomp/deps.sh:
#   N64ModernRuntime  (librecomp + ultramodern, GPL-3.0; carries N64Recomp)
#   rt64              (renderer, MIT)
# They are used unmodified. Never patch them in place.

cmake_minimum_required(VERSION 3.20)

project(halberd_recomp LANGUAGES C CXX)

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

if (NOT CMAKE_SYSTEM_NAME MATCHES "Linux")
    message(WARNING "halberd-recomp has only been built on Linux so far.")
endif()

# ---------------------------------------------------------------- options

set(HALBERD_DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party" CACHE PATH
    "Directory holding the pinned N64ModernRuntime and rt64 clones (see deps.sh)")
set(HALBERD_RECOMPILED_FUNCS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/RecompiledFuncs" CACHE PATH
    "N64Recomp output directory for the game code (funcs.h, funcs_*.c, lookup.cpp, recomp_overlays.inl)")
set(HALBERD_RSP_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/rsp/generated" CACHE PATH
    "RSPRecomp output directory (aspMain.cpp)")
option(HALBERD_ALLOW_STUB_FUNCS
    "Build against a generated stub function table when RecompiledFuncs/ is empty" ON)
option(HALBERD_FORCE_STUB_FUNCS
    "Always build against the stub function table (host-only build), even if RecompiledFuncs/ is populated" OFF)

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

# The slot for N64Recomp's output. A real build needs at least these three
# files in HALBERD_RECOMPILED_FUNCS_DIR; funcs_*.c (or one .c per function)
# alongside them. See README.md, "The RecompiledFuncs slot".
set(HALBERD_RECOMPILED_REQUIRED funcs.h lookup.cpp recomp_overlays.inl)

set(HALBERD_FUNCS_DIR "${HALBERD_RECOMPILED_FUNCS_DIR}")
set(HALBERD_USING_STUB ${HALBERD_FORCE_STUB_FUNCS})
foreach(f ${HALBERD_RECOMPILED_REQUIRED})
    if (NOT EXISTS "${HALBERD_RECOMPILED_FUNCS_DIR}/${f}")
        set(HALBERD_USING_STUB ON)
    endif()
endforeach()

if (HALBERD_USING_STUB)
    if (NOT HALBERD_ALLOW_STUB_FUNCS)
        message(FATAL_ERROR
            "${HALBERD_RECOMPILED_FUNCS_DIR} does not hold N64Recomp output "
            "(${HALBERD_RECOMPILED_REQUIRED}). Run the generator, or configure "
            "with -DHALBERD_ALLOW_STUB_FUNCS=ON for a host-only build.")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(HALBERD_FUNCS_DIR "${CMAKE_BINARY_DIR}/RecompiledFuncsStub")
    execute_process(
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_stub_funcs.py"
                "${HALBERD_FUNCS_DIR}"
        RESULT_VARIABLE stub_rc)
    if (NOT stub_rc EQUAL 0)
        message(FATAL_ERROR "tools/gen_stub_funcs.py failed (${stub_rc})")
    endif()
    message(WARNING
        "No recompiled game code in ${HALBERD_RECOMPILED_FUNCS_DIR}: building the "
        "HOST ONLY against a stub function table (${HALBERD_FUNCS_DIR}). The binary "
        "opens its window and renderer and stops at the game entrypoint with a "
        "'no game code' message.")
else()
    message(STATUS "halberd-recomp: game code from ${HALBERD_RECOMPILED_FUNCS_DIR}")
endif()

file(GLOB HALBERD_FUNC_SOURCES CONFIGURE_DEPENDS
    "${HALBERD_FUNCS_DIR}/*.c"
    "${HALBERD_FUNCS_DIR}/*.cpp")

add_library(RecompiledFuncs STATIC ${HALBERD_FUNC_SOURCES})

target_compile_options(RecompiledFuncs PRIVATE
    -fno-strict-aliasing
    -Wno-unused-variable
    -Wno-unused-but-set-variable
    -Wno-implicit-function-declaration
)

target_include_directories(RecompiledFuncs PRIVATE
    "${HALBERD_FUNCS_DIR}"
    "${N64MODERNRUNTIME_DIR}/N64Recomp/include"
    "${N64MODERNRUNTIME_DIR}/ultramodern/include"
    "${N64MODERNRUNTIME_DIR}/librecomp/include"
)

# ---------------------------------------------------------------- RSP

set(HALBERD_ASPMAIN_CPP "${HALBERD_RSP_GENERATED_DIR}/aspMain.cpp")
if (EXISTS "${HALBERD_ASPMAIN_CPP}")
    set(HALBERD_HAVE_ASPMAIN ON)
    message(STATUS "halberd-recomp: recompiled audio microcode ${HALBERD_ASPMAIN_CPP}")
else()
    set(HALBERD_HAVE_ASPMAIN OFF)
    message(STATUS "halberd-recomp: no ${HALBERD_ASPMAIN_CPP}; audio tasks complete "
                   "silently (run rsp/gen_aspmain.sh once the ROM is present)")
endif()

# ---------------------------------------------------------------- app

find_package(SDL2 REQUIRED)
set(THREADS_PREFER_PTHREAD_FLAG TRUE)
find_package(Threads REQUIRED)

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
    src/audio.cpp
    src/rsp_ucode.cpp
    src/game_registration.cpp
)

if (HALBERD_HAVE_ASPMAIN)
    target_sources(halberd-recomp PRIVATE "${HALBERD_ASPMAIN_CPP}")
    target_compile_definitions(halberd-recomp PRIVATE HALBERD_HAVE_ASPMAIN=1)
endif()

if (HALBERD_USING_STUB)
    target_compile_definitions(halberd-recomp PRIVATE HALBERD_STUB_FUNCS=1)
endif()

target_compile_definitions(halberd-recomp PRIVATE
    RT64_SDL_WINDOW_VULKAN
    HALBERD_RECOMPILED_FUNCS_DIR="${HALBERD_FUNCS_DIR}"
)

target_include_directories(halberd-recomp PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${HALBERD_FUNCS_DIR}"
    "${N64MODERNRUNTIME_DIR}/N64Recomp/include"
    "${N64MODERNRUNTIME_DIR}/thirdparty"
    "${RT64_DIR}/src"
    "${RT64_DIR}/src/rhi"
    "${RT64_DIR}/src/render"
    "${RT64_DIR}/src/contrib"
    "${RT64_DIR}/src/contrib/hlslpp/include"
    "${RT64_DIR}/src/contrib/dxc/inc"
    "${RT64_DIR}/src/contrib/plume"
    "${CMAKE_BINARY_DIR}/rt64/src"
    # toml++ (MIT, header-only) for settings.toml, from N64ModernRuntime's
    # N64Recomp submodule: no extra dependency to fetch.
    "${TOMLPLUSPLUS_INCLUDE_DIR}"
    ${SDL2_INCLUDE_DIRS}
)

target_compile_options(halberd-recomp PRIVATE -fno-strict-aliasing)

# librecomp's RSP vector unit (rsp_vu_impl.hpp, used by the recompiled
# aspMain) is written with SSSE3/SSE4.1 intrinsics. Nehalem (2008) is the
# baseline Zelda64Recomp builds its executable for as well.
if (CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
    target_compile_options(halberd-recomp PRIVATE -march=nehalem)
endif()

target_link_libraries(halberd-recomp PRIVATE
    RecompiledFuncs
    librecomp
    ultramodern
    rt64
    SDL2::SDL2
    Threads::Threads
    ${CMAKE_DL_LIBS}
)

if (CMAKE_SYSTEM_NAME MATCHES "Linux")
    target_link_libraries(halberd-recomp PRIVATE atomic)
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
