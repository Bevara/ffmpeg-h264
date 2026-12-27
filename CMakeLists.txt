cmake_minimum_required(VERSION 3.7)
project(Filters)

include(filters.cmake)

add_definitions(-fpic)

SET(FF_SRC_H264
        ${CMAKE_CURRENT_SOURCE_DIR}/dec_ffh264.c
        ${CMAKE_CURRENT_SOURCE_DIR}/yuv_reduce.c
        ${CMAKE_CURRENT_SOURCE_DIR}/h264_stubs.c
)

SET(FF_LIB_H264
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libavcodec.a
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libavutil.a
)

SET(FF_INCLUDE_H264
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# these define functions of the C library: the compiler must not turn them into calls to themselves
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/h264_stubs.c PROPERTIES COMPILE_FLAGS "-fno-builtin")

add_filter(ffmpeg-h264
        "${FF_SRC_H264}"
        "${FF_LIB_H264}"
        []
        GPAC_HAS_FFMPEG
        "${FF_INCLUDE_H264}"
        ""
        "1")
