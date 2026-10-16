// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/room/room_invitations.h"
#include "server/server.h"
#include "server/room/lobby.h"
#include "server/room/room.h"
#include "server/room/room_manager.h"
#include "server/user/serverplayer.h"
#include "server/user/user_manager.h"
#include "network/client_socket.h"
#include "core/c-wrapper.h"
#include <nlohmann/json.hpp>
#include <openssl/rand.h>

using json = nlohmann::json;
using namespace std::chrono_literals;

namespace {
void notify(ServerPlayer &player, std::string_view command, const json &data) {
  // ErrorMsg is an existing raw UTF-8 command (client.lua deliberately skips CBOR decoding).
  if (command == "ErrorMsg") { player.doNotify(command, data.get<std::string>()); return; }
  const auto bytes = json::to_cbor(data);
  player.doNotify(command, std::string(bytes.begin(), bytes.end()));
}

void result(ServerPlayer &player, int target, bool ok, const std::string &error, int retry = 0) {
  notify(player, "RoomInviteResult", {
    {"playerId", target}, {"ok", ok}, {"error", error}, {"retryAfterMs", retry}
  });
}

std::string newToken() {
  unsigned char bytes[16];
  if (RAND_bytes(bytes, sizeof(bytes)) != 1) throw std::runtime_error("Cannot create invitation token");
  constexpr char hex[] = "0123456789abcdef";
  std::string token;
  token.reserve(sizeof(bytes) * 2);
  for (auto byte : bytes) { token += hex[byte >> 4]; token += hex[byte & 15]; }
  return token;
}
}

RoomInvitations::RoomInvitations(Server &server) : server(server), timer(server.context()) {
  // Also migrate old installations whose init.sql has not yet been replaced.
  server.database().execTransaction({
    "CREATE TABLE IF NOT EXISTS room_invite_preferences ("
    "uid INTEGER PRIMARY KEY, blocked INTEGER NOT NULL DEFAULT 0 CHECK(blocked IN (0,1)));"
  });
}

RoomInvitations::~RoomInvitations() { stop(); }

void RoomInvitations::stop() {
  lifetime.reset();
  timer.cancel();
  timerRunning = false;
  watchers.clear(); invitations.clear(); cooldowns.clear();
}

bool RoomInvitations::enabled() const {
  const auto &disabled = server.config().disabledFeatures;
  return std::ranges::find(disabled, std::string_view("RoomInvitations")) == disabled.end();
}

std::shared_ptr<Room> RoomInvitations::inviterRoom(ServerPlayer &player) const {
  if (!player.isOnline() || player.getId() <= 0) return {};
  auto room = std::dynamic_pointer_cast<Room>(player.getRoom().lock());
  if (!room || room->hasObserver(player) || room->isAbandoned()) return {};
  const auto &seats = room->getPlayers();
  if (std::ranges::find(seats, player.getConnId()) == seats.end()) return {};
  return room;
}

bool RoomInvitations::eligible(ServerPlayer &player) const {
  const auto room = player.getRoom().lock();
  return player.getId() > 0 && player.isOnline() && !player.roomInvitesBlocked()
    && room && room->isLobby();
}

void RoomInvitations::sendSettings(ServerPlayer &player, bool ok, const std::string &error) {
  notify(player, "RoomInviteSettings", {
    {"supported", enabled()}, {"blocked", player.roomInvitesBlocked()}, {"ok", ok}, {"error", error}
  });
}

void RoomInvitations::setupPlayer(ServerPlayer &player) {
  if (player.getId() <= 0) return;
  try {
    // A successful query always returns one row, even without a saved preference.
    // Sqlite3::select logs errors and returns no rows: do not turn a read failure into opt-in.
    const auto rows = server.database().select(fmt::format(
      "SELECT COALESCE((SELECT blocked FROM room_invite_preferences WHERE uid={}),0) AS blocked;", player.getId()));
    if (rows.size() != 1) throw std::runtime_error("Cannot read invitation preference");
    player.setRoomInvitesBlocked(rows[0].at("blocked") != "0");
    sendSettings(player);
  } catch (const std::exception &e) {
    player.setRoomInvitesBlocked(true);
    spdlog::error("Room invitation preference unavailable for user {}: {}", player.getId(), e.what());
    sendSettings(player, false, "房间邀请设置读取失败，已暂时屏蔽邀请");
  }
}

std::string RoomInvitations::playerList() const {
  std::vector<std::shared_ptr<ServerPlayer>> candidates;
  for (const auto &[_, other] : server.user_manager().getPlayers()) {
    if (eligible(*other)) candidates.push_back(other);
  }
  std::ranges::sort(candidates, {}, [](const auto &p) { return p->getId(); });
  json list = json::array();
  for (const auto &p : candidates) list.push_back({{"id", p->getId()}, {"name", p->getScreenName()}});
  const auto bytes = json::to_cbor(json{{"players", list}, {"error", ""}});
  return std::string(bytes.begin(), bytes.end());
}

