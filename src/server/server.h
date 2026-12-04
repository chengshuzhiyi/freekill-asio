// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <future>
#include <mutex>
#include <vector>

class ServerSocket;
class ClientSocket;

class UserManager;
class RoomManager;
class RoomThread;
class TaskManager;

class Shell;
class AdminHttpServer;
class Sqlite3;
class DbThread;
class TitleStore;
class TitleRewards;
class TitlePackages;
class TitlePredicateRunner;
struct TitleProgress;

struct ServerConfig {
  std::vector<std::string> banWords;
  std::string description = "FreeKill Server (non-Qt)";
  std::string iconUrl = "default";
  int capacity = 100;
  int tempBanTime = 0;
  std::string motd = "Welcome!";
  std::vector<std::string> hiddenPacks;
  std::vector<std::string> disabledFeatures;
  // 进服前必须同步完成的扩展包（freekill-core 建议始终包含）
  std::vector<std::string> requiredPacks;
  // all: 沿用全量同步；required: 登录只同步 requiredPacks，其余按需
  std::string packSyncMode = "all";
  bool enableWhitelist = false;
  int roomCountPerThread = 2000;
  int maxPlayersPerDevice = 1000;
  // 服务端启动后预创建的RoomThread数量
  int prewarmThreads = 1;
  // 仅为一次性升级导入旧规则源保留；默认为空，只有显式配置才会触发。
  std::string titleAutoRewardsFile;

  void loadConf(const char *json);

  ServerConfig() = default;
  ServerConfig(ServerConfig &) = delete;
  ServerConfig(ServerConfig &&) = delete;
};

class Server {
public:
  using io_context = boost::asio::io_context;
  using tcp = boost::asio::ip::tcp;
  using udp = boost::asio::ip::udp;

  static Server &instance();

  Server(Server &) = delete;
  Server(Server &&) = delete;
  ~Server();

  // 返回 false 表示端口绑定失败（例如端口已被占用），调用方应干净退出
  bool listen(io_context &io_ctx, tcp::endpoint end, udp::endpoint uend);
  void stop();
  static void destroy();

  io_context &context();

  UserManager &user_manager() const;
  RoomManager &room_manager() const;
  TaskManager &task_manager() const;
  Sqlite3 &database();
  TitleStore &titles();
  TitleRewards &titleRewards();
  TitlePackages &titlePackages();
  TitleProgress titleProgress(int userId);
  bool checkTitleRewards(int userId, bool preview = false);
  size_t reloadTitleRewards();
  DbThread &gameDatabase();  // gamedb的getter
  Shell &shell();

  void sendEarlyPacket(ClientSocket &client, const std::string_view &type, const std::string_view &msg);

  RoomThread &createThread();
  // 预创建RoomThread
  void prewarmThreads(int count);
  // 核心包是否已安装就绪（未就绪时预热必然失败，应跳过）
  bool canPrewarm() const;
  void removeThread(int threadId);
  std::weak_ptr<RoomThread> getThread(int threadId);
  RoomThread &getAvailableThread();
  std::vector<std::shared_ptr<RoomThread>> getThreads() const;

  void broadcast(const std::string_view &command, const std::string_view &jsonData);
  void broadcastPackCatalog();

  const ServerConfig &config() const;
  void reloadConfig();
  bool checkBanWord(const std::string_view &str);

  void temporarilyBan(int playerId);
  bool isTempBanned(const std::string_view &addr) const;
  int isMuted(int playerId) const;

  nlohmann::json getOnlinePlayersJson(int excludeConnId = -1, int excludeRoomId = 0) const;

  void beginTransaction();
  void endTransaction();

  const std::string &getMd5() const;
  void refreshMd5();

  int64_t getUptime() const;

  bool nameIsInWhiteList(const std::string_view &name) const;

private:
  explicit Server();
  std::unique_ptr<ServerConfig> m_config;
  std::unique_ptr<ServerSocket> m_socket;

  std::unique_ptr<Sqlite3> db;
  std::unique_ptr<TitleStore> m_titles;
  std::unique_ptr<TitleRewards> m_titleRewards;
  std::unique_ptr<TitlePackages> m_titlePackages;
  std::unique_ptr<TitlePredicateRunner> m_titlePredicateRunner;
  std::shared_ptr<int> m_titleCheckLifetime = std::make_shared<int>(0);
  std::unique_ptr<DbThread> gamedb;
  std::mutex transaction_mutex;

  mutable std::mutex m_threads_mutex;
  // 串行化RoomThread创建
  std::mutex m_create_mutex;
  std::unordered_map<int, std::shared_ptr<RoomThread>> m_threads;
  // 预创建线程的异步任务
  std::vector<std::future<void>> m_prewarm_tasks;
  std::atomic<bool> m_shutting_down = false;

  std::unique_ptr<UserManager> m_user_manager;
  std::unique_ptr<RoomManager> m_room_manager;
  std::unique_ptr<TaskManager> m_task_manager;

  std::unique_ptr<Shell> m_shell;
  std::unique_ptr<AdminHttpServer> m_admin_http;

  io_context *main_io_ctx = nullptr;

  std::vector<std::string> temp_banlist;

  std::string md5;

  int64_t start_timestamp;
  std::unique_ptr<boost::asio::steady_timer> heartbeat_timer;

  boost::asio::awaitable<void> heartbeat();

  void _clear();
  void _refreshMd5();
};
