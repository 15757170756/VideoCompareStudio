cmake_minimum_required(VERSION 3.24)

project(VideoCompareStudio
    VERSION 0.3.1
    DESCRIPTION "A Windows desktop application for synchronized multi-video comparison"
    LANGUAGES CXX
)

enable_language(RC)

if(NOT WIN32)
    message(FATAL_ERROR "VideoCompare Studio currently targets Windows only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

set(FFMPEG_ROOT "" CACHE PATH "FFmpeg development package root (contains include/, lib/, bin/)")

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent LinguistTools)

set(_ffmpeg_hints)
if(FFMPEG_ROOT)
    list(APPEND _ffmpeg_hints "${FFMPEG_ROOT}")
endif()
if(DEFINED ENV{FFMPEG_ROOT})
    list(APPEND _ffmpeg_hints "$ENV{FFMPEG_ROOT}")
endif()

find_path(FFMPEG_INCLUDE_DIR
    NAMES libavformat/avformat.h
    HINTS ${_ffmpeg_hints}
    PATH_SUFFIXES include
    REQUIRED
)

set(FFMPEG_LIBRARIES)
foreach(component avformat avcodec avutil swscale swresample avfilter)
    string(TOUPPER "${component}" component_upper)
    set(_component_library_names ${component})
    foreach(version_suffix 62 61 60 59 58 9 8 7 6 5 4)
        list(APPEND _component_library_names "${component}-${version_suffix}")
    endforeach()
    find_library(FFMPEG_${component_upper}_LIBRARY
        NAMES ${_component_library_names}
        HINTS ${_ffmpeg_hints}
        PATH_SUFFIXES lib
        REQUIRED
    )
    list(APPEND FFMPEG_LIBRARIES "${FFMPEG_${component_upper}_LIBRARY}")
endforeach()

add_library(vcs_ffmpeg INTERFACE)
target_include_directories(vcs_ffmpeg INTERFACE "${FFMPEG_INCLUDE_DIR}")
target_link_libraries(vcs_ffmpeg INTERFACE ${FFMPEG_LIBRARIES})

# Optional native-D3D11 libplacebo preview. The Release build enables it; a
# normal build without VCS_PLACEBO_BUILD_DIR keeps the FFmpeg-filter fallback.
# libplacebo is pinned as a submodule at 3rdparty/libplacebo.
set(VCS_PLACEBO_SOURCE_DIR "" CACHE PATH "libplacebo source tree for D3D11 preview (default: pinned 3rdparty/libplacebo)")
set(VCS_PLACEBO_BUILD_DIR "" CACHE PATH "Clang/Meson D3D11 libplacebo build tree")
set(VCS_PLACEBO_RUNTIME_DIR "" CACHE PATH "Directory containing libplacebo, shaderc and SPIRV-Cross DLLs")
set(VCS_PLACEBO_TEST_CLIPS "" CACHE STRING "Semicolon-separated HLG/PQ files for interop CTest")
if(NOT VCS_PLACEBO_SOURCE_DIR
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/libplacebo/src/include/libplacebo/d3d11.h")
    set(VCS_PLACEBO_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/libplacebo")
endif()
if(VCS_PLACEBO_BUILD_DIR)
    enable_language(C)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "Use a separate Ninja build with clang.exe and clang++.exe for the libplacebo probe")
    endif()
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "Set CMAKE_C_COMPILER to clang.exe for the libplacebo probe")
    endif()
    if(NOT EXISTS "${VCS_PLACEBO_SOURCE_DIR}/src/include/libplacebo/d3d11.h"
       OR NOT EXISTS "${VCS_PLACEBO_BUILD_DIR}/src/include/libplacebo/config.h")
        message(FATAL_ERROR "Set VCS_PLACEBO_SOURCE_DIR and VCS_PLACEBO_BUILD_DIR to the source and built libplacebo trees")
    endif()
    find_library(VCS_PLACEBO_LIBRARY NAMES libplacebo placebo
        PATHS "${VCS_PLACEBO_BUILD_DIR}/src" NO_DEFAULT_PATH REQUIRED)
    add_library(vcs_placebo_d3d11 STATIC
        src/render/placebo_d3d11_input.c
        src/hdr/pipeline/hdr10plus_metadata.c
        src/hdr/pipeline/cuva_metadata.c)
    set_target_properties(vcs_placebo_d3d11 PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON AUTOMOC OFF)
    target_include_directories(vcs_placebo_d3d11 PUBLIC src PRIVATE
        "${VCS_PLACEBO_SOURCE_DIR}/src/include" "${VCS_PLACEBO_BUILD_DIR}/src/include")
    target_link_libraries(vcs_placebo_d3d11 PRIVATE vcs_ffmpeg "${VCS_PLACEBO_LIBRARY}")
    add_executable(probe_placebo_d3d11 tests/probe_placebo_d3d11.c)
    set_target_properties(probe_placebo_d3d11 PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON AUTOMOC OFF)
    target_link_libraries(probe_placebo_d3d11 PRIVATE vcs_placebo_d3d11 vcs_ffmpeg)