void RoomInvitations::sendList(ServerPlayer &player, Watch &watch, const std::string &snapshot) {
  if (snapshot == watch.lastSnapshot) return;
  watch.lastSnapshot = snapshot;
  player.doNotify("RoomInvitePlayers", snapshot);
}

bool RoomInvitations::handlePacket(ServerPlayer &sender, const Packet &packet) {
  const auto command = packet.command;
  if (command != "SubscribeRoomInvites" && command != "InviteRoomPlayer"
      && command != "RespondRoomInvitation" && command != "SetRoomInviteBlocked") return false;
  if (!sender.isOnline() || sender.getId() <= 0) return true;
  try {
    if (packet.cborData.size() > 1024) throw std::invalid_argument("Invitation packet too large");
    const auto data = json::from_cbor(packet.cborData);
    if (command == "SetRoomInviteBlocked") {
      if (!data.is_boolean()) throw std::invalid_argument("Expected invitation preference boolean");
      const bool blocked = data.get<bool>();
      server.database().execTransaction({fmt::format(
        "INSERT INTO room_invite_preferences(uid,blocked) VALUES({},{}) "
        "ON CONFLICT(uid) DO UPDATE SET blocked=excluded.blocked;", sender.getId(), blocked ? 1 : 0)});
      sender.setRoomInvitesBlocked(blocked);
      sendSettings(sender);
      refresh(); // Opt-out immediately removes the account and retracts its pending invitations.
    } else if (!enabled()) {
      sendSettings(sender);
      notify(sender, "ErrorMsg", "服务器未启用房间邀请");
    } else if (command == "SubscribeRoomInvites") {
      if (!data.is_boolean()) throw std::invalid_argument("Expected subscription boolean");
      watchers.erase(sender.getConnId());
      if (data.get<bool>()) {
        const auto room = inviterRoom(sender);
        if (!room) {
          notify(sender, "RoomInvitePlayers", {{"players", json::array()}, {"error", "只有房间内的玩家可以邀请"}});
        } else {
          auto &watch = watchers[sender.getConnId()];
          watch.roomId = room->getId();
          sendList(sender, watch, playerList());
        }
      }
    } else if (command == "InviteRoomPlayer") {
      if (!data.is_number_integer() || data.get<int64_t>() <= 0
          || data.get<int64_t>() > std::numeric_limits<int>::max())
        throw std::invalid_argument("Expected positive account ID");
      invite(sender, data.get<int>());
    } else {
      respond(sender, data);
    }
    ensureTimer();
  } catch (const std::exception &e) {
    spdlog::warn("Room invitation request failed for user {}: {}", sender.getId(), e.what());
    if (command == "SetRoomInviteBlocked") sendSettings(sender, false, "房间邀请设置保存失败，请重试");
    else if (command == "InviteRoomPlayer") result(sender, 0, false, "邀请失败，请重试");
    else notify(sender, "ErrorMsg", "无效的房间邀请请求，请重试");
  }
  return true;
}

void RoomInvitations::invite(ServerPlayer &sender, int playerId) {
  refresh();
  auto room = inviterRoom(sender);
  if (!room || room->isOutdated()) {
    result(sender, playerId, false, "当前房间无法发送邀请"); return;
  }
  const auto target = server.user_manager().findPlayer(playerId).lock();
  if (!target || target->getId() == sender.getId() || !eligible(*target)) {
    result(sender, playerId, false, "该玩家当前不可邀请"); return;
  }
  if (room->isRejected(*target)) {
    result(sender, playerId, false, "该玩家暂时不能加入此房间"); return;
  }
  const auto now = Clock::now();
  const auto key = std::make_pair(sender.getId(), playerId);
  if (const auto it = cooldowns.find(key); it != cooldowns.end() && it->second > now) {
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(it->second - now).count();
    result(sender, playerId, false, "请等待 5 秒后再次邀请", static_cast<int>(remaining) + 1); return;
  }
  std::vector<std::string> previous;
  int recipientCount = 0;
  for (const auto &[token, invitation] : invitations) {
    if (invitation.recipientConnId != target->getConnId()) continue;
    if (invitation.inviterConnId == sender.getConnId()) previous.push_back(token);
    else ++recipientCount;
  }
  if (recipientCount >= 8 || invitations.size() - previous.size() >= 4096) {
    result(sender, playerId, false, "该玩家待处理邀请较多，请稍后重试"); return;
  }
  const auto token = newToken();
  for (const auto &old : previous) close(old);
  invitations.emplace(token, Invitation{sender.getConnId(), target->getConnId(), room->getId(), now + 60s});
  cooldowns[key] = now + 5s;
  notify(*target, "RoomInvitation", {
    {"token", token}, {"inviterName", sender.getScreenName()}, {"roomName", room->getName()},
    {"mode", room->getGameMode()}, {"expiresInMs", 60000}
  });
  result(sender, playerId, true, "", 5000);
}

