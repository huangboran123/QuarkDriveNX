cmake_minimum_required(VERSION 3.20)
project(QuarkDriveNX LANGUAGES C CXX)

set(QDNX_VERSION "0.5.0")
set(QDNX_BOREALIS_DIR "" CACHE PATH "Pinned xfangfang/borealis checkout")
set(MEDIA_PORTLIBS "$ENV{DEVKITPRO}/portlibs/switch" CACHE PATH "Locked QDNX media libraries")
set(GLFW_PORTLIBS "$ENV{DEVKITPRO}/portlibs/switch" CACHE PATH "Switch glfw3 library")
set(QDNX_MUPDF_SOURCE "" CACHE PATH "Verified MuPDF source tree")
set(QDNX_MUPDF_LIBS "" CACHE PATH "Static Switch MuPDF build output")
set(QDNX_ARCHIVE_SOURCE "" CACHE PATH "Verified libarchive 3.8.11 source tree")
set(QDNX_ARCHIVE_LIB "" CACHE FILEPATH "Static Switch libarchive")
set(QDNX_FONTS_DIR "" CACHE PATH "Optional directory containing NotoSansSC.ttf fallback font")

set(BOREALIS_REVISION "5f08b286f3df737f3321d2247a6fe633fcead03c")
if(NOT EXISTS "${QDNX_BOREALIS_DIR}/library/include/borealis.hpp")
    message(FATAL_ERROR "Set QDNX_BOREALIS_DIR; see README.md")
endif()
if(NOT EXISTS "${GLFW_PORTLIBS}/lib/libglfw3.a")
    message(FATAL_ERROR "Set GLFW_PORTLIBS; see README.md")
endif()
if(NOT EXISTS "${MEDIA_PORTLIBS}/lib/libmpv.a")
    message(FATAL_ERROR "Set MEDIA_PORTLIBS with Switch libmpv.a; see README.md")
endif()
if(NOT EXISTS "${QDNX_MUPDF_SOURCE}/include/mupdf/fitz.h" OR
   NOT EXISTS "${QDNX_MUPDF_LIBS}/libmupdf.a" OR
   NOT EXISTS "${QDNX_MUPDF_LIBS}/libmupdf-third.a")
    message(FATAL_ERROR "Set QDNX_MUPDF_SOURCE and QDNX_MUPDF_LIBS; build with tools/build_pdf_lib.sh")
endif()
if(NOT EXISTS "${QDNX_ARCHIVE_SOURCE}/libarchive/archive.h" OR NOT EXISTS "${QDNX_ARCHIVE_LIB}")
    message(FATAL_ERROR "Set QDNX_ARCHIVE_SOURCE and QDNX_ARCHIVE_LIB; build with tools/build_office_lib.sh")
endif()
if(EXISTS "${QDNX_BOREALIS_DIR}/.git/HEAD")
    file(STRINGS "${QDNX_BOREALIS_DIR}/.git/HEAD" checkout LIMIT_COUNT 1)
    if(NOT checkout STREQUAL BOREALIS_REVISION)
        message(FATAL_ERROR "Borealis checkout must be detached at ${BOREALIS_REVISION}")
    endif()
endif()

set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(DKP "$ENV{DEVKITPRO}")
set(PLATFORM_SWITCH ON)
set(USE_GLFW ON)
set(BOREALIS_USE_DEKO3D OFF)
set(USE_DEKO3D OFF)
set(USE_SDL2 OFF)
set(USE_LIBROMFS OFF)
set(BRLS_UNITY_BUILD ON)
set(CMAKE_UNITY_BUILD_BATCH_SIZE 16)
add_compile_definitions(__SWITCH__ __GLFW__)

include_directories(SYSTEM
    "${MEDIA_PORTLIBS}/include" "${GLFW_PORTLIBS}/include"
    "${DKP}/portlibs/switch/include" "${DKP}/libnx/include")
link_directories("${MEDIA_PORTLIBS}/lib" "${GLFW_PORTLIBS}/lib" "${DKP}/portlibs/switch/lib" "${DKP}/libnx/lib")
add_subdirectory("${QDNX_BOREALIS_DIR}/library" borealis-build)

set(sources
    main qdnx_client qdnx_codec_probe qdnx_history qdnx_hls qdnx_hls_io qdnx_image qdnx_input qdnx_media
    qdnx_native_io qdnx_office qdnx_pdf qdnx_playback qdnx_playstats qdnx_rangediag qdnx_session
    qdnx_switch qdnx_vault qdnx_vault_switch qdnx_view qdnx_wili_core qdnx_wire)
list(TRANSFORM sources PREPEND "${ROOT}/native/source/")
list(TRANSFORM sources APPEND ".cpp")

add_executable(qdnx ${sources}
    qdnx_borealis.cpp qdnx_borealis_browser.cpp qdnx_borealis_wili.cpp qdnx_ui_sound.cpp
    qdnx_switch_init.c
    "${ROOT}/source/util.cpp" "${ROOT}/third_party/qrcodegen.c")

