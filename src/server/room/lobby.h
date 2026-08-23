// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "server/room/roombase.h"

struct Packet;
class ServerPlayer;

class Lobby final : public RoomBase {
private:
  std::unordered_map<int, bool> players;

public:
  Lobby();
  Lobby(Lobby &) = delete;
  Lobby(Lobby &&) = delete;

  auto getPlayers() const -> const decltype(players) &;

  void addPlayer(ServerPlayer &player) final;
  void removePlayer(ServerPlayer &player) final;
  void removePlayerByConnId(int connId);
  void handlePacket(ServerPlayer &sender, const Packet &packet) final;

  void updateOnlineInfo();

  void checkAbandoned();

  void respondInvite(ServerPlayer &, const Packet &);

private:
  void updateAvatar(ServerPlayer &, const Packet &);
  void updatePassword(ServerPlayer &, const Packet &);
  void createRoom(ServerPlayer &, const Packet &);
  void enterRoom(ServerPlayer &, const Packet &);
  void observeRoom(ServerPlayer &, const Packet &);
  void refreshRoomList(ServerPlayer &, const Packet &);
  void handleTask(ServerPlayer &, const Packet &);

  void joinRoom(ServerPlayer &, const Packet &, bool ob = false);
};
