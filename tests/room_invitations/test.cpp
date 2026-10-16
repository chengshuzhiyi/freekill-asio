// SPDX-License-Identifier: GPL-3.0-or-later
#include "fixture/fixture.h"
// Restrict private access to this one application header for deterministic time
// boundaries. No standard/vendor headers are affected by this test access.
#include <boost/asio/steady_timer.hpp>
#include <nlohmann/json_fwd.hpp>
#define private public
#include "server/room/room_invitations.h"
#undef private
#include <iostream>

using namespace std::chrono_literals;
int cases = 0;
void check(bool passed, const char *message) {
  if (!passed) throw std::runtime_error(message);
}
void passed(const char *message) { ++cases; std::cout << "PASS " << message << '\n'; }

struct Fixture {
  Server server;
  RoomInvitations service{server};
  std::shared_ptr<Room> room = std::make_shared<Room>();
  std::shared_ptr<ServerPlayer> host, target, other;
  Fixture() {
    room->id = 1;
    host = player(1); target = player(2); other = player(3);
    host->room = room; room->players.push_back(host->conn);
    other->room = std::make_shared<Room>(); // expired room is not eligible
  }
  std::shared_ptr<ServerPlayer> player(int id) {
    auto p = std::make_shared<ServerPlayer>();
    p->id = id; p->conn = 1000 + id; p->name = "玩家" + std::to_string(id);
    p->room = server.rooms.lobby_;
    server.users.players[id] = p;
    service.setupPlayer(*p);
    return p;
  }
  void send(ServerPlayer &p, std::string_view command, const json &data) {
    auto bytes = json::to_cbor(data);
    Packet packet{command, {reinterpret_cast<const char *>(bytes.data()), bytes.size()}};
    check(service.handlePacket(p, packet), "command not handled");
  }
  std::string invite() {
    send(*host, "InviteRoomPlayer", target->id);
    check(host->last("RoomInviteResult")->at("ok").get<bool>(), "invite failed");
    return target->last("RoomInvitation")->at("token").get<std::string>();
  }
  void respond(ServerPlayer &p, const std::string &token, bool accept) {
    send(p, "RespondRoomInvitation", {{"token", token}, {"accept", accept}});
  }
  bool listed(int id) {
    auto list = host->last("RoomInvitePlayers")->at("players");
    return std::ranges::any_of(list, [&](const auto &p) { return p.at("id") == id; });
  }
};

