# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.18)

project(freekill-asio VERSION 0.1.23)
add_definitions(-DFK_VERSION=\"${CMAKE_PROJECT_VERSION}\")

if (DEFINED RPC_DEBUG)
  add_definitions(-DRPC_DEBUG)
endif()
add_definitions(-DFK_SERVER_ONLY)

add_compile_options(-Wall)
if (${CMAKE_BUILD_TYPE}0 STREQUAL "Debug0")
  # 多么残酷的调试
  add_compile_options(-fsanitize=address -fsanitize=leak -fsanitize=undefined)
  add_link_options(-fsanitize=address -fsanitize=leak -fsanitize=undefined)
endif ()

set(CMAKE_COLOR_DIAGNOSTICS ON)

if(FK_STATIC_BUILD)
  # Set this after project(): platform initialization may reset library suffixes.
  set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  set(OPENSSL_USE_STATIC_LIBS TRUE)
  set(ZLIB_USE_STATIC_LIBS TRUE)
endif()

find_package(OpenSSL REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(spdlog REQUIRED)
find_package(nlohmann_json REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Lua 5.4 REQUIRED)
find_package(Threads REQUIRED)
if(LUA_VERSION_STRING VERSION_GREATER_EQUAL "5.5")
  message(FATAL_ERROR "Title predicates require Lua 5.4")
endif()
find_package(PkgConfig)
pkg_search_module(libgit2 REQUIRED libgit2)

if(FK_STATIC_BUILD)
  include(distro/static-build/alpine_static_deps.cmake)
endif()

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED True)

include_directories(src)

add_executable(freekill-asio)

if(FK_STATIC_BUILD)
  target_compile_definitions(freekill-asio PRIVATE FK_EMBEDDED)
endif()

add_subdirectory(src)

install(TARGETS freekill-asio DESTINATION bin)
install(FILES
  ${PROJECT_SOURCE_DIR}/packages/init.sql
  DESTINATION share/freekill-asio/packages
)
install(FILES
  ${PROJECT_SOURCE_DIR}/server/init.sql
  DESTINATION share/freekill-asio/server
)