void RoomInvitations::respond(ServerPlayer &sender, const json &data) {
  if (!data.is_object() || !data.contains("token") || !data["token"].is_string()
      || !data.contains("accept") || !data["accept"].is_boolean())
    throw std::invalid_argument("Expected invitation token and accept boolean");
  const auto token = data["token"].get<std::string>();
  const auto it = invitations.find(token);
  // The token is also bound to the recipient connection: another account cannot consume it.
  if (it == invitations.end() || it->second.recipientConnId != sender.getConnId()) {
    notify(sender, "ErrorMsg", "此房间邀请已失效"); return;
  }
  const auto invitation = it->second;
  close(token);
  if (!data["accept"].get<bool>()) return;
  if (!eligible(sender) || invitation.expires <= Clock::now()) {
    notify(sender, "ErrorMsg", "此房间邀请已失效"); return;
  }
  const auto inviter = server.user_manager().findPlayerByConnId(invitation.inviterConnId).lock();
  const auto room = inviter ? inviterRoom(*inviter) : nullptr;
  if (!room || room->getId() != invitation.roomId || room->isOutdated()) {
    notify(sender, "ErrorMsg", "邀请人已离开或房间已失效"); return;
  }
  // Membership changes are serialized on the main io_context. Decide at acceptance, not invitation time.
  // A valid invitation authorizes joining a password-protected room without exposing its password.
  if (room->isFull() || room->isStarted()) room->addObserver(sender);
  else room->addPlayer(sender);
  if (const auto joined = sender.getRoom().lock(); joined && joined->getId() == room->getId()) {
    if (const auto lobby = server.room_manager().lobby().lock()) lobby->removePlayer(sender);
  }
  refresh();
}

void RoomInvitations::close(const std::string &token) {
  const auto it = invitations.find(token);
  if (it == invitations.end()) return;
  if (auto target = server.user_manager().findPlayerByConnId(it->second.recipientConnId).lock(); target && target->isOnline())
    notify(*target, "RoomInvitationClosed", {{"token", token}});
  invitations.erase(it);
}

void RoomInvitations::refresh() {
  const auto now = Clock::now();
  std::erase_if(cooldowns, [&](const auto &entry) { return entry.second <= now; });
  std::vector<std::string> stale;
  for (const auto &[token, invitation] : invitations) {
    const auto target = server.user_manager().findPlayerByConnId(invitation.recipientConnId).lock();
    const auto inviter = server.user_manager().findPlayerByConnId(invitation.inviterConnId).lock();
    const auto room = inviter ? inviterRoom(*inviter) : nullptr;
    if (!enabled() || now >= invitation.expires || !target || !eligible(*target)
        || !room || room->getId() != invitation.roomId || room->isOutdated()) stale.push_back(token);
  }
  for (const auto &token : stale) close(token);
  // Every subscriber is in a room, so the eligible lobby list is identical.
  // Build and serialize it once per tick, rather than once per open window.
  const auto snapshot = watchers.empty() ? std::string{} : playerList();
  for (auto it = watchers.begin(); it != watchers.end();) {
    const auto player = server.user_manager().findPlayerByConnId(it->first).lock();
    const auto room = player ? inviterRoom(*player) : nullptr;
    if (!enabled() || !room || room->getId() != it->second.roomId) {
      if (player && player->isOnline())
        notify(*player, "RoomInvitePlayers", {{"players", json::array()}, {"error", "邀请列表已关闭，请重新打开"}});
      it = watchers.erase(it);
    } else {
      sendList(*player, it->second, snapshot);
      ++it;
    }
  }
}

void RoomInvitations::ensureTimer() {
  if (timerRunning || !lifetime || (watchers.empty() && invitations.empty() && cooldowns.empty())) return;
  timerRunning = true;
  timer.expires_after(500ms);
  timer.async_wait([this, weak = std::weak_ptr<int>(lifetime)](const boost::system::error_code &ec) {
    if (ec || weak.expired()) return;
    timerRunning = false;
    try { refresh(); }
    catch (const std::exception &e) { spdlog::error("Room invitation refresh failed: {}", e.what()); }
    ensureTimer();
  });
}
