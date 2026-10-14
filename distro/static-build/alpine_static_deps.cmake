# SPDX-License-Identifier: GPL-3.0-or-later

# Load after find_package(), outside the repeatedly evaluated toolchain file.
include_guard(GLOBAL)

find_package(fmt REQUIRED)
find_library(FK_READLINE_LIBRARY NAMES readline REQUIRED)
find_library(FK_NCURSES_LIBRARY NAMES ncursesw REQUIRED)
find_library(FK_GIT2_LIBRARY NAMES git2 HINTS /usr/local/lib REQUIRED)

add_library(readline STATIC IMPORTED)
set_target_properties(readline PROPERTIES
  IMPORTED_LOCATION "${FK_READLINE_LIBRARY}"
  INTERFACE_LINK_LIBRARIES "${FK_NCURSES_LIBRARY}"
)

add_library(git2 STATIC IMPORTED)
set_target_properties(git2 PROPERTIES
  IMPORTED_LOCATION "${FK_GIT2_LIBRARY}"
  INTERFACE_LINK_LIBRARIES "ZLIB::ZLIB;OpenSSL::SSL;OpenSSL::Crypto"
)

# Preserve spdlog's header usage requirements without linking shared spdlog/fmt.
get_target_property(FK_SPDLOG_DEPENDENCIES spdlog::spdlog_header_only INTERFACE_LINK_LIBRARIES)
if(FK_SPDLOG_DEPENDENCIES)
  list(TRANSFORM FK_SPDLOG_DEPENDENCIES REPLACE "^fmt::fmt$" "fmt::fmt-header-only")
  set_property(TARGET spdlog::spdlog_header_only PROPERTY
    INTERFACE_LINK_LIBRARIES "${FK_SPDLOG_DEPENDENCIES}")
endif()
