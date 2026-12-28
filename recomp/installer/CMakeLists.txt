# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# halberd-setup: the Windows installer without its files (files.cpp).
# tools/release.py puts the release's .zip at its end. Not part of the normal
# build: ninja halberd-setup.

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../src/halberd.hpp" text)
string(REGEX MATCH "kVersion = \"([0-9.]+)" found "${text}")
set(version "${CMAKE_MATCH_1}")
if (NOT version)
    message(FATAL_ERROR "no kVersion in src/halberd.hpp")
endif()
string(REPLACE "." "," numbers "${version}")

enable_language(RC)
if (NOT MINIZ_DIR)
    set(MINIZ_DIR "${N64MODERNRUNTIME_DIR}/thirdparty/miniz")
endif()
add_executable(halberd-setup WIN32 EXCLUDE_FROM_ALL
    files.cpp
    roms.cpp
    updates.cpp
    window.cpp
    ../src/rom_image.cpp
    ../src/sha1.cpp
    setup.rc
    "${MINIZ_DIR}/miniz.c"
    "${MINIZ_DIR}/miniz_tdef.c"
    "${MINIZ_DIR}/miniz_tinfl.c"
    "${MINIZ_DIR}/miniz_zip.c"
)
# (miniz.h includes a header that miniz's own build makes)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/miniz_export.h" "#define MINIZ_EXPORT\n")
target_include_directories(halberd-setup PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${MINIZ_DIR}" ../src)
target_compile_features(halberd-setup PRIVATE cxx_std_20)
target_compile_definitions(halberd-setup PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:HALBERD_VERSION=L\"${version}\";UNICODE;_UNICODE;NOMINMAX;_WIN32_WINNT=0x0A00;WINVER=0x0A00;_CRT_SECURE_NO_WARNINGS>")
set_source_files_properties(setup.rc PROPERTIES
    COMPILE_DEFINITIONS "HALBERD_VERSION_NUMBERS=${numbers},0"
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/halberd.ico;${CMAKE_CURRENT_SOURCE_DIR}/setup.manifest;${CMAKE_CURRENT_SOURCE_DIR}/../../assets/halberd-logo.png")
target_link_libraries(halberd-setup PRIVATE gdiplus dwmapi winhttp bcrypt ole32 uuid shell32 advapi32 user32 gdi32)
# One file that needs nothing: the C++ library is in it.
if (MSVC)
    set_target_properties(halberd-setup PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded)
    target_link_options(halberd-setup PRIVATE /MANIFEST:NO)  # (setup.rc has it)
else()
    target_compile_options(halberd-setup PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-municode>")
    target_link_options(halberd-setup PRIVATE -municode -static -s)
endif()