set_target_properties(qdnx PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    OUTPUT_NAME "QuarkDriveNX"
    SUFFIX ".elf")

target_compile_definitions(qdnx PRIVATE
    QDNX_BOREALIS=1
    QDNX_TRY_HW=1
    QDNX_COMBINED=1
    QDNX_WILI_SETTINGS=1
    QDNX_WILI_EDITION=1
    QDNX_WILI_OPENGL=1
    QDNX_WILI_CORE=1
    QDNX_WINDOW_SWAP=1
    QDNX_WILI_OSD=1
    QDNX_PIPELINE_DIAG=1
    QDNX_NET_DIAG=1
    QDNX_SPEED_DIAG=1
    QDNX_NATIVE_NET=1
    QDNX_HLS=1
    QDNX_QUALITY_FIX=1
    QDNX_PC_DOWNLOAD=1
    QDNX_STREAM_SAVE=1
    QDNX_SAVE_TIMING=1
    QDNX_HLS_ONE_GET=1
    QDNX_HLS_FMP4=1
    QDNX_RANGE_DIAG=1
    QDNX_PDF=1
    QDNX_OFFICE=1)

target_include_directories(qdnx PRIVATE
    "${ROOT}/include" "${ROOT}/native/include" "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(qdnx SYSTEM PRIVATE
    "${ROOT}/third_party"
    "${QDNX_MUPDF_SOURCE}/include"
    "${QDNX_MUPDF_SOURCE}/source/fitz"
    "${QDNX_MUPDF_SOURCE}/thirdparty/libjpeg"
    "${QDNX_MUPDF_SOURCE}/scripts/libjpeg"
    "${QDNX_ARCHIVE_SOURCE}/libarchive"
    "${QDNX_BOREALIS_DIR}/library/include/borealis/extern/tinyxml2")
target_compile_options(qdnx PRIVATE -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8)

target_link_libraries(qdnx PRIVATE
    "-Wl,--start-group"
    borealis "${MEDIA_PORTLIBS}/lib/libmpv.a"
    avfilter avformat avcodec swresample swscale avutil
    ass harfbuzz fribidi freetype png16 lua5.1
    placebo glfw3 EGL glapi drm_nouveau
    dav1d webp bz2 mbedtls mbedx509 mbedcrypto curl
    "${QDNX_MUPDF_LIBS}/libmupdf.a" "${QDNX_MUPDF_LIBS}/libmupdf-third.a"
    "${QDNX_ARCHIVE_LIB}" tinyxml2 z nx m
    "-Wl,--end-group")

target_link_options(qdnx PRIVATE
    "LINKER:-Map,${CMAKE_CURRENT_BINARY_DIR}/QuarkDriveNX.map"
    "LINKER:--wrap=glfwSwapBuffers"
    "LINKER:--wrap=avformat_open_input"
    "LINKER:--wrap=avcodec_receive_frame"
    "LINKER:--wrap=avcodec_send_packet"
    "LINKER:--wrap=av_hwframe_transfer_data"
    "LINKER:--wrap=avio_open2"
    "LINKER:--wrap=avio_close"
    "LINKER:--wrap=ffurl_open_whitelist"
    "LINKER:--wrap=mbedtls_x509_crt_parse_file"
    "LINKER:--wrap=av_log")

set(ROMFS "${CMAKE_CURRENT_BINARY_DIR}/QuarkDriveNX-romfs")
set(NRO "${CMAKE_CURRENT_BINARY_DIR}/QuarkDriveNX.nro")
set(NACP "${CMAKE_CURRENT_BINARY_DIR}/QuarkDriveNX.nacp")
set(ICON "${ROOT}/art/icon.jpg")

set(ROMFS_CMDS
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ROMFS}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${QDNX_BOREALIS_DIR}/resources/i18n" "${ROMFS}/i18n"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${QDNX_BOREALIS_DIR}/resources/material" "${ROMFS}/material"
)
if(EXISTS "${QDNX_FONTS_DIR}/NotoSansSC.ttf")
    list(APPEND ROMFS_CMDS
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${ROMFS}/fonts"
        COMMAND "${CMAKE_COMMAND}" -E copy "${QDNX_FONTS_DIR}/NotoSansSC.ttf" "${ROMFS}/fonts/NotoSansSC.ttf"
    )
endif()

add_custom_command(OUTPUT "${NRO}"
    ${ROMFS_CMDS}
    COMMAND "${DKP}/tools/bin/nacptool" --create "云栈" "小怪" "${QDNX_VERSION}" "${NACP}"
    COMMAND "${DKP}/tools/bin/elf2nro" "$<TARGET_FILE:qdnx>" "${NRO}"
        "--icon=${ICON}" "--nacp=${NACP}" "--romfsdir=${ROMFS}"
    DEPENDS qdnx "${ICON}"
    VERBATIM)
add_custom_target(qdnx_nro ALL DEPENDS "${NRO}")
