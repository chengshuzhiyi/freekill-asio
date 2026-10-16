// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <sqlite3.h>
#include "../prelude.h"

// The transport and room fixtures replace only the host boundary. The compiled
// invitation service, its CBOR messages, crypto tokens, timers and SQLite writes
// are the production implementation.
using json = nlohmann::json;
struct Packet { std::string_view command; std::string_view cborData; };
struct RoomBase {
  virtual ~RoomBase() = default;
  int id = 0;
  bool isLobby() const { return id == 0; }
  int getId() const { return id; }
};
struct ServerPlayer {
  struct Message { std::string command; json data; };
  int id = 0, conn = 0;
  bool online = true, blocked = false;
  std::string name;
  std::weak_ptr<RoomBase> room;
  std::vector<Message> messages;
  int getId() const { return id; }
  int getConnId() const { return conn; }
  bool isOnline() const { return online; }
  bool roomInvitesBlocked() const { return blocked; }
  void setRoomInvitesBlocked(bool value) { blocked = value; }
  std::weak_ptr<RoomBase> getRoom() const { return room; }
  std::string getScreenName() const { return name; }
  void doNotify(std::string_view command, std::string_view data) {
    messages.push_back({std::string(command), command == "ErrorMsg" ? json(std::string(data)) : json::from_cbor(data)});
  }
  std::optional<json> last(std::string_view command) const {
    for (auto it = messages.rbegin(); it != messages.rend(); ++it)
      if (it->command == command) return std::optional<json>{std::in_place, it->data};
    return {};
  }
  int count(std::string_view command) const {
    return std::ranges::count_if(messages, [&](const auto &m) { return m.command == command; });
  }
};
struct Lobby : RoomBase {
  int removals = 0;
  void removePlayer(ServerPlayer &) { ++removals; }
};
struct Room : RoomBase, std::enable_shared_from_this<Room> {
  std::string name = "测试房间", mode = "m_2v2_mode", password = "secret";
  std::vector<int> players, observers;
  std::set<int> rejected;
  int capacity = 4, seatsAdded = 0, observersAdded = 0;
  bool started = false, outdated = false, abandoned = false;
  std::string &getName() { return name; }
  std::string_view getGameMode() const { return mode; }
  const std::vector<int> &getPlayers() const { return players; }
  bool hasObserver(ServerPlayer &p) const { return std::ranges::find(observers, p.conn) != observers.end(); }
  bool isAbandoned() const { return abandoned; }
  bool isOutdated() { return outdated; }
  bool isFull() const { return players.size() >= static_cast<size_t>(capacity); }
  bool isStarted() { return started; }
  bool isRejected(ServerPlayer &p) const { return rejected.contains(p.id); }
  void addPlayer(ServerPlayer &p) {
    if (isRejected(p) || isFull() || started) return;
    players.push_back(p.conn); p.room = shared_from_this(); ++seatsAdded;
  }
  void addObserver(ServerPlayer &p) {
    if (isRejected(p)) return;
    observers.push_back(p.conn); p.room = shared_from_this(); ++observersAdded;
  }
};
struct UserManager {
  std::map<int, std::shared_ptr<ServerPlayer>> players;
  const auto &getPlayers() const { return players; }
  std::weak_ptr<ServerPlayer> findPlayer(int id) const {
    auto it = players.find(id); return it == players.end() ? std::weak_ptr<ServerPlayer>{} : it->second;
  }
  std::weak_ptr<ServerPlayer> findPlayerByConnId(int conn) const {
    for (const auto &[_, p] : players) if (p->conn == conn) return p;
    return {};
  }
};
struct RoomManager {
  std::shared_ptr<Lobby> lobby_ = std::make_shared<Lobby>();
  std::weak_ptr<Lobby> lobby() { return lobby_; }
};
struct Sqlite3 {
  sqlite3 *db = nullptr;
  using QueryResult = std::vector<std::map<std::string, std::string>>;
  Sqlite3() {
    if (sqlite3_open(":memory:", &db) != SQLITE_OK) throw std::runtime_error("sqlite open failed");
  }
  ~Sqlite3() { sqlite3_close(db); }
  void execTransaction(const std::vector<std::string> &sql) {
    for (const auto &s : sql)
      if (sqlite3_exec(db, s.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
  }
  QueryResult select(const std::string &sql) {
    QueryResult rows;
    const int rc = sqlite3_exec(db, sql.c_str(), [](void *context, int n, char **values, char **cols) {
      std::map<std::string, std::string> row;
      for (int i = 0; i < n; ++i) row[cols[i]] = values[i] ? values[i] : "#null";
      static_cast<QueryResult *>(context)->push_back(row); return 0;
    }, &rows, nullptr);
    if (rc != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db));
    return rows;
  }
};
struct Server {
  struct Config { std::vector<std::string> disabledFeatures; } conf;
  boost::asio::io_context io;
  UserManager users;
  RoomManager rooms;
  Sqlite3 db;
  auto &context() { return io; }
  auto &user_manager() { return users; }
  auto &room_manager() { return rooms; }
  auto &database() { return db; }
  const auto &config() const { return conf; }
};
