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

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent)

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

add_library(vcs_core STATIC
    src/media/ffmpeg_runtime.cpp
    src/media/media_probe.cpp
    src/media/hdr_metadata.cpp
    src/media/decode_planner.cpp
    src/media/hdr_tonemapper.cpp
    src/media/decoder_session.cpp
    src/render/d3d11_context.cpp
    src/render/d3d11_compositor.cpp
    src/render/unified_grid_view.cpp
    src/render/hardware_frame_converter.cpp
    src/sync/master_clock.cpp
    src/sync/pts_mapper.cpp
    src/compare/roi_mapper.cpp
    src/compare/compare_engine.cpp
    src/export/video_exporter.cpp
)

target_include_directories(vcs_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(vcs_core
    PUBLIC
        Qt6::Widgets
        vcs_ffmpeg
        d3d11
        dxgi
        dxguid
        d3dcompiler
)

target_compile_definitions(vcs_core PUBLIC
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

qt_add_executable(VideoCompareStudio
    MANUAL_FINALIZATION
    src/main.cpp
    src/app/main_window.cpp
    src/ui/media_panel.cpp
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

    # Manual media test: fixtures and a D3D11VA adapter are not required by CTest.
    add_executable(test_native_roi tests/test_native_roi.cpp)
    target_link_libraries(test_native_roi PRIVATE vcs_core)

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

    add_executable(test_hdr_metadata tests/test_hdr_metadata.cpp)
    target_link_libraries(test_hdr_metadata PRIVATE vcs_core)
    add_test(NAME hdr_metadata COMMAND test_hdr_metadata)

    add_executable(test_compare_engine tests/test_compare_engine.cpp)
    target_link_libraries(test_compare_engine PRIVATE vcs_core)
    add_test(NAME compare_engine COMMAND test_compare_engine)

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
endif()
