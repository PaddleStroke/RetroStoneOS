# The frame ihslib is built in (../ihslib.mk copies this folder into its
# source): as a part of another project it leaves out its tests, samples and
# code generator. Its generated message code needs protobuf-c's run-time part:
# one file, in protobuf-c/ (version 1.5.2, unchanged, BSD-2-Clause), linked in.
cmake_minimum_required(VERSION 3.13)
project(rsos-ihslib C)

add_library(protobuf-c STATIC protobuf-c/protobuf-c.c)
set_target_properties(protobuf-c PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(protobuf-c PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set(PROTOBUF_C_FOUND ON)
set(PROTOBUF_C_INCLUDEDIR ${CMAKE_CURRENT_SOURCE_DIR})
set(PROTOBUF_C_LIBRARIES protobuf-c)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/.. ihslib)
