// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <boost/asio/steady_timer.hpp>
#include <nlohmann/json_fwd.hpp>

class Server;
class ServerPlayer;
class Room;
struct Packet;

// Runs on the server's main io_context, just like lobby/room membership changes.
class RoomInvitations {
public:
  explicit RoomInvitations(Server &server);
  ~RoomInvitations();
  bool handlePacket(ServerPlayer &sender, const Packet &packet);
  void setupPlayer(ServerPlayer &player);
  void stop();

private:
  using Clock = std::chrono::steady_clock;
  struct Invitation {
    int inviterConnId;
    int recipientConnId;
    int roomId;
    Clock::time_point expires;
  };
  struct Watch {
    int roomId;
    std::string lastSnapshot;
  };

  Server &server;
  boost::asio::steady_timer timer;
  std::shared_ptr<int> lifetime = std::make_shared<int>(0);
  bool timerRunning = false;
  std::map<int, Watch> watchers;
  std::map<std::string, Invitation> invitations;
  std::map<std::pair<int, int>, Clock::time_point> cooldowns;

  bool enabled() const;
  std::shared_ptr<Room> inviterRoom(ServerPlayer &player) const;
  bool eligible(ServerPlayer &player) const;
  void sendSettings(ServerPlayer &player, bool ok = true, const std::string &error = "");
  std::string playerList() const;
  void sendList(ServerPlayer &player, Watch &watch, const std::string &snapshot);
  void invite(ServerPlayer &sender, int playerId);
  void respond(ServerPlayer &sender, const nlohmann::json &data);
  void close(const std::string &token);
  void refresh();
  void ensureTimer();
};
