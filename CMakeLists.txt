cmake_minimum_required(VERSION 3.20)
project(QuarkDriveNXChecks LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(qdnx_core STATIC native/source/qdnx_wire.cpp native/source/qdnx_client.cpp
    native/source/qdnx_media.cpp native/source/qdnx_image.cpp native/source/qdnx_input.cpp
    native/source/qdnx_playstats.cpp native/source/qdnx_session.cpp source/util.cpp)
find_package(Threads REQUIRED)
target_link_libraries(qdnx_core PUBLIC Threads::Threads)
target_include_directories(qdnx_core SYSTEM PUBLIC third_party)
target_include_directories(qdnx_core PUBLIC native/include include)
target_include_directories(qdnx_core SYSTEM PRIVATE third_party)
if(MSVC)
    target_compile_options(qdnx_core PUBLIC /utf-8 /W4)
else()
    target_compile_options(qdnx_core PUBLIC -Wall -Wextra -Wpedantic)
endif()

add_executable(qdnx_tests native/tests/test_client.cpp)
target_link_libraries(qdnx_tests PRIVATE qdnx_core)
enable_testing()
add_executable(qdnx_usb_live_packet native/tests/test_usb_live.cpp)
target_include_directories(qdnx_usb_live_packet PRIVATE native/include include third_party)
add_test(NAME qdnx_usb_live_private_packet COMMAND qdnx_usb_live_packet)
add_executable(qdnx_sync_ledger native/tests/test_sync_lab.cpp native/source/qdnx_sync_lab.cpp)
target_include_directories(qdnx_sync_ledger PRIVATE native/include)
add_test(NAME qdnx_sync_matched_frames COMMAND qdnx_sync_ledger)
set(QDNX_TEST_CURL_HEADERS "" CACHE PATH "Directory with curl/curl.h for the no-network native stream test")
if(QDNX_TEST_CURL_HEADERS)
    add_executable(qdnx_native_stream_test native/tests/test_native_stream.cpp)
    target_link_libraries(qdnx_native_stream_test PRIVATE qdnx_core)
    target_include_directories(qdnx_native_stream_test SYSTEM PRIVATE "${QDNX_TEST_CURL_HEADERS}")
    target_compile_definitions(qdnx_native_stream_test PRIVATE CURL_STATICLIB NOMINMAX)
    add_test(NAME qdnx_native_stream_offline COMMAND qdnx_native_stream_test)
    add_test(NAME qdnx_hls_one_get_offline COMMAND qdnx_native_stream_test --hls)
endif()
add_test(NAME qdnx_protocol_and_download COMMAND qdnx_tests)

foreach(target qdnx_pc_download_tests qdnx_stream_save_tests)
    add_executable(${target} native/tests/test_client.cpp native/source/qdnx_client.cpp
        native/source/qdnx_wire.cpp native/source/qdnx_hls.cpp)
    target_compile_definitions(${target} PRIVATE QDNX_PC_DOWNLOAD=1 QDNX_HLS=1)
    target_link_libraries(${target} PRIVATE qdnx_core)
endforeach()
add_test(NAME qdnx_pc_download_endpoint_and_protocol COMMAND qdnx_pc_download_tests)
target_compile_definitions(qdnx_stream_save_tests PRIVATE QDNX_STREAM_SAVE=1)
add_test(NAME qdnx_stream_save_single_get_and_validation COMMAND qdnx_stream_save_tests)
add_test(NAME qdnx_stream_save_receive_write_and_finish_timing COMMAND qdnx_stream_save_tests --save-timing)

add_executable(qdnx_range_diag_test native/tests/test_range_diag.cpp native/source/qdnx_rangediag.cpp
    native/source/qdnx_client.cpp native/source/qdnx_wire.cpp)
target_compile_definitions(qdnx_range_diag_test PRIVATE QDNX_PC_DOWNLOAD=1)
target_link_libraries(qdnx_range_diag_test PRIVATE qdnx_core)
add_test(NAME qdnx_range_206_matched_connection_ab_without_storage COMMAND qdnx_range_diag_test)

option(QDNX_TEST_PDF "Build native PDF tests against pinned MuPDF static libraries" OFF)
if(QDNX_TEST_PDF)
    set(QDNX_MUPDF_SOURCE "" CACHE PATH "Verified MuPDF source directory")
    set(QDNX_MUPDF_LIBS "" CACHE PATH "Host MuPDF archive directory")
    find_package(Freetype REQUIRED)
    find_package(ZLIB REQUIRED)
    target_compile_definitions(qdnx_core PUBLIC QDNX_PDF=1)
    add_library(qdnx_pdf_host STATIC native/source/qdnx_pdf.cpp)
    target_include_directories(qdnx_pdf_host SYSTEM PUBLIC "${QDNX_MUPDF_SOURCE}/include")
    target_link_libraries(qdnx_pdf_host PUBLIC qdnx_core PRIVATE "${QDNX_MUPDF_LIBS}/libmupdf.a"
        "${QDNX_MUPDF_LIBS}/libmupdf-third.a" Freetype::Freetype ZLIB::ZLIB m)
    add_executable(qdnx_pdf_test native/tests/test_pdf.cpp)
    target_link_libraries(qdnx_pdf_test PRIVATE qdnx_pdf_host)
    add_test(NAME qdnx_pdf_pages_touch_zoom_and_ranges COMMAND qdnx_pdf_test)
    set_tests_properties(qdnx_pdf_pages_touch_zoom_and_ranges PROPERTIES TIMEOUT 45)
endif()

option(QDNX_TEST_OFFICE "Build native Office tests with libarchive and the pinned TinyXML2 sources" OFF)
if(QDNX_TEST_OFFICE)
    set(QDNX_ARCHIVE_SOURCE "" CACHE PATH "Verified libarchive source tree")
    set(QDNX_ARCHIVE_LIB "" CACHE FILEPATH "Host static libarchive")
    set(QDNX_BOREALIS_DIR "" CACHE PATH "Pinned Borealis checkout supplying TinyXML2")
    if(NOT EXISTS "${QDNX_ARCHIVE_SOURCE}/libarchive/archive.h" OR NOT EXISTS "${QDNX_ARCHIVE_LIB}")
        message(FATAL_ERROR "Set QDNX_ARCHIVE_SOURCE and QDNX_ARCHIVE_LIB")
    endif()
    find_package(ZLIB REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    target_compile_definitions(qdnx_core PUBLIC QDNX_OFFICE=1)
    add_library(qdnx_office_host STATIC native/source/qdnx_office.cpp
        "${QDNX_BOREALIS_DIR}/library/lib/extern/tinyxml2/tinyxml2.cpp")
    target_include_directories(qdnx_office_host SYSTEM PRIVATE "${QDNX_ARCHIVE_SOURCE}/libarchive"
        "${QDNX_BOREALIS_DIR}/library/include/borealis/extern/tinyxml2")
    target_link_libraries(qdnx_office_host PUBLIC qdnx_core PRIVATE "${QDNX_ARCHIVE_LIB}" ZLIB::ZLIB)
    set(office_fixtures "${CMAKE_CURRENT_BINARY_DIR}/office-fixtures")
    add_custom_command(OUTPUT "${office_fixtures}/ready.txt"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/native/tests/office_fixtures.py" "${office_fixtures}"
        DEPENDS native/tests/office_fixtures.py VERBATIM)
    add_custom_target(qdnx_office_fixtures DEPENDS "${office_fixtures}/ready.txt")
    add_executable(qdnx_office_test native/tests/test_office.cpp)
    target_link_libraries(qdnx_office_test PRIVATE qdnx_office_host)
    add_dependencies(qdnx_office_test qdnx_office_fixtures)
    add_test(NAME qdnx_office_text_order_touch_and_limits COMMAND qdnx_office_test "${office_fixtures}")
    set_tests_properties(qdnx_office_text_order_touch_and_limits PROPERTIES TIMEOUT 45)
endif()

add_executable(qdnx_media_tests native/tests/test_media.cpp)
target_link_libraries(qdnx_media_tests PRIVATE qdnx_core)
add_test(NAME qdnx_memory_preview_and_ranges COMMAND qdnx_media_tests)

add_executable(qdnx_input_tests native/tests/test_input.cpp)
target_link_libraries(qdnx_input_tests PRIVATE qdnx_core)
add_test(NAME qdnx_touch_profile_and_cookie_scope COMMAND qdnx_input_tests)

add_executable(qdnx_combined_input_tests native/tests/test_input.cpp native/source/qdnx_input.cpp)
target_compile_definitions(qdnx_combined_input_tests PRIVATE QDNX_COMBINED=1 QDNX_WILI_SETTINGS=1)
target_link_libraries(qdnx_combined_input_tests PRIVATE qdnx_core)
add_test(NAME qdnx_combined_play_settings_touch COMMAND qdnx_combined_input_tests)

add_executable(qdnx_wili_osd_test native/tests/test_wili_osd.cpp native/source/qdnx_input.cpp
    native/source/qdnx_hls.cpp native/source/qdnx_wire.cpp native/source/qdnx_client.cpp)
target_compile_definitions(qdnx_wili_osd_test PRIVATE QDNX_WILI_OSD=1 QDNX_HLS=1 QDNX_WILI_OPENGL=1
    QDNX_WILI_CORE=1 QDNX_PIPELINE_DIAG=1 QDNX_WILI_EDITION=1 QDNX_WILI_SETTINGS=1 QDNX_TRY_HW=1 QDNX_COMBINED=1)
target_link_libraries(qdnx_wili_osd_test PRIVATE qdnx_core)
add_test(NAME qdnx_wili_fullscreen_osd_touch_and_state COMMAND qdnx_wili_osd_test)

add_executable(qdnx_hls_discovery_test native/tests/test_hls_discovery.cpp native/source/qdnx_hls.cpp
    native/source/qdnx_wire.cpp native/source/qdnx_client.cpp)
target_compile_definitions(qdnx_hls_discovery_test PRIVATE QDNX_HLS=1)
target_link_libraries(qdnx_hls_discovery_test PRIVATE qdnx_core)
add_test(NAME qdnx_hls_discovery_range_and_sequential_cdn COMMAND qdnx_hls_discovery_test)

add_executable(qdnx_hls_fmp4_tests native/tests/test_hls_fmp4.cpp native/source/qdnx_hls.cpp
    native/source/qdnx_wire.cpp native/source/qdnx_client.cpp)
target_compile_definitions(qdnx_hls_fmp4_tests PRIVATE QDNX_HLS=1 QDNX_HLS_FMP4=1)
target_link_libraries(qdnx_hls_fmp4_tests PRIVATE qdnx_core)
add_test(NAME qdnx_hls_fmp4_authorization_and_manifest COMMAND qdnx_hls_fmp4_tests)

set(QDNX_TEST_FFMPEG_EXE "" CACHE FILEPATH "Local FFmpeg CLI for an offline HLS fMP4 fixture")
if(QDNX_TEST_FFMPEG_EXE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME qdnx_hls_fmp4_local_decode_and_seek
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/native/tests/hls_fmp4_local.py"
            "${QDNX_TEST_FFMPEG_EXE}" "$<TARGET_FILE:qdnx_hls_fmp4_tests>" "${CMAKE_CURRENT_BINARY_DIR}/fmp4-fixtures")
    set_tests_properties(qdnx_hls_fmp4_local_decode_and_seek PROPERTIES TIMEOUT 60)
endif()

add_executable(qdnx_speed_diag_test native/tests/test_netdiag.cpp native/source/qdnx_input.cpp)
target_compile_definitions(qdnx_speed_diag_test PRIVATE QDNX_SPEED_DIAG=1 QDNX_NATIVE_NET=1 QDNX_WILI_OSD=1
    QDNX_HLS=1 QDNX_WILI_OPENGL=1 QDNX_WILI_CORE=1 QDNX_PIPELINE_DIAG=1 QDNX_WILI_EDITION=1
    QDNX_WILI_SETTINGS=1 QDNX_TRY_HW=1 QDNX_COMBINED=1)
target_link_libraries(qdnx_speed_diag_test PRIVATE qdnx_core)
add_test(NAME qdnx_home_speed_diag_budget_and_input COMMAND qdnx_speed_diag_test)

add_executable(qdnx_browser_tests native/tests/test_browser.cpp)
target_link_libraries(qdnx_browser_tests PRIVATE qdnx_core)
add_test(NAME qdnx_native_browser_layout_and_navigation COMMAND qdnx_browser_tests)

add_executable(qdnx_button_palette_test native/tests/test_button_palette.cpp)
target_include_directories(qdnx_button_palette_test PRIVATE borealis native/include)
add_test(NAME qdnx_borealis_button_contrast COMMAND qdnx_button_palette_test)

add_executable(qdnx_borealis_video_route_test native/tests/test_borealis_video_route.cpp)
target_include_directories(qdnx_borealis_video_route_test PRIVATE borealis include native/include third_party)
add_test(NAME qdnx_borealis_video_draw_dispatch COMMAND qdnx_borealis_video_route_test)

add_executable(qdnx_theme_tests native/tests/test_theme.cpp native/source/qdnx_view.cpp third_party/qrcodegen.c)
target_link_libraries(qdnx_theme_tests PRIVATE qdnx_core)
add_test(NAME qdnx_theme_switch_brand_and_qr COMMAND qdnx_theme_tests)

add_executable(qdnx_startup_tests native/tests/test_startup.cpp)
target_link_libraries(qdnx_startup_tests PRIVATE qdnx_core)
add_test(NAME qdnx_socket_startup_and_error_codes COMMAND qdnx_startup_tests)

add_executable(qdnx_playstats_tests native/tests/test_playstats.cpp)
target_link_libraries(qdnx_playstats_tests PRIVATE qdnx_core)
add_test(NAME qdnx_playback_diagnostics_and_seek_policy COMMAND qdnx_playstats_tests)
add_executable(qdnx_pipeline_meter native/tests/test_pipeline_meter.cpp)
target_link_libraries(qdnx_pipeline_meter PRIVATE qdnx_core)
add_test(NAME qdnx_pipeline_window_and_stall_attribution COMMAND qdnx_pipeline_meter)

option(QDNX_TEST_VAULT "Build encrypted login record tests (mbedTLS 2.28 development files)" OFF)
if(QDNX_TEST_VAULT)
    find_path(QDNX_MBEDTLS_INCLUDE mbedtls/gcm.h REQUIRED)
    find_library(QDNX_MBEDCRYPTO mbedcrypto REQUIRED)
    add_executable(qdnx_vault_test native/tests/test_vault.cpp native/source/qdnx_vault.cpp)
    target_include_directories(qdnx_vault_test SYSTEM PRIVATE ${QDNX_MBEDTLS_INCLUDE})
    target_link_libraries(qdnx_vault_test PRIVATE qdnx_core ${QDNX_MBEDCRYPTO})
    add_test(NAME qdnx_encrypted_session_integrity COMMAND qdnx_vault_test)
endif()

add_executable(qdnx_preview native/tests/preview.cpp native/source/qdnx_view.cpp third_party/qrcodegen.c)
target_include_directories(qdnx_preview SYSTEM PRIVATE third_party)
target_link_libraries(qdnx_preview PRIVATE qdnx_core)

option(QDNX_TEST_PLAYER "Build the real libmpv test with local generated fixtures" OFF)
option(QDNX_TEST_HLS "Exercise the HLS edition against a local in-memory test origin" OFF)
if(QDNX_TEST_HLS)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "The HLS player harness uses ELF libmpv symbol resolution (use Linux or WSL)")
    endif()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(HLS_LIBS REQUIRED IMPORTED_TARGET mpv libavformat libavutil)
    find_program(FFMPEG_BIN ffmpeg REQUIRED)
    target_sources(qdnx_core PRIVATE native/source/qdnx_hls.cpp)
    target_compile_definitions(qdnx_core PUBLIC QDNX_HLS=1)
    set(hls_fixtures "${CMAKE_CURRENT_BINARY_DIR}/hls-fixtures")
    foreach(grade high super)
        if(grade STREQUAL "high")
            set(dim 960x540)
        else()
            set(dim 1440x810)
        endif()
        set(playlist "${hls_fixtures}/${grade}/index.m3u8")
        add_custom_command(OUTPUT "${playlist}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${hls_fixtures}/${grade}"
            COMMAND ${FFMPEG_BIN} -y -nostdin -v error -f lavfi -i "testsrc2=size=${dim}:rate=12"
                -f lavfi -i sine=frequency=880:sample_rate=48000 -t 14 -threads 1 -c:v libx264 -preset ultrafast
                -pix_fmt yuv420p -crf 32 -g 24 -sc_threshold 0 -c:a aac -f hls -hls_time 2 -hls_playlist_type vod
                -hls_flags independent_segments -hls_segment_filename "${hls_fixtures}/${grade}/part%d.ts" "${playlist}"
            VERBATIM)
        list(APPEND hls_playlist_fixtures "${playlist}")
    endforeach()
    add_custom_target(qdnx_hls_fixtures DEPENDS ${hls_playlist_fixtures})
    add_executable(qdnx_hls_tests native/tests/test_hls.cpp native/source/qdnx_hls_io.cpp native/source/qdnx_playback.cpp)
    target_compile_definitions(qdnx_hls_tests PRIVATE QDNX_HOST_HLS_INTERPOSE=1)
    target_link_options(qdnx_hls_tests PRIVATE "LINKER:--export-dynamic-symbol=avformat_open_input")
    target_link_libraries(qdnx_hls_tests PRIVATE qdnx_core PkgConfig::HLS_LIBS ${CMAKE_DL_LIBS})
    add_dependencies(qdnx_hls_tests qdnx_hls_fixtures)
    add_test(NAME qdnx_hls_permissions_switch_resume_and_seek COMMAND qdnx_hls_tests "${hls_fixtures}")
    set_tests_properties(qdnx_hls_permissions_switch_resume_and_seek PROPERTIES TIMEOUT 55)
    set(original_fixture "${CMAKE_CURRENT_BINARY_DIR}/original-io.mp4")
    add_custom_command(OUTPUT "${original_fixture}"
        COMMAND ${FFMPEG_BIN} -nostdin -v error -y -f lavfi -i testsrc2=size=1280x720:rate=24
            -f lavfi -i sine=frequency=660:sample_rate=48000 -t 6 -c:v libx264 -preset ultrafast
            -threads:v 2 -pix_fmt yuv420p -g 24 -b:v 20M -minrate 20M -maxrate 20M -bufsize 2M
            -x264-params nal-hrd=cbr -c:a aac -movflags +faststart "${original_fixture}" VERBATIM)
    add_custom_target(qdnx_original_fixture DEPENDS "${original_fixture}")
    add_executable(qdnx_original_io_test native/tests/test_original_io.cpp native/source/qdnx_hls_io.cpp
        native/source/qdnx_playback.cpp)
    target_compile_definitions(qdnx_original_io_test PRIVATE QDNX_HOST_HLS_INTERPOSE=1)
    target_link_options(qdnx_original_io_test PRIVATE "LINKER:--export-dynamic-symbol=avformat_open_input")
    target_link_libraries(qdnx_original_io_test PRIVATE qdnx_core PkgConfig::HLS_LIBS ${CMAKE_DL_LIBS})
    add_dependencies(qdnx_original_io_test qdnx_original_fixture)
    add_test(NAME qdnx_original_high_bitrate_ranged_io COMMAND qdnx_original_io_test "${original_fixture}" --check)
    set_tests_properties(qdnx_original_high_bitrate_ranged_io PROPERTIES TIMEOUT 70)
    add_executable(qdnx_hls_input_tests native/tests/test_hls_input.cpp native/source/qdnx_input.cpp)
    target_compile_definitions(qdnx_hls_input_tests PRIVATE QDNX_DEKO3D=1 QDNX_COMBINED=1 QDNX_WILI_SETTINGS=1)
    target_link_libraries(qdnx_hls_input_tests PRIVATE qdnx_core)
    add_test(NAME qdnx_hls_visible_quality_touch_and_cancel COMMAND qdnx_hls_input_tests)
endif()
if(QDNX_TEST_PLAYER)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
    find_program(FFMPEG_BIN ffmpeg REQUIRED)
    set(fixtures ${CMAKE_CURRENT_BINARY_DIR}/media-fixtures)
    add_custom_command(OUTPUT ${fixtures}/demo.mp4 ${fixtures}/demo.png ${fixtures}/demo.jpg
        COMMAND ${CMAKE_COMMAND} -E make_directory ${fixtures}
        COMMAND ${FFMPEG_BIN} -v error -y -f lavfi -i testsrc2=size=480x270:rate=24
            -f lavfi -i sine=frequency=440:sample_rate=48000 -t 12 -c:v libx264 -threads 2
            -g 24 -preset ultrafast -pix_fmt yuv420p -c:a aac -movflags +faststart ${fixtures}/demo.mp4
        COMMAND ${FFMPEG_BIN} -v error -y -f lavfi -i color=0x1052ff:size=128x72
            -frames:v 1 -threads 1 -update 1 ${fixtures}/demo.png
        COMMAND ${FFMPEG_BIN} -v error -y -f lavfi -i color=0xf28930:size=96x64
            -frames:v 1 -threads 1 -update 1 ${fixtures}/demo.jpg
        VERBATIM)
    add_custom_target(qdnx_av_fixtures DEPENDS ${fixtures}/demo.mp4 ${fixtures}/demo.png ${fixtures}/demo.jpg)
    set(cadence_clip "${fixtures}/moving-4k-main10.mp4")
    add_custom_command(OUTPUT "${cadence_clip}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${fixtures}"
        COMMAND ${FFMPEG_BIN} -nostdin -v error -y -f lavfi -i testsrc2=size=3840x2160:rate=24
            -f lavfi -i sine=frequency=640:sample_rate=48000 -t 6 -c:v libx265 -preset ultrafast
            -x265-params pools=3:frame-threads=2:log-level=error -threads 3 -pix_fmt yuv420p10le
            -crf 29 -tag:v hvc1 -c:a aac -movflags +faststart "${cadence_clip}"
        VERBATIM)
    add_custom_target(qdnx_cadence_clip DEPENDS "${cadence_clip}")
    add_executable(qdnx_player_test native/tests/test_player.cpp native/source/qdnx_playback.cpp)
    target_link_libraries(qdnx_player_test PRIVATE qdnx_core PkgConfig::MPV)
    add_dependencies(qdnx_player_test qdnx_av_fixtures)
    add_test(NAME qdnx_mp4_decode_pause_seek_and_images COMMAND qdnx_player_test
        ${fixtures}/demo.mp4 ${fixtures}/demo.png ${fixtures}/demo.jpg)
    set_tests_properties(qdnx_mp4_decode_pause_seek_and_images PROPERTIES TIMEOUT 36)

    option(QDNX_TEST_OPENGL "Exercise the advanced mpv FBO path using headless Mesa/EGL" OFF)
    if(QDNX_TEST_OPENGL)
        pkg_check_modules(EGL_GL REQUIRED IMPORTED_TARGET egl gl)
        add_executable(qdnx_framebench native/tests/test_frame_presentation.cpp native/source/qdnx_wili_gl.cpp)
        target_compile_definitions(qdnx_framebench PRIVATE QDNX_HEADLESS_GL=1)
        target_link_libraries(qdnx_framebench PRIVATE qdnx_core PkgConfig::MPV PkgConfig::EGL_GL)
        add_dependencies(qdnx_framebench qdnx_cadence_clip)
        add_test(NAME qdnx_local_hevc_distinct_frame_presentation COMMAND qdnx_framebench "${cadence_clip}")
        set_tests_properties(qdnx_local_hevc_distinct_frame_presentation PROPERTIES TIMEOUT 55 RUN_SERIAL TRUE
            ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;MESA_SHADER_CACHE_DISABLE=true;LP_NUM_THREADS=4")
        add_executable(qdnx_gl_test native/tests/test_gl_player.cpp native/source/qdnx_playback.cpp)
        target_compile_definitions(qdnx_gl_test PRIVATE QDNX_TRY_HW=1 QDNX_COMBINED=1 QDNX_WILI_SETTINGS=1 QDNX_HEADLESS_GL=1)
        target_link_libraries(qdnx_gl_test PRIVATE qdnx_core PkgConfig::MPV PkgConfig::EGL_GL)
        add_dependencies(qdnx_gl_test qdnx_av_fixtures)
        add_test(NAME qdnx_opengl_advanced_fbo_and_safe_fallback COMMAND qdnx_gl_test ${fixtures}/demo.mp4)
        set_tests_properties(qdnx_opengl_advanced_fbo_and_safe_fallback PROPERTIES TIMEOUT 65
            ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;MESA_SHADER_CACHE_DISABLE=true")

        set(gl_4k "${fixtures}/moving-4k30-main10.mp4")
        add_custom_command(OUTPUT "${gl_4k}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${fixtures}"
            COMMAND ${FFMPEG_BIN} -nostdin -v error -y -f lavfi -i testsrc2=size=3840x2160:rate=30
                -f lavfi -i sine=frequency=400:sample_rate=48000 -t 4 -c:v libx265 -preset ultrafast
                -x265-params pools=3:frame-threads=2:log-level=error -threads 3 -pix_fmt yuv420p10le
                -crf 29 -tag:v hvc1 -c:a aac -movflags +faststart "${gl_4k}" VERBATIM)
        add_custom_target(qdnx_wili_gl_4k_fixture DEPENDS "${gl_4k}")
        add_dependencies(qdnx_framebench qdnx_wili_gl_4k_fixture)
        add_test(NAME qdnx_wili_opengl_4k30_fbo_pixels COMMAND qdnx_framebench "${gl_4k}" --wili-fbo30)
        set_tests_properties(qdnx_wili_opengl_4k30_fbo_pixels PROPERTIES TIMEOUT 32 RUN_SERIAL TRUE
            ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;MESA_SHADER_CACHE_DISABLE=true;LP_NUM_THREADS=4")
        if(QDNX_TEST_HLS)
            set(gl_defs QDNX_WILI_OPENGL=1 QDNX_WILI_EDITION=1 QDNX_WILI_SETTINGS=1 QDNX_TRY_HW=1 QDNX_COMBINED=1)
            set(marked "${fixtures}/gl-orientation.mp4")
            add_custom_command(OUTPUT "${marked}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${fixtures}"
                COMMAND ${FFMPEG_BIN} -nostdin -v error -y -f lavfi -i
                    "testsrc2=size=640x360:rate=30,drawbox=x=0:y=0:w=iw:h=ih/4:color=red:t=fill,drawbox=x=0:y=3*ih/4:w=iw:h=ih/4:color=blue:t=fill"
                    -f lavfi -i sine=frequency=440:sample_rate=48000 -t 9 -threads 2 -c:v libx264 -preset ultrafast
                    -pix_fmt yuv420p -g 30 -c:a aac -movflags +faststart "${marked}" VERBATIM)
            add_custom_target(qdnx_wili_gl_markers DEPENDS "${marked}")
            add_executable(qdnx_wili_gl_test native/tests/test_wili_gl.cpp native/source/qdnx_playback.cpp
                native/source/qdnx_wili_gl.cpp native/source/qdnx_hls_io.cpp)
            target_compile_definitions(qdnx_wili_gl_test PRIVATE ${gl_defs} QDNX_HEADLESS_GL=1 QDNX_HOST_HLS_INTERPOSE=1)
            target_link_options(qdnx_wili_gl_test PRIVATE "LINKER:--export-dynamic-symbol=avformat_open_input")
            target_link_libraries(qdnx_wili_gl_test PRIVATE qdnx_core PkgConfig::HLS_LIBS PkgConfig::EGL_GL ${CMAKE_DL_LIBS})
            add_dependencies(qdnx_wili_gl_test qdnx_hls_fixtures qdnx_wili_gl_markers)
            add_test(NAME qdnx_wili_opengl_original_hls_quad_and_controls COMMAND qdnx_wili_gl_test "${marked}" "${hls_fixtures}")
            set_tests_properties(qdnx_wili_opengl_original_hls_quad_and_controls PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE
                ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;MESA_SHADER_CACHE_DISABLE=true;LP_NUM_THREADS=4")
            add_executable(qdnx_wili_gl_input native/tests/test_hls_input.cpp native/source/qdnx_input.cpp)
            target_compile_definitions(qdnx_wili_gl_input PRIVATE ${gl_defs})
            target_link_libraries(qdnx_wili_gl_input PRIVATE qdnx_core)
            add_test(NAME qdnx_wili_opengl_cloud_quality_touch COMMAND qdnx_wili_gl_input)

            pkg_check_modules(TRACE_CODEC REQUIRED IMPORTED_TARGET libavcodec)
            set(trace_hevc "${fixtures}/pipeline-720-hevc.mp4")
            add_custom_command(OUTPUT "${trace_hevc}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${fixtures}"
                COMMAND ${FFMPEG_BIN} -nostdin -v error -y -f lavfi -i testsrc2=size=1280x720:rate=24
                    -f lavfi -i sine=frequency=440:sample_rate=48000 -t 8 -threads:v 2 -c:v libx265 -preset ultrafast
                    -x265-params pools=2:frame-threads=2:log-level=error -pix_fmt yuv420p10le -tag:v hvc1
                    -c:a aac -movflags +faststart "${trace_hevc}" VERBATIM)
            add_custom_target(qdnx_trace_hevc_clip DEPENDS "${trace_hevc}")
            add_executable(qdnx_pipeline_player native/tests/test_pipeline_player.cpp native/source/qdnx_playback.cpp
                native/source/qdnx_wili_gl.cpp native/source/qdnx_hls_io.cpp native/source/qdnx_codec_probe.cpp)
            target_compile_definitions(qdnx_pipeline_player PRIVATE ${gl_defs} QDNX_PIPELINE_DIAG=1 QDNX_HEADLESS_GL=1 QDNX_HOST_HLS_INTERPOSE=1)
            foreach(symbol avformat_open_input avcodec_receive_frame avcodec_send_packet av_hwframe_transfer_data)
                target_link_options(qdnx_pipeline_player PRIVATE "LINKER:--export-dynamic-symbol=${symbol}")
            endforeach()
            target_link_libraries(qdnx_pipeline_player PRIVATE qdnx_core PkgConfig::HLS_LIBS PkgConfig::TRACE_CODEC PkgConfig::EGL_GL ${CMAKE_DL_LIBS})
            add_dependencies(qdnx_pipeline_player qdnx_wili_gl_markers qdnx_trace_hevc_clip qdnx_wili_gl_4k_fixture)
            add_test(NAME qdnx_pipeline_real_decode_opengl_classic_and_blocked_ui COMMAND qdnx_pipeline_player "${marked}" "${trace_hevc}" "${gl_4k}")
            set_tests_properties(qdnx_pipeline_real_decode_opengl_classic_and_blocked_ui PROPERTIES TIMEOUT 75 RUN_SERIAL TRUE
                ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;MESA_SHADER_CACHE_DISABLE=true;LP_NUM_THREADS=4")
            function(add_gl_fix_harness name main)
                add_executable(${name} native/tests/${main} native/source/qdnx_playback.cpp
                    native/source/qdnx_hls_io.cpp native/source/qdnx_codec_probe.cpp)
                target_compile_definitions(${name} PRIVATE ${gl_defs} QDNX_PIPELINE_DIAG=1 QDNX_HEADLESS_GL=1 QDNX_HOST_HLS_INTERPOSE=1)
                if(name MATCHES "^qdnx_coregl_")
                    target_sources(${name} PRIVATE native/source/qdnx_wili_core.cpp)
                    target_compile_definitions(${name} PRIVATE QDNX_WILI_CORE=1)
                else()
                    target_sources(${name} PRIVATE native/source/qdnx_wili_gl.cpp)
                endif()
                if(NOT name STREQUAL "qdnx_gl_latency_old" AND NOT name MATCHES "^qdnx_coregl_")
                    target_sources(${name} PRIVATE native/source/qdnx_gl_worker.cpp)
                    target_compile_definitions(${name} PRIVATE QDNX_GL_FIX=1)
                endif()
                foreach(sym avformat_open_input avcodec_receive_frame avcodec_send_packet av_hwframe_transfer_data)
                    target_link_options(${name} PRIVATE "LINKER:--export-dynamic-symbol=${sym}")
                endforeach()
                target_link_libraries(${name} PRIVATE qdnx_core PkgConfig::HLS_LIBS PkgConfig::TRACE_CODEC PkgConfig::EGL_GL ${CMAKE_DL_LIBS})
            endfunction()
            foreach(t qdnx_gl_latency_old qdnx_gl_latency_fixed)
                add_gl_fix_harness(${t} test_gl_input_latency.cpp)
                add_dependencies(${t} qdnx_wili_gl_markers)
                target_link_options(${t} PRIVATE "LINKER:--wrap=mpv_render_context_render" "LINKER:--wrap=eglCreateContext")
            endforeach()
            set(marked60 "${fixtures}/gl-pipeline-60.mp4")
            add_custom_command(OUTPUT "${marked60}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${fixtures}"
                COMMAND ${FFMPEG_BIN} -nostdin -v error -y -f lavfi -i
                    "testsrc2=size=640x360:rate=60,drawbox=x=0:y=0:w=iw:h=ih/4:color=red:t=fill"
                    -f lavfi -i sine=frequency=440:sample_rate=48000 -t 8 -threads 2 -c:v libx264 -preset ultrafast
                    -pix_fmt yuv420p -g 60 -c:a aac -movflags +faststart "${marked60}" VERBATIM)
            add_custom_target(qdnx_gl_60_marker DEPENDS "${marked60}")
            add_dependencies(qdnx_gl_latency_old qdnx_gl_60_marker)
            add_dependencies(qdnx_gl_latency_fixed qdnx_gl_60_marker)
            add_gl_fix_harness(qdnx_gl_worker_controls test_wili_gl.cpp)
            add_gl_fix_harness(qdnx_coregl_controls test_wili_gl.cpp)
            add_dependencies(qdnx_coregl_controls qdnx_wili_gl_markers qdnx_hls_fixtures)
            add_test(NAME qdnx_coregl_original_hls_controls COMMAND qdnx_coregl_controls "${marked}" "${hls_fixtures}")
            add_gl_fix_harness(qdnx_coregl_window_controls test_wili_gl.cpp)
            target_compile_definitions(qdnx_coregl_window_controls PRIVATE QDNX_WINDOW_SWAP=1)
            add_dependencies(qdnx_coregl_window_controls qdnx_wili_gl_markers qdnx_hls_fixtures)
            add_test(NAME qdnx_coregl_window_original_hls_controls COMMAND qdnx_coregl_window_controls "${marked}" "${hls_fixtures}")
            foreach(t qdnx_gl3_cadence qdnx_coregl_cadence qdnx_coregl_window_cadence)
                add_gl_fix_harness(${t} test_wili_core_cadence.cpp)
                add_dependencies(${t} qdnx_wili_gl_markers qdnx_gl_60_marker qdnx_trace_hevc_clip qdnx_wili_gl_4k_fixture)
                add_test(NAME ${t} COMMAND ${t} "${marked}" "${marked60}" "${trace_hevc}" "${gl_4k}")
            endforeach()
            target_compile_definitions(qdnx_coregl_window_cadence PRIVATE QDNX_WINDOW_SWAP=1)
            foreach(t qdnx_coregl_cadence qdnx_coregl_window_cadence)
                foreach(sym mpv_render_context_update mpv_render_context_render mpv_render_context_report_swap mpv_wait_event)
                    target_link_options(${t} PRIVATE "LINKER:--wrap=${sym}")
                endforeach()
            endforeach()
            add_test(NAME qdnx_coregl_window_receipt_after_egl_swap COMMAND qdnx_coregl_window_cadence --receipt "${marked}")
            add_test(NAME qdnx_coregl_lifecycle_audio COMMAND qdnx_coregl_cadence --lifecycle "${marked}" "${fixtures}/music.mp3")
            add_test(NAME qdnx_coregl_window_lifecycle_audio COMMAND qdnx_coregl_window_cadence --lifecycle "${marked}" "${fixtures}/music.mp3")
            # A short sample alone cannot rule out recurrent stalls. Remux a continuous
            # timeline; there's no reopen/seek between 8-second copies and no server.
            set(long_hevc "${fixtures}/continuous-720-hevc-67s.mp4")
            add_custom_command(OUTPUT "${long_hevc}" COMMAND ${FFMPEG_BIN} -nostdin -v error -y -stream_loop 8
                -i "${trace_hevc}" -t 67 -c copy -movflags +faststart "${long_hevc}" DEPENDS "${trace_hevc}" VERBATIM)
            add_custom_target(qdnx_coregl_long_clip DEPENDS "${long_hevc}")
            add_dependencies(qdnx_coregl_long_clip qdnx_trace_hevc_clip)
            foreach(t qdnx_gl3 qdnx_coregl qdnx_coregl_window)
                add_dependencies(${t}_cadence qdnx_coregl_long_clip)
                add_test(NAME ${t}_hevc_60s COMMAND ${t}_cadence --steady "${long_hevc}")
            endforeach()
            set_tests_properties(qdnx_coregl_original_hls_controls qdnx_gl3_cadence qdnx_coregl_cadence qdnx_coregl_lifecycle_audio qdnx_gl3_hevc_60s qdnx_coregl_hevc_60s
                qdnx_coregl_window_receipt_after_egl_swap qdnx_coregl_window_cadence qdnx_coregl_window_lifecycle_audio
                qdnx_coregl_window_original_hls_controls qdnx_coregl_window_hevc_60s
                PROPERTIES TIMEOUT 150 RUN_SERIAL TRUE ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;MESA_SHADER_CACHE_DISABLE=true;LP_NUM_THREADS=4")
            add_gl_fix_harness(qdnx_gl_worker_codecs test_pipeline_player.cpp)
            add_dependencies(qdnx_gl_worker_controls qdnx_wili_gl_markers qdnx_hls_fixtures)
            add_dependencies(qdnx_gl_worker_codecs qdnx_wili_gl_markers qdnx_trace_hevc_clip qdnx_wili_gl_4k_fixture)
            add_test(NAME qdnx_gl_baseline_input_stall COMMAND qdnx_gl_latency_old "${marked}" baseline)
            add_test(NAME qdnx_gl_worker_input_stall COMMAND qdnx_gl_latency_fixed "${marked}" worker)
            add_test(NAME qdnx_gl_worker_no_sharing_fallback COMMAND qdnx_gl_latency_fixed "${marked}" fallback)
            add_test(NAME qdnx_gl_baseline_60hz_workload COMMAND qdnx_gl_latency_old "${marked60}" baseline-cost)
            add_test(NAME qdnx_gl_worker_60hz_workload COMMAND qdnx_gl_latency_fixed "${marked60}" worker-cost)
            add_test(NAME qdnx_gl_worker_original_hls_controls COMMAND qdnx_gl_worker_controls "${marked}" "${hls_fixtures}")
            add_test(NAME qdnx_gl_worker_decode_present COMMAND qdnx_gl_worker_codecs "${marked}" "${trace_hevc}" "${gl_4k}")
            set_tests_properties(qdnx_gl_baseline_input_stall qdnx_gl_worker_input_stall qdnx_gl_worker_no_sharing_fallback
                qdnx_gl_baseline_60hz_workload qdnx_gl_worker_60hz_workload
                qdnx_gl_worker_original_hls_controls qdnx_gl_worker_decode_present PROPERTIES TIMEOUT 150 RUN_SERIAL TRUE
                ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;MESA_SHADER_CACHE_DISABLE=true;LP_NUM_THREADS=4")
            add_executable(qdnx_pipeline_input native/tests/test_hls_input.cpp native/source/qdnx_input.cpp)
            target_compile_definitions(qdnx_pipeline_input PRIVATE ${gl_defs} QDNX_PIPELINE_DIAG=1)
            target_link_libraries(qdnx_pipeline_input PRIVATE qdnx_core)
            add_test(NAME qdnx_pipeline_compare_touch COMMAND qdnx_pipeline_input)
        endif()
    endif()

    function(qdnx_fixture name video audio)
        set(out "${fixtures}/${name}")
        add_custom_command(OUTPUT "${out}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${fixtures}"
            COMMAND ${FFMPEG_BIN} -v error -y -f lavfi -i testsrc2=size=176x144:rate=25
                -f lavfi -i sine=frequency=480:sample_rate=44100 -t 2 -g 12 -pix_fmt yuv420p
                -c:v ${video} -threads:v 1 -c:a ${audio} ${ARGN} "${out}"
            VERBATIM)
        set(qdnx_formats ${qdnx_formats} "${out}" PARENT_SCOPE)
    endfunction()
    qdnx_fixture(format.mov libx264 aac -preset ultrafast -movflags +faststart)
    qdnx_fixture(format.3gp h263 aac)
    qdnx_fixture(format.mkv libx265 aac -preset ultrafast -x265-params pools=none:frame-threads=1:log-level=error)
    qdnx_fixture(format.webm libvpx-vp9 libopus -deadline realtime -cpu-used 6)
    qdnx_fixture(format.ts libx264 aac -preset ultrafast)
    qdnx_fixture(format.m2ts libx264 aac -preset ultrafast -mpegts_m2ts_mode 1)
    qdnx_fixture(format.avi mpeg4 pcm_s16le)
    qdnx_fixture(format.flv flv aac)
    qdnx_fixture(format.mpg mpeg2video mp2 -f vob)
    qdnx_fixture(format.wmv wmv2 wmav2)
    qdnx_fixture(format.vob mpeg2video mp2 -f vob)
    qdnx_fixture(format.3g2 h263 aac)
    qdnx_fixture(format.fmp4 libx264 aac -preset ultrafast -movflags +frag_keyframe+empty_moov+default_base_moof -f mp4)
    qdnx_fixture(format.ogv libtheora libvorbis)
    qdnx_fixture(format.mxf mpeg2video pcm_s16le -s 720x576 -ar 48000)
    qdnx_fixture(format.rm rv20 ac3)
    qdnx_fixture(format.dv dvvideo pcm_s16le -s 720x576 -ar 48000 -ac 2)
    qdnx_fixture(format.m2v mpeg2video mp2 -an -f mpeg2video)
    qdnx_fixture(format.h264 libx264 aac -preset ultrafast -an)
    qdnx_fixture(format.hevc libx265 aac -preset ultrafast -x265-params pools=none:frame-threads=1:log-level=error -an)
    file(GENERATE OUTPUT "${fixtures}/embedded.srt" CONTENT "1\n00:00:00,100 --> 00:00:03,000\nFixture subtitle\n")
    set(tracks "${fixtures}/tracks.mkv")
    add_custom_command(OUTPUT "${tracks}"
        COMMAND ${FFMPEG_BIN} -v error -y -f lavfi -i testsrc2=size=320x240:rate=25
            -f lavfi -i sine=frequency=440 -f lavfi -i sine=frequency=640 -i "${fixtures}/embedded.srt"
            -map 0:v -map 1:a -map 2:a -map 3:s -t 5 -pix_fmt yuv420p -c:v libx264
            -threads:v 1 -preset ultrafast -c:a aac -c:s srt -metadata:s:a:0 language=jpn
            -metadata:s:a:1 language=eng -metadata:s:s:0 language=zho "${tracks}"
        DEPENDS "${fixtures}/embedded.srt" VERBATIM)
    add_custom_target(qdnx_format_fixtures DEPENDS ${qdnx_formats} "${tracks}")
    add_executable(qdnx_formats_test native/tests/test_formats.cpp native/source/qdnx_playback.cpp)
    target_link_libraries(qdnx_formats_test PRIVATE qdnx_core PkgConfig::MPV)
    add_dependencies(qdnx_formats_test qdnx_format_fixtures)
    add_test(NAME qdnx_video_container_and_codec_samples COMMAND qdnx_formats_test ${qdnx_formats} "${tracks}")
    set_tests_properties(qdnx_video_container_and_codec_samples PROPERTIES TIMEOUT 45)

    function(qdnx_music name codec)
        set(out "${fixtures}/${name}")
        add_custom_command(OUTPUT "${out}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${fixtures}"
            COMMAND ${FFMPEG_BIN} -nostdin -v error -y -f lavfi -i sine=frequency=440:sample_rate=48000 -t 4
                -c:a ${codec} -metadata "title=合成曲目" -metadata "artist=小怪测试" "${out}"
            VERBATIM)
        set(music "${music};${out}" PARENT_SCOPE)
    endfunction()
    set(music)
    qdnx_music(music.mp3 libmp3lame)
    qdnx_music(music.flac flac)
    qdnx_music(music.wav pcm_s16le)
    qdnx_music(music.aac aac)
    qdnx_music(music.m4a alac)
    qdnx_music(music.opus libopus)
    qdnx_music(music.ogg libvorbis)
    qdnx_music(music.aiff pcm_s16be)
    add_custom_command(OUTPUT ${fixtures}/oversize.mp4
        COMMAND ${CMAKE_COMMAND} -E make_directory "${fixtures}"
        COMMAND ${FFMPEG_BIN} -nostdin -v error -y -f lavfi -i testsrc2=size=3840x2160:rate=8
            -f lavfi -i sine=frequency=440 -t 1 -threads 2 -c:v libx264 -preset ultrafast
            -pix_fmt yuv420p -crf 35 -c:a aac -movflags +faststart ${fixtures}/oversize.mp4
        VERBATIM)
    add_custom_command(OUTPUT ${fixtures}/oversize-hevc-main10.mkv
        COMMAND ${CMAKE_COMMAND} -E make_directory ${fixtures}
        COMMAND ${FFMPEG_BIN} -nostdin -v error -y -filter_threads 1
            -f lavfi -i color=blue:size=3840x2160:rate=4 -frames:v 2 -c:v libx265 -threads 1
            -pix_fmt yuv420p10le -profile:v main10 -preset ultrafast
            -x265-params pools=none:frame-threads=1:log-level=error ${fixtures}/oversize-hevc-main10.mkv
        VERBATIM)
    add_custom_target(qdnx_music_fixtures DEPENDS ${music} ${fixtures}/oversize.mp4 ${fixtures}/oversize-hevc-main10.mkv)
    if(TARGET qdnx_coregl_cadence)
        add_dependencies(qdnx_coregl_cadence qdnx_music_fixtures)
    endif()
    if(TARGET qdnx_coregl_window_cadence)
        add_dependencies(qdnx_coregl_window_cadence qdnx_music_fixtures)
    endif()
    add_executable(qdnx_music_test native/tests/test_music.cpp native/source/qdnx_playback.cpp)
    target_link_libraries(qdnx_music_test PRIVATE qdnx_core PkgConfig::MPV)
    add_dependencies(qdnx_music_test qdnx_music_fixtures)
    add_test(NAME qdnx_audio_only_and_playback_diagnosis COMMAND qdnx_music_test
        ${music} ${fixtures}/music.m4a ${fixtures}/oversize.mp4 ${fixtures}/oversize-hevc-main10.mkv)
    set_tests_properties(qdnx_audio_only_and_playback_diagnosis PROPERTIES TIMEOUT 60)

    add_custom_command(OUTPUT ${fixtures}/compare-head.mp4 ${fixtures}/compare-tail.mp4
        COMMAND ${CMAKE_COMMAND} -E make_directory ${fixtures}
        COMMAND ${FFMPEG_BIN} -v error -y -f lavfi -i testsrc2=size=1280x720:rate=30
            -f lavfi -i sine=frequency=660:sample_rate=48000 -t 22
            -c:v libx264 -threads 2 -g 90 -preset ultrafast -pix_fmt yuv420p -b:v 3800k -maxrate 4000k
            -bufsize 4000k -c:a aac -b:a 128k -movflags +faststart ${fixtures}/compare-head.mp4
        COMMAND ${FFMPEG_BIN} -v error -y -i ${fixtures}/compare-head.mp4 -map 0 -c copy ${fixtures}/compare-tail.mp4
        VERBATIM)
    add_custom_target(qdnx_compare_fixtures DEPENDS ${fixtures}/compare-head.mp4 ${fixtures}/compare-tail.mp4)
    add_executable(qdnx_playback_compare native/tests/playback_compare.cpp native/source/qdnx_playback.cpp)
    target_link_libraries(qdnx_playback_compare PRIVATE qdnx_core PkgConfig::MPV)
    add_dependencies(qdnx_playback_compare qdnx_compare_fixtures)
endif()