int main() {
  try {
    {
      Fixture f;
      check(f.target->last("RoomInviteSettings")->at("blocked") == false, "default opt-out");
      f.send(*f.host, "SubscribeRoomInvites", true);
      check(f.listed(2) && !f.listed(1) && !f.listed(3), "lobby candidate filter");
      passed("only online eligible lobby accounts are listed");
      auto p = f.player(4); p->online = false;
      auto bot = f.player(-2);
      auto blocked = f.player(5); blocked->blocked = true;
      f.service.refresh();
      check(!f.listed(4) && !f.listed(-2) && !f.listed(5), "offline/bot/blocked filter");
      passed("offline, robots and opted-out accounts are excluded");
      const int count = f.host->count("RoomInvitePlayers");
      f.service.refresh();
      check(f.host->count("RoomInvitePlayers") == count, "unchanged snapshot was resent");
      passed("unchanged lists do not flood subscribers");
      p->online = true; f.server.io.run_for(600ms);
      check(f.listed(4), "timer did not refresh eligibility");
      passed("live timer updates availability within 500ms");
      f.send(*f.host, "SubscribeRoomInvites", false);
      check(f.service.watchers.empty(), "unsubscribe");
      passed("closing the list unsubscribes");
    }
    {
      Fixture f;
      f.send(*f.host, "SubscribeRoomInvites", true);
      auto token = f.invite();
      const auto invitation = *f.target->last("RoomInvitation");
      check(token.size() == 32 && invitation.at("inviterName") == f.host->name
        && invitation.at("roomName") == f.room->name && invitation.at("mode") == f.room->mode
        && !invitation.contains("password"), "invitation metadata");
      passed("invitation carries authoritative names/mode and no room password");
      f.send(*f.host, "InviteRoomPlayer", f.target->id);
      auto result = *f.host->last("RoomInviteResult");
      check(result.at("ok") == false && result.at("retryAfterMs").get<int>() > 0
        && f.target->count("RoomInvitation") == 1, "cooldown bypass");
      passed("server enforces five-second resend cooldown");
      f.service.cooldowns[{1, 2}] = std::chrono::steady_clock::now();
      auto second = f.invite();
      check(second != token && f.service.invitations.size() == 1
        && f.target->last("RoomInvitationClosed")->at("token") == token, "replace previous");
      passed("resending after cooldown replaces and retracts previous token");
      f.respond(*f.target, second, false);
      check(f.service.invitations.empty() && f.room->seatsAdded == 0, "decline joined room");
      passed("declining consumes invitation without joining");
    }
    {
      Fixture f;
      auto token = f.invite();
      f.respond(*f.other, token, true);
      check(f.service.invitations.contains(token), "wrong account consumed invitation");
      check(f.other->last("ErrorMsg") == "此房间邀请已失效", "legacy ErrorMsg must be raw UTF-8");
      passed("another account cannot accept or consume a captured token");
      f.respond(*f.target, token, true);
      check(f.room->seatsAdded == 1 && f.room->observersAdded == 0
        && f.server.rooms.lobby_->removals == 1, "direct seat join");
      f.respond(*f.target, token, true);
      check(f.room->seatsAdded == 1, "token replay joined twice");
      passed("accepting joins an available seat once, including password rooms");
    }
    {
      Fixture f;
      auto token = f.invite(); f.room->capacity = 1;
      f.respond(*f.target, token, true);
      check(f.room->observersAdded == 1 && f.room->seatsAdded == 0, "capacity race");
      passed("room filling after invitation switches acceptance to spectating");
    }
    {
      Fixture f;
      auto token = f.invite(); f.room->started = true;
      f.respond(*f.target, token, true);
      check(f.room->observersAdded == 1 && f.room->seatsAdded == 0, "started room spectate");
      passed("started games are joined as a spectator");
    }
    {
      Fixture f;
      auto token = f.invite(); f.room->rejected.insert(2);
      f.respond(*f.target, token, true);
      check(f.room->observersAdded == 0 && f.room->seatsAdded == 0, "kick lock bypass");
      passed("invitations preserve the existing room rejection restriction");
    }
    {
      Fixture f;
      f.send(*f.host, "SubscribeRoomInvites", true);
      auto token = f.invite();
      f.send(*f.target, "SetRoomInviteBlocked", true);
      check(f.target->blocked && !f.listed(2) && f.service.invitations.empty()
        && f.target->last("RoomInvitationClosed")->at("token") == token, "opt-out not immediate");
      const int received = f.target->count("RoomInvitation");
      f.send(*f.host, "InviteRoomPlayer", 2);
      check(f.target->count("RoomInvitation") == received, "blocked player received invitation");
      passed("opting out immediately retracts pending invites and stops delivery/listing");
      f.target->blocked = false; f.service.setupPlayer(*f.target);
      check(f.target->blocked, "persistent preference not loaded");
      passed("SQLite account preference is reloaded on login/reconnect");
      f.send(*f.target, "SetRoomInviteBlocked", false);
      check(!f.target->blocked && f.listed(2), "unblocking did not restore candidate");
      passed("turning off blocking immediately restores eligibility");
      f.server.db.execTransaction({"PRAGMA query_only=ON;"});
      f.send(*f.target, "SetRoomInviteBlocked", true);
      check(!f.target->blocked && f.target->last("RoomInviteSettings")->at("ok") == false,
        "failed database write changed in-memory preference");
      passed("failed preference writes keep old state and report failure");
    }
    {
      Fixture f;
      f.server.db.execTransaction({"DROP TABLE room_invite_preferences;"});
      f.service.setupPlayer(*f.target);
      check(f.target->blocked && f.target->last("RoomInviteSettings")->at("ok") == false,
        "preference read failure silently enabled invitations");
      passed("preference read failure temporarily blocks rather than enabling invitations");
    }
    for (int condition = 0; condition < 6; ++condition) {
      Fixture f; auto token = f.invite();
      if (condition == 0) f.service.invitations.at(token).expires = std::chrono::steady_clock::now();
      if (condition == 1) f.host->room = f.server.rooms.lobby_;
      if (condition == 2) f.target->online = false;
      if (condition == 3) f.target->room = f.room;
      if (condition == 4) f.room->outdated = true;
      if (condition == 5) f.server.conf.disabledFeatures.push_back("RoomInvitations");
      f.service.refresh();
      check(!f.service.invitations.contains(token), "stale invitation retained");
      if (f.target->online) check(f.target->last("RoomInvitationClosed")->at("token") == token, "stale popup not closed");
    }
    passed("expiry, inviter leave, disconnect, room change, outdated room and disabled feature retract invites");
    {
      Fixture f;
      f.send(*f.target, "InviteRoomPlayer", 1);
      check(f.target->last("RoomInviteResult")->at("ok") == false, "lobby user invited");
      f.room->observers.push_back(f.host->conn);
      f.send(*f.host, "InviteRoomPlayer", 2);
      check(f.host->last("RoomInviteResult")->at("ok") == false, "observer invited");
      passed("lobby users and spectators cannot send invitations");
      f.send(*f.host, "InviteRoomPlayer", json::object({{"id", 2}}));
      f.send(*f.target, "SetRoomInviteBlocked", "true");
      check(!f.target->blocked, "malformed preference applied");
      auto bytes = std::string(1025, 'x'); Packet packet{"InviteRoomPlayer", bytes};
      f.service.handlePacket(*f.host, packet);
      check(f.service.invitations.empty(), "malformed/oversize invitation applied");
      passed("invalid types and oversized packets fail without applying state");
    }
    {
      Fixture f; f.room->capacity = 30;
      for (int i = 10; i < 19; ++i) {
        auto host = f.player(i); host->room = f.room; f.room->players.push_back(host->conn);
        f.send(*host, "InviteRoomPlayer", 2);
      }
      check(f.target->count("RoomInvitation") == 8, "recipient queue was not bounded");
      passed("pending invitations per recipient are bounded");
      f.service.stop(); f.server.io.run_for(600ms);
      check(f.service.invitations.empty() && f.service.watchers.empty(), "shutdown did not cancel state");
      passed("shutdown cancels timers and clears transient invitation state");
    }
    std::cout << "RESULT " << cases << " cases passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "FAIL " << e.what() << '\n'; return 1;
  }
}