endif()

add_library(vcs_core STATIC
    src/media/ffmpeg_runtime.cpp
    src/media/media_probe.cpp
    src/hdr/metadata/ffmpeg_metadata_extractor.cpp
    src/hdr/pipeline/hdr_processing_policy.cpp
    src/media/decode_planner.cpp
    src/media/hdr_tonemapper.cpp
    src/media/decoder_session.cpp
    src/media/source_pixel.cpp
    src/render/d3d11_context.cpp
    src/render/playback_profile.cpp
    src/render/playback_queries.cpp
    src/render/d3d11_compositor.cpp
    src/render/unified_grid_view.cpp
    src/render/hardware_frame_converter.cpp
    src/sync/master_clock.cpp
    src/sync/pts_mapper.cpp
    src/compare/roi_mapper.cpp
    src/compare/compare_engine.cpp
    src/compare/scene_catalog.cpp
    src/export/video_exporter.cpp
)

target_include_directories(vcs_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(vcs_core
    PRIVATE Qt6::Concurrent
    PUBLIC
        Qt6::Widgets
        vcs_ffmpeg
        d3d11
        dxgi
        dxguid
        d3dcompiler
)

if(TARGET vcs_placebo_d3d11)
    target_link_libraries(vcs_core PRIVATE vcs_placebo_d3d11)
    target_compile_definitions(vcs_core PRIVATE VCS_HAVE_NATIVE_PLACEBO_D3D11=1)
endif()

target_compile_definitions(vcs_core PUBLIC
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

qt_add_executable(VideoCompareStudio WIN32
    MANUAL_FINALIZATION
    src/main.cpp
    src/app/main_window.cpp
    src/ui/media_panel.cpp
    src/ui/scene_browser.cpp
    src/ui/scene_browser.h
    src/ui/video_grid.cpp
    src/ui/video_tile.cpp
    src/ui/timeline_widget.cpp
    src/ui/inspector_panel.cpp
    src/render/d3d11_video_widget.cpp
    src/render/d3d11_video_widget.h
    resources/app_icon.rc
)

qt_add_resources(VideoCompareStudio "app_icon_resource"
    PREFIX "/"
    FILES resources/app_icon.png
)
qt_add_translations(VideoCompareStudio TS_FILES translations/vcs_zh_CN.ts RESOURCE_PREFIX "/i18n")

target_include_directories(VideoCompareStudio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(VideoCompareStudio PRIVATE vcs_core Qt6::Widgets Qt6::Concurrent)

if(MSVC)
    target_compile_options(vcs_core PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
    target_compile_options(VideoCompareStudio PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
endif()

qt_finalize_executable(VideoCompareStudio)

# Copy FFmpeg runtime DLLs beside the executable for a portable build.
if(FFMPEG_ROOT AND EXISTS "${FFMPEG_ROOT}/bin")
    file(GLOB FFMPEG_RUNTIME_DLLS "${FFMPEG_ROOT}/bin/*.dll")
    foreach(dll IN LISTS FFMPEG_RUNTIME_DLLS)
        add_custom_command(TARGET VideoCompareStudio POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${dll}"
                "$<TARGET_FILE_DIR:VideoCompareStudio>"
            VERBATIM
        )
    endforeach()
endif()

include(CTest)
if(BUILD_TESTING)
    if(TARGET probe_placebo_d3d11)
        set(VCS_PLACEBO_AUTHORED_CURVE_CLIP "" CACHE FILEPATH "Optional HDR10+ fixture with an authored curve in its first frame")
        set(_interop_index 0)
        set(_interop_tests)
        foreach(clip IN LISTS VCS_PLACEBO_TEST_CLIPS)
            if(NOT IS_ABSOLUTE "${clip}" OR NOT EXISTS "${clip}")
                message(FATAL_ERROR "Interop fixture must be an existing absolute path: ${clip}")
            endif()
            math(EXPR _interop_index "${_interop_index} + 1")
            set(_interop_test "placebo_d3d11_${_interop_index}")
            add_test(NAME "${_interop_test}" COMMAND probe_placebo_d3d11 "${clip}")
            list(APPEND _interop_tests "${_interop_test}")
        endforeach()
        if(VCS_PLACEBO_AUTHORED_CURVE_CLIP)
            if(NOT IS_ABSOLUTE "${VCS_PLACEBO_AUTHORED_CURVE_CLIP}" OR NOT EXISTS "${VCS_PLACEBO_AUTHORED_CURVE_CLIP}")
                message(FATAL_ERROR "Authored HDR10+ fixture must be an existing absolute path")
            endif()
            add_test(NAME placebo_d3d11_hdr10plus_curve COMMAND probe_placebo_d3d11
                "${VCS_PLACEBO_AUTHORED_CURVE_CLIP}" 1 --require-authored-curve)
            list(APPEND _interop_tests placebo_d3d11_hdr10plus_curve)
        endif()
        set(VCS_PLACEBO_VIVID_CLIP "" CACHE FILEPATH "Optional HDR Vivid fixture with scene statistics in its first frame")
        if(VCS_PLACEBO_VIVID_CLIP)
            if(NOT IS_ABSOLUTE "${VCS_PLACEBO_VIVID_CLIP}" OR NOT EXISTS "${VCS_PLACEBO_VIVID_CLIP}")
                message(FATAL_ERROR "HDR Vivid fixture must be an existing absolute path")
            endif()
            add_test(NAME placebo_d3d11_vivid_statistics COMMAND probe_placebo_d3d11
                "${VCS_PLACEBO_VIVID_CLIP}" 1 --require-vivid-statistics)
            list(APPEND _interop_tests placebo_d3d11_vivid_statistics)
        endif()
        set(VCS_PLACEBO_DOVI_CLIP "" CACHE FILEPATH "Optional Dolby Vision fixture for native D3D11 RPU verification")
        if(VCS_PLACEBO_DOVI_CLIP)
            if(NOT IS_ABSOLUTE "${VCS_PLACEBO_DOVI_CLIP}" OR NOT EXISTS "${VCS_PLACEBO_DOVI_CLIP}")
                message(FATAL_ERROR "Dolby Vision fixture must be an existing absolute path")
            endif()
            add_test(NAME placebo_d3d11_dovi_rpu COMMAND probe_placebo_d3d11
                "${VCS_PLACEBO_DOVI_CLIP}" 240 --require-rpu)
            list(APPEND _interop_tests placebo_d3d11_dovi_rpu)
        endif()
        foreach(_interop_test IN LISTS _interop_tests)
            set_property(TEST "${_interop_test}" PROPERTY ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:${VCS_PLACEBO_BUILD_DIR}/src"
                "PATH=path_list_prepend:${VCS_PLACEBO_RUNTIME_DIR}"
                "PATH=path_list_prepend:${FFMPEG_ROOT}/bin")
            set_tests_properties("${_interop_test}" PROPERTIES TIMEOUT 30 LABELS "d3d11;interop")
        endforeach()
    endif()
    add_executable(test_master_clock
        tests/test_master_clock.cpp
        src/sync/master_clock.cpp
    )
    target_include_directories(test_master_clock PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME master_clock COMMAND test_master_clock)

    add_executable(test_roi_mapper
        tests/test_roi_mapper.cpp
        src/compare/roi_mapper.cpp
    )
    target_include_directories(test_roi_mapper PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME roi_mapper COMMAND test_roi_mapper)

    add_executable(test_source_pixel tests/test_source_pixel.cpp)
    target_link_libraries(test_source_pixel PRIVATE vcs_core)
    add_test(NAME source_pixel COMMAND test_source_pixel)

    add_executable(test_pts_mapper
        tests/test_pts_mapper.cpp
        src/sync/pts_mapper.cpp
    )
    target_include_directories(test_pts_mapper PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(test_pts_mapper PRIVATE vcs_ffmpeg Qt6::Core)
    add_test(NAME pts_mapper COMMAND test_pts_mapper)

    add_executable(test_decode_planner tests/test_decode_planner.cpp)
    target_link_libraries(test_decode_planner PRIVATE vcs_core)
    add_test(NAME decode_planner COMMAND test_decode_planner)

    add_executable(test_display_frame_index tests/test_display_frame_index.cpp)
    target_link_libraries(test_display_frame_index PRIVATE vcs_core)
    add_test(NAME display_frame_index COMMAND test_display_frame_index)

    # Optional real-media regression tests.
    add_executable(test_native_roi tests/test_native_roi.cpp)
    target_link_libraries(test_native_roi PRIVATE vcs_core)
    set(VCS_SOFTWARE_ROI_CLIP "" CACHE FILEPATH "Optional source-size software playback fixture")
    if(VCS_SOFTWARE_ROI_CLIP)
        add_test(NAME software_roi COMMAND test_native_roi "${VCS_SOFTWARE_ROI_CLIP}")
        set_tests_properties(software_roi PROPERTIES TIMEOUT 90 LABELS "media")
    endif()
    if(TARGET probe_placebo_d3d11 AND VCS_PLACEBO_VIVID_CLIP)
        add_test(NAME native_vivid_viewport COMMAND test_native_roi
            --vivid-viewport "${VCS_PLACEBO_VIVID_CLIP}")
        set_tests_properties(native_vivid_viewport PROPERTIES
            ENVIRONMENT "VCS_NATIVE_PLACEBO_D3D11=1;VCS_CUVA_SCENE_STATISTICS=1"
            TIMEOUT 60 LABELS "d3d11;interop")
        set_property(TEST native_vivid_viewport PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            "PATH=path_list_prepend:${VCS_PLACEBO_BUILD_DIR}/src"
            "PATH=path_list_prepend:${VCS_PLACEBO_RUNTIME_DIR}"
            "PATH=path_list_prepend:${FFMPEG_ROOT}/bin")
    endif()
    if(TARGET probe_placebo_d3d11 AND VCS_PLACEBO_DOVI_CLIP)
        foreach(_case IN ITEMS native_dovi_roi_seek native_dovi_roi_decoder_surface_copy)
            add_test(NAME "${_case}" COMMAND test_native_roi
                --native-hdr-roi "${VCS_PLACEBO_DOVI_CLIP}")
            set_tests_properties("${_case}" PROPERTIES
                ENVIRONMENT "VCS_NATIVE_PLACEBO_D3D11=1"
                TIMEOUT 60 LABELS "d3d11;interop")
            set_property(TEST "${_case}" PROPERTY ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
                "PATH=path_list_prepend:${VCS_PLACEBO_BUILD_DIR}/src"
                "PATH=path_list_prepend:${VCS_PLACEBO_RUNTIME_DIR}"
                "PATH=path_list_prepend:${FFMPEG_ROOT}/bin")
        endforeach()
        set_property(TEST native_dovi_roi_decoder_surface_copy APPEND PROPERTY
            ENVIRONMENT "VCS_D3D11_SHADER_SURFACES=0")
    endif()
    set(VCS_PLACEBO_PQ422_CLIP "" CACHE FILEPATH
        "Optional 10-bit 4:2:2 HEVC PQ clip for native upload verification")
    if(TARGET probe_placebo_d3d11 AND VCS_PLACEBO_PQ422_CLIP)
        if(NOT IS_ABSOLUTE "${VCS_PLACEBO_PQ422_CLIP}" OR NOT EXISTS "${VCS_PLACEBO_PQ422_CLIP}")
            message(FATAL_ERROR "The 4:2:2 PQ fixture must be an existing absolute path")
        endif()
        add_test(NAME native_pq422_upload COMMAND test_native_roi
            --pq422-upload "${VCS_PLACEBO_PQ422_CLIP}")
        set_tests_properties(native_pq422_upload PROPERTIES
            ENVIRONMENT "VCS_NATIVE_PLACEBO_D3D11=1"
            TIMEOUT 120 LABELS "d3d11;interop;hdr")
        set_property(TEST native_pq422_upload PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            "PATH=path_list_prepend:${VCS_PLACEBO_BUILD_DIR}/src"
            "PATH=path_list_prepend:${VCS_PLACEBO_RUNTIME_DIR}"
            "PATH=path_list_prepend:${FFMPEG_ROOT}/bin")
    endif()

    add_executable(test_hdr10_present
        tests/test_hdr10_present.cpp
        src/render/d3d11_video_widget.cpp
    )
    target_include_directories(test_hdr10_present PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(test_hdr10_present PRIVATE vcs_core Qt6::Widgets)
    add_test(NAME hdr10_present COMMAND test_hdr10_present)

    add_executable(test_d3d11_compositor tests/test_d3d11_compositor.cpp)
    target_link_libraries(test_d3d11_compositor PRIVATE vcs_core)
    add_test(NAME d3d11_compositor COMMAND test_d3d11_compositor)

    add_executable(test_gpu_wipe_widget
        tests/test_gpu_wipe_widget.cpp
        src/render/d3d11_video_widget.cpp
    )
    target_include_directories(test_gpu_wipe_widget PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(test_gpu_wipe_widget PRIVATE vcs_core Qt6::Widgets)
    add_test(NAME gpu_wipe_widget COMMAND test_gpu_wipe_widget)

    add_executable(test_unified_grid_widget tests/test_unified_grid_widget.cpp)
    target_link_libraries(test_unified_grid_widget PRIVATE vcs_core)
    add_test(NAME unified_grid_widget COMMAND test_unified_grid_widget)

    add_executable(test_hardware_converter tests/test_hardware_converter.cpp)
    target_link_libraries(test_hardware_converter PRIVATE vcs_core)
    add_test(NAME hardware_converter COMMAND test_hardware_converter)

    add_executable(test_composition_view
        tests/test_composition_view.cpp
        src/render/d3d11_video_widget.cpp)
    target_include_directories(test_composition_view PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(test_composition_view PRIVATE vcs_core Qt6::Widgets)
    add_test(NAME composition_view COMMAND test_composition_view)

    add_executable(test_hdr_metadata tests/hdr/test_hdr_metadata.cpp)
    target_link_libraries(test_hdr_metadata PRIVATE vcs_core)
    add_test(NAME hdr_metadata COMMAND test_hdr_metadata)
    if(TARGET vcs_placebo_d3d11)
        add_executable(test_hdr_frame_delivery tests/hdr/test_hdr_frame_delivery.cpp)
        target_link_libraries(test_hdr_frame_delivery PRIVATE vcs_core)
        set(VCS_HDR10PLUS_METADATA_CLIP "" CACHE FILEPATH "Single-frame HDR10+ metadata fixture")
        set(VCS_HDR10PLUS_DELIVERY_CLIP "" CACHE FILEPATH "HDR10+ fixture with a scene metadata change on frame four")
        function(vcs_hdr_delivery_test name clip format mode)
            if(NOT clip)
                return()
            endif()
            add_test(NAME "${name}" COMMAND test_hdr_frame_delivery "${clip}" "${format}" "${mode}")
            set_tests_properties("${name}" PROPERTIES TIMEOUT 60 LABELS "d3d11;hdr"
                ENVIRONMENT "VCS_NATIVE_PLACEBO_D3D11=1;VCS_CUVA_SCENE_STATISTICS=1;VCS_HDR10PLUS_AUTHORED_CURVE=0;VCS_HDR_FIXED_SDR=0")
            set_property(TEST "${name}" PROPERTY ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
                "PATH=path_list_prepend:${VCS_PLACEBO_BUILD_DIR}/src"
                "PATH=path_list_prepend:${VCS_PLACEBO_RUNTIME_DIR}"
                "PATH=path_list_prepend:${FFMPEG_ROOT}/bin")
        endfunction()
        vcs_hdr_delivery_test(hdr_dovi_delivery "${VCS_PLACEBO_DOVI_CLIP}" dovi native)
        vcs_hdr_delivery_test(hdr_dovi_pq_delivery "${VCS_PLACEBO_DOVI_CLIP}" dovi filter)
        vcs_hdr_delivery_test(hdr_cuva_delivery "${VCS_PLACEBO_VIVID_CLIP}" cuva native)
        vcs_hdr_delivery_test(hdr10plus_metadata_fixture "${VCS_HDR10PLUS_METADATA_CLIP}" hdr10plus single)
        vcs_hdr_delivery_test(hdr10plus_delivery "${VCS_HDR10PLUS_DELIVERY_CLIP}" hdr10plus native)
        function(vcs_hdr_fixed_sdr_test name clip format)
            if(clip)
                vcs_hdr_delivery_test("${name}" "${clip}" "${format}" native)
                set_property(TEST "${name}" APPEND PROPERTY ENVIRONMENT "VCS_HDR_FIXED_SDR=1")
            endif()
        endfunction()
        vcs_hdr_fixed_sdr_test(hdr_fixed_sdr_delivery "${VCS_PLACEBO_DOVI_CLIP}" dovi)
        vcs_hdr_fixed_sdr_test(hdr_fixed_sdr_cuva "${VCS_PLACEBO_VIVID_CLIP}" cuva)
        vcs_hdr_fixed_sdr_test(hdr_fixed_sdr_hdr10plus "${VCS_HDR10PLUS_DELIVERY_CLIP}" hdr10plus)
    endif()

    add_executable(test_grid_handoff tests/test_grid_handoff.cpp)
    target_include_directories(test_grid_handoff PRIVATE src)
    add_test(NAME grid_handoff COMMAND test_grid_handoff)
    set_tests_properties(grid_handoff PROPERTIES TIMEOUT 15)

    add_executable(test_playback_profile tests/test_playback_profile.cpp)
    target_link_libraries(test_playback_profile PRIVATE vcs_core)
    add_test(NAME playback_profile COMMAND test_playback_profile)

    add_executable(test_compare_engine tests/test_compare_engine.cpp)
    target_link_libraries(test_compare_engine PRIVATE vcs_core)
    add_test(NAME compare_engine COMMAND test_compare_engine)

    add_executable(test_scene_catalog tests/test_scene_catalog.cpp src/compare/scene_catalog.cpp)
    target_include_directories(test_scene_catalog PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME scene_catalog COMMAND test_scene_catalog)

    add_executable(test_scene_browser tests/test_scene_browser.cpp
        src/ui/media_panel.cpp src/ui/media_panel.h
        src/ui/scene_browser.cpp src/ui/scene_browser.h src/compare/scene_catalog.cpp)
    target_include_directories(test_scene_browser PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(test_scene_browser PRIVATE Qt6::Widgets)
    if(MSVC)
        target_compile_options(test_scene_browser PRIVATE /utf-8)
    endif()
    add_test(NAME scene_browser COMMAND test_scene_browser)
    set_tests_properties(scene_browser PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(test_view_transform tests/test_view_transform.cpp)
    target_include_directories(test_view_transform PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME view_transform COMMAND test_view_transform)

    add_executable(test_video_tile_drop
        tests/test_video_tile_drop.cpp
        src/ui/video_tile.cpp
        src/render/d3d11_video_widget.cpp
    )
    target_include_directories(test_video_tile_drop PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(test_video_tile_drop PRIVATE vcs_core Qt6::Widgets)
    add_test(NAME video_tile_drop COMMAND test_video_tile_drop)

    add_executable(test_frame_step_button tests/test_frame_step_button.cpp)
    target_include_directories(test_frame_step_button PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(test_frame_step_button PRIVATE Qt6::Widgets)
    add_test(NAME frame_step_button COMMAND test_frame_step_button)

    # These test bodies use assert, including expressions with side effects.
    # Keep assertions active for these targets in Release as well as Debug.
    foreach(_target IN ITEMS test_master_clock test_roi_mapper test_pts_mapper
            test_decode_planner test_compare_engine test_view_transform test_video_tile_drop test_playback_profile)
        if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            target_compile_options(${_target} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${_target} PRIVATE -UNDEBUG)
        endif()
    endforeach()
    set_tests_properties(hdr10_present d3d11_compositor gpu_wipe_widget
        unified_grid_widget hardware_converter composition_view PROPERTIES
        SKIP_REGULAR_EXPRESSION "^SKIP:" SKIP_RETURN_CODE 77)
    # Golden-image checks read the swap-chain back buffer right after repaint.
    # Pin the two-buffer layout they were written against; the production
    # three-buffer RTX pacing is validated by the 4K60 playback gate instead.
    set_property(TEST unified_grid_widget APPEND PROPERTY ENVIRONMENT "VCS_GRID_BUFFERS=2")
endif()
