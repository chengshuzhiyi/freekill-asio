# SPDX-License-Identifier: GPL-3.0-or-later

set(freekill_SRCS
  "main.cpp"

  "core/util.cpp"
  "core/c-wrapper.cpp"
  "core/packman.cpp"
  "core/player.cpp"

  "network/server_socket.cpp"
  "network/client_socket.cpp"
  "network/router.cpp"
  "network/http_listener.cpp"

  "server/server.cpp"

  "server/user/auth.cpp"
  "server/user/account_ban.cpp"
  "server/user/serverplayer.cpp"
  "server/user/user_manager.cpp"
  "server/user/title_store.cpp"
  "server/user/title_rewards.cpp"
  "server/user/title_packages.cpp"
  "server/user/title_predicate.cpp"

  "server/room/roombase.cpp"
  "server/room/lobby.cpp"
  "server/room/room_invitations.cpp"
  "server/room/room.cpp"
  "server/room/room_manager.cpp"

  "server/task/task_manager.cpp"
  "server/task/task.cpp"

  "server/rpc-lua/jsonrpc.cpp"
  "server/rpc-lua/rpc-lua.cpp"

  "server/gamelogic/roomthread.cpp"
  "server/gamelogic/rpc-dispatchers.cpp"

  "server/admin/shell.cpp"
  "server/admin/title_command.cpp"
  "server/admin/admin_service.cpp"
  "server/admin/admin_http.cpp"
)

target_include_directories(freekill-asio PRIVATE ${LUA_INCLUDE_DIR})
target_precompile_headers(freekill-asio PRIVATE pch.h)
target_sources(freekill-asio PRIVATE ${freekill_SRCS})
set(FK_LOGGING_TARGET spdlog::spdlog)
if(FK_STATIC_BUILD)
  set(FK_LOGGING_TARGET spdlog::spdlog_header_only)
endif()
target_link_libraries(freekill-asio PRIVATE
  cbor
  sqlite3
  OpenSSL::Crypto
  git2
  ${FK_LOGGING_TARGET}
  readline
  nlohmann_json::nlohmann_json
  ${LUA_LIBRARIES}
  Threads::Threads
  ZLIB::ZLIB # -lz; zlib
)
