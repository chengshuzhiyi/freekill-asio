# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.18)

project(freekill-asio VERSION 0.1.24)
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

option(FK_TITLE_TESTS "Build isolated title predicate/store tests" OFF)
set(FK_TITLE_PACKAGE_DIR "" CACHE PATH "player_titles directory for predicate tests")
if(FK_TITLE_TESTS)
  if(NOT EXISTS "${FK_TITLE_PACKAGE_DIR}/server/conditions.lua")
    message(FATAL_ERROR "Set FK_TITLE_PACKAGE_DIR to a player_titles package with server/conditions.lua")
  endif()
  enable_testing()
  find_package(Threads REQUIRED)
  add_executable(title_predicate_test
    src/server/user/title_predicate_test.cpp
    src/server/user/title_predicate.cpp
    src/server/user/title_rewards.cpp
    src/server/user/title_store.cpp)
  target_include_directories(title_predicate_test PRIVATE src ${LUA_INCLUDE_DIR})
  target_compile_options(title_predicate_test PRIVATE -UNDEBUG)
  target_link_libraries(title_predicate_test PRIVATE
    SQLite::SQLite3 nlohmann_json::nlohmann_json ${LUA_LIBRARIES} Threads::Threads)
  add_test(NAME title_predicates COMMAND title_predicate_test
    "${CMAKE_CURRENT_BINARY_DIR}/title-predicate-fixture"
    "${FK_TITLE_PACKAGE_DIR}/server/conditions.lua")
  add_executable(title_packages_test
    src/server/user/title_packages_test.cpp
    src/server/user/title_packages.cpp
    src/server/user/title_predicate.cpp
    src/server/user/title_rewards.cpp
    src/server/user/title_store.cpp
    src/server/admin/title_command.cpp)
  target_include_directories(title_packages_test PRIVATE src ${LUA_INCLUDE_DIR})
  target_compile_options(title_packages_test PRIVATE -UNDEBUG)
  target_link_libraries(title_packages_test PRIVATE
    SQLite::SQLite3 nlohmann_json::nlohmann_json ${LUA_LIBRARIES} Threads::Threads)
  add_test(NAME title_packages COMMAND title_packages_test
    "${CMAKE_CURRENT_BINARY_DIR}/title-packages-fixture" "${FK_TITLE_PACKAGE_DIR}")

endif()

install(TARGETS freekill-asio DESTINATION bin)
install(FILES
  ${PROJECT_SOURCE_DIR}/packages/init.sql
  DESTINATION share/freekill-asio/packages
)
install(FILES
  ${PROJECT_SOURCE_DIR}/server/init.sql
  DESTINATION share/freekill-asio/server
)
