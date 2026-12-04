// SPDX-License-Identifier: GPL-3.0-or-later

#include "server/server.h"
#include "server/room/room_manager.h"
#include "server/room/room.h"
#include "server/room/lobby.h"
#include "server/user/user_manager.h"
#include "server/user/title_store.h"
#include "server/user/title_rewards.h"
#include "server/user/title_packages.h"
#include "server/user/auth.h"
#include "server/user/serverplayer.h"
#include "network/server_socket.h"
#include "network/client_socket.h"
#include "network/router.h"
#include "network/http_listener.h"
#include "server/gamelogic/roomthread.h"
#include "server/task/task_manager.h"
#include "server/task/task.h"

#include "server/admin/shell.h"
#include "server/admin/admin_http.h"

#include "server/io/dbthread.hpp"

#include "core/c-wrapper.h"
#include "core/util.h"
#include "core/packman.h"

#include <nlohmann/json.hpp>

namespace asio = boost::asio;
using asio::awaitable;
using asio::detached;
using asio::use_awaitable;
using asio::redirect_error;

using json = nlohmann::json;

static std::unique_ptr<Server> server_instance = nullptr;

Server &Server::instance() {
  if (!server_instance) {
    server_instance = std::unique_ptr<Server>(new Server);
    // spdlog::debug("[MEMORY] server_instance constructed");
  }
  return *server_instance;
}

Server::Server() : m_socket { nullptr } {
  m_user_manager = std::make_unique<UserManager>();
  m_room_manager = std::make_unique<RoomManager>();
  m_task_manager = std::make_unique<TaskManager>();

  db = std::make_unique<Sqlite3>();
  m_titles = std::make_unique<TitleStore>("./server/titles.db");
  m_titleRewards = std::make_unique<TitleRewards>(*m_titles);

  reloadConfig();
  m_titlePackages = std::make_unique<TitlePackages>(*m_titles, *m_titleRewards);
  try {
    m_titlePackages->initialize(config().titleAutoRewardsFile);
  } catch (const std::exception &e) {
    spdlog::warn("称号包初始化失败，使用 title unload/title reload 检查包状态：{}", e.what());
  }
  refreshMd5();

  using namespace std::chrono;
  start_timestamp =
    duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

Server::~Server() {
  m_titleCheckLifetime.reset();
  m_titlePredicateRunner.reset();
}

awaitable<void> Server::heartbeat() {
  using namespace std::chrono_literals;
  for (;;) {
    heartbeat_timer->expires_after(30s);
    boost::system::error_code ec;
    co_await heartbeat_timer->async_wait(redirect_error(use_awaitable, ec));
    if (ec) {
      spdlog::error(ec.message());
      break;
    }
    std::vector<std::shared_ptr<ServerPlayer>> to_delete;
    for (auto &[_, p] : m_user_manager->getPlayers()) {
      if (p->isOnline() && p->ttl <= 0) {
        to_delete.push_back(p);
      }
    }

    for (auto &p : to_delete) {
      p->emitKicked();
    }

    for (auto &[_, p] : m_user_manager->getPlayers()) {
      if (p->isOnline()) {
        p->ttl--;
        p->doNotify("Heartbeat", "");
      }
    }
  }
}

bool Server::listen(io_context &io_ctx, tcp::endpoint end, udp::endpoint uend) {
  main_io_ctx = &io_ctx;

  try {
    m_socket = std::make_unique<ServerSocket>(io_ctx, end, uend);
  } catch (const std::exception &e) {
    spdlog::critical("无法在 {}:{} 启动服务端: {}", end.address().to_string(), end.port(), e.what());
    spdlog::critical("请检查该端口是否已被其他进程占用（如另一个 FreeKill 实例），或用 --port 指定其他端口。");
    return false;
  }

  m_socket->set_new_connection_callback([this](std::shared_ptr<ClientSocket> p) {
    m_user_manager->processNewConnection(p);
  });
  m_socket->start();

  heartbeat_timer = std::make_unique<asio::steady_timer>(io_ctx);
  asio::co_spawn(io_ctx, heartbeat(), detached);

  m_shell = std::make_unique<Shell>();
  m_shell->start();

  m_admin_http = std::make_unique<AdminHttpServer>(tcp::endpoint{tcp::v4(), 9000});
  m_admin_http->start();

  auto gamedb = std::make_unique<Sqlite3>("./server/game.db", "./server/gamedb_init.sql");  // 初始化
  this->gamedb = std::make_unique<DbThread>(*main_io_ctx, std::move(gamedb));
  this->gamedb->start();

  // 预热 RoomThread；required 模式下即使 prewarmThreads=0 也预热 1 个线程以尽早提供完整包目录元信息
  const int prewarmCount = config().prewarmThreads > 0
    ? config().prewarmThreads
    : (config().packSyncMode == "required" ? 1 : 0);
  if (prewarmCount > 0) {
    spdlog::info("[Prewarm] 开始在后台预创建 {} 个 RoomThread", prewarmCount);
    prewarmThreads(prewarmCount);
  }

  return true;
}

void Server::stop() {
  main_io_ctx->stop();
}

// 提前析构掉Player啥的，防止instance复活
void Server::_clear() {
  m_titleCheckLifetime.reset();
  m_titlePredicateRunner.reset();

  // 先让后台预热停下
  m_shutting_down = true;
  for (auto &f : m_prewarm_tasks) {
    if (f.valid()) f.wait();
  }
  m_prewarm_tasks.clear();

  {
    std::lock_guard lock(m_threads_mutex);
    m_threads.clear();
  }

  std::vector<std::shared_ptr<ServerPlayer>> players;
  for (auto &[_, p] : m_user_manager->getPlayers()) {
    players.push_back(p);
  }

  for (auto &p : players) {
    p->emitKicked();
  }

  m_room_manager->destroy();
}

void Server::destroy() {
  // spdlog::debug("[MEMORY] server_instance destructed");
  server_instance->_clear();
  server_instance = nullptr;
}

auto Server::context() -> decltype(*main_io_ctx) {
  return *main_io_ctx;
}

TitleStore &Server::titles() { return *m_titles; }
TitleRewards &Server::titleRewards() { return *m_titleRewards; }
TitlePackages &Server::titlePackages() { return *m_titlePackages; }

TitleProgress Server::titleProgress(int userId) {
  TitleProgress progress;
  if (userId <= 0) return progress;
  progress.userId = userId;
  progress.now = std::chrono::duration_cast<std::chrono::seconds>(
    std::chrono::system_clock::now().time_since_epoch()).count();
  const auto rows = database().select(fmt::format(
    "SELECT mode, name, COALESCE(win,0) AS win, COALESCE(lose,0) AS lose, "
    "COALESCE(draw,0) AS draw, COALESCE(total,0) AS total FROM pWinRateView WHERE id = {};", userId));
  for (const auto &row : rows) {
    TitleModeProgress mode;
    mode.games = std::max<int64_t>(0,std::stoll(row.at("total")));
    mode.wins = std::max<int64_t>(0,std::stoll(row.at("win")));
    mode.losses = std::max<int64_t>(0,std::stoll(row.at("lose")));
    mode.draws = std::max<int64_t>(0,std::stoll(row.at("draw")));
    progress.modes.emplace(row.at("mode"),mode);
    progress.games += mode.games; progress.wins += mode.wins;
    progress.losses += mode.losses; progress.draws += mode.draws;
    progress.userName = row.at("name");
  }
  // Existing historical records already retain role within mode. Do not add these
  // totals to the account/mode aggregates again, or unrelated modes sharing roles.
  const auto roleRows = database().select(fmt::format(
    "SELECT mode, role, COALESCE(win,0) AS win, COALESCE(lose,0) AS lose, "
    "COALESCE(draw,0) AS draw FROM pWinRate WHERE id = {};", userId));
  for (const auto &row : roleRows) {
    if (row.at("mode").empty() || row.at("role").empty()) continue;
    TitleModeProgress role;
    role.wins = std::max<int64_t>(0, std::stoll(row.at("win")));
    role.losses = std::max<int64_t>(0, std::stoll(row.at("lose")));
    role.draws = std::max<int64_t>(0, std::stoll(row.at("draw")));
    role.games = role.wins + role.losses + role.draws;
    progress.modeRoles[row.at("mode")].emplace(row.at("role"), role);
  }
  if (progress.userName.empty()) {
    const auto user = database().select(fmt::format("SELECT name FROM userinfo WHERE id = {};",userId));
    if (!user.empty()) progress.userName = user[0].at("name");
  }
  const auto seconds = database().select(fmt::format(
    "SELECT COALESCE(totalGameTime, 0) AS seconds FROM usergameinfo WHERE id = {};", userId));
  if (!seconds.empty()) progress.playSeconds = std::max<int64_t>(0, std::stoll(seconds[0].at("seconds")));
  return progress;
}

size_t Server::reloadTitleRewards() {
  if (!m_titles->packagesInitialized()) m_titlePackages->initialize(config().titleAutoRewardsFile);
  else m_titlePackages->reload();
  const auto count = m_titleRewards->rules().size();
  spdlog::info("已重载启用的称号包，共 {} 条自动规则，自动发放状态：{}", count,
               m_titleRewards->enabled() ? "启用" : "关闭");
  return count;
}

bool Server::checkTitleRewards(int userId, bool preview) {
  if (userId <= 0 || !m_titleRewards->enabled()
      || std::ranges::find(config().disabledFeatures, std::string_view("PlayerTitles"))
        != config().disabledFeatures.end()) return false;
  try {
    const auto progress = titleProgress(userId);
    std::vector<AccountTitle> granted;
    if (preview) {
      for (const auto &rule : m_titleRewards->rules()) if (rule.enabled && rule.check.empty())
        spdlog::info("称号判断预览 {} | 账号 {} | {}",rule.title.id,userId,
                     rule.matches(progress) ? "达标" : "未达标");
    } else granted = m_titleRewards->evaluate(userId,progress);
    for (const auto &title : granted)
      spdlog::info("自动发放称号 {} | {}，账号 ID {}", title.id, title.title, userId);

    auto checks = m_titleRewards->customChecks(userId,preview);
    if (!checks.empty() && main_io_ctx) {
      if (!m_titlePredicateRunner) m_titlePredicateRunner = std::make_unique<TitlePredicateRunner>();
      const auto revision = m_titleRewards->generation();
      const std::weak_ptr<int> lifetime = m_titleCheckLifetime;
      auto *io = main_io_ctx;
      const bool queued = m_titlePredicateRunner->submit(userId,m_titleRewards->program(),progress,
        std::move(checks),[this,io,lifetime,userId,revision,preview](auto results) {
          asio::post(*io,[this,lifetime,userId,revision,preview,results=std::move(results)] {
            if (lifetime.expired()) return;
            if (revision!=m_titleRewards->generation() || !m_titleRewards->enabled()
                || std::ranges::find(config().disabledFeatures,std::string_view("PlayerTitles"))
                   != config().disabledFeatures.end()) return;
            try {
              if (database().select(fmt::format("SELECT id FROM userinfo WHERE id = {};",userId)).empty()) return;
              bool changed = false;
              for (const auto &result : results) {
                if (result.error) {
                  spdlog::warn("称号判断失败 {} | 账号 {} | {}",result.id,userId,result.reason);
                  continue;
                }
                if (preview) {
                  spdlog::info("称号判断预览 {} | 账号 {} | {} | {}",result.id,userId,
                               result.eligible ? "达标" : "未达标",result.reason);
                } else if (result.eligible) {
                  try {
                    if (m_titles->grantAutomatic(userId,result.id)) {
                      changed = true;
                      spdlog::info("自动发放称号 {}，账号 ID {}",result.id,userId);
                    }
                  } catch (const std::exception &e) {
                    spdlog::warn("自动称号保存失败 {} | 账号 {} | {}",result.id,userId,e.what());
                  }
                }
              }
              if (changed) {
                auto player = m_user_manager->findPlayer(userId).lock();
                if (player && player->isOnline()) player->sendTitleProfile();
              }
            } catch (const std::exception &e) {
              spdlog::warn("账号 {} 的异步称号结果处理失败：{}",userId,e.what());
            }
          });
        },preview);
      if (!queued) spdlog::warn("称号判断队列繁忙，账号 {} 下次登录或结算重试。",userId);
    }
    return !granted.empty();
  } catch (const std::exception &e) {
    spdlog::warn("账号 {} 的自动称号检查失败，下次登录或结算重试：{}", userId, e.what());
    return false;
  }
}

UserManager &Server::user_manager() const {
  return *m_user_manager;
}

RoomManager &Server::room_manager() const {
  return *m_room_manager;
}

TaskManager &Server::task_manager() const {
  return *m_task_manager;
}

Sqlite3 &Server::database() {
  return *db;
}

DbThread &Server::gameDatabase() {
  return *gamedb;
}

Shell &Server::shell() {
  return *m_shell;
}

void Server::sendEarlyPacket(ClientSocket &client, const std::string_view &type, const std::string_view &msg) {
  auto buf = Cbor::encodeArray({
    -2,
    Router::TYPE_NOTIFICATION | Router::SRC_SERVER | Router::DEST_CLIENT,
    type,
    msg,
  });
  client.send(std::make_shared<std::string>(buf));
}

RoomThread &Server::createThread() {
  // 奈何实力不足，只好ai生成，唉
  // 串行创建RoomThread。
  // 这把锁除了避免多个 Lua 子进程同时抢磁盘 IO，还隐含保证了两处非线程安全的
  // 初始化只在单一时刻发生，改动时务必留意：
  //   1. RoomThread 构造函数里的 static int nextThreadId 自增（非原子）；
  //   2. Server::instance() 的懒初始化（非线程安全）。
  // 目前 createThread 只由主线程（玩家进服）和预热线程调用，二者都经过此锁。
  std::lock_guard create_lock(m_create_mutex);
  auto thr = std::make_unique<RoomThread>(*main_io_ctx);
  auto id = thr->id();
  auto shared = std::shared_ptr<RoomThread>(std::move(thr));
  {
    std::lock_guard lock(m_threads_mutex);
    m_threads[id] = shared;
  }
  return *shared;
}

bool Server::canPrewarm() const {
  // 没有freekill-core不预创建 RoomThread 
  std::error_code ec;
  if (!std::filesystem::is_directory("packages/freekill-core", ec)) {
    return false;
  }
  return !PackMan::instance().listPackages().empty();
}

void Server::prewarmThreads(int count) {
  if (count <= 0) return;

  if (!canPrewarm()) {
    spdlog::info("[Prewarm] 核心包尚未就绪，跳过预热");
    return;
  }

  // 必须串行创建RoomThread
  m_prewarm_tasks.emplace_back(std::async(std::launch::async, [this, count] {
    for (int i = 0; i < count; i++) {
      if (m_shutting_down.load()) return;

      const auto t0 = std::chrono::steady_clock::now();
      try {
        createThread();
      } catch (const std::exception &e) {
        // 预热只是优化，失败不影响服务端正常提供连接
        spdlog::error("[Prewarm] 预热线程失败，跳过预热: {}", e.what());
        return;
      }
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
      spdlog::info("[Prewarm] 预热完成第 {}/{} 个 RoomThread，耗时 {} ms", i + 1, count, ms);
    }
    spdlog::info("[Prewarm] 全部 {} 个 RoomThread 预热完毕", count);
  }));
}

void Server::removeThread(int threadId) {
  std::lock_guard lock(m_threads_mutex);
  m_threads.erase(threadId);
}

std::weak_ptr<RoomThread> Server::getThread(int threadId) {
  std::lock_guard lock(m_threads_mutex);
  auto it = m_threads.find(threadId);
  if (it == m_threads.end()) return {};
  return it->second;
}

RoomThread &Server::getAvailableThread() {
  // 先取出shared_ptr再解锁
  std::shared_ptr<RoomThread> found;
  {
    std::lock_guard lock(m_threads_mutex);
    for (const auto &it : m_threads) {
      auto &thr = it.second;
      if (thr->isOutdated()) continue;
      if (thr->isFull()) continue;
      found = thr;
      break;
    }
  }

  if (!found) {
    return createThread();
  }
  return *found;
}

std::vector<std::shared_ptr<RoomThread>> Server::getThreads() const {
  std::lock_guard lock(m_threads_mutex);
  std::vector<std::shared_ptr<RoomThread>> ret;
  ret.reserve(m_threads.size());
  for (const auto &it : m_threads) {
    ret.push_back(it.second);
  }
  return ret;
}

void Server::broadcast(const std::string_view &command, const std::string_view &jsonData) {
  for (auto &[_, p] : user_manager().getPlayers()) {
    p->doNotify(command, jsonData);
  }
}

void Server::broadcastPackCatalog() {
  auto &conf = config();
  if (conf.packSyncMode != "required") return;
  auto cbor = PackMan::instance().clientCatalogCbor(conf.hiddenPacks, conf.requiredPacks);
  for (auto &[_, p] : user_manager().getPlayers()) {
    if (p && p->isOnline() && p->isPackManifestKnown()) {
      p->doNotify("PackCatalog", cbor);
    }
  }
}

void ServerConfig::loadConf(const char* jsonStr) {
  json root;

  try {
    root = nlohmann::json::parse(jsonStr);
  } catch (const std::exception& e) {
    spdlog::error("JSON parse error: {}", e.what());
    return;
  }

  auto loadStrVec = [&](auto& dst, const char* key) {
    if (root.contains(key) && root[key].is_array()) {
      dst.clear();
      for (auto& v : root[key]) if (v.is_string()) dst.push_back(v.get<std::string>());
    }
  };

  loadStrVec(banWords, "banWords");
  loadStrVec(hiddenPacks, "hiddenPacks");
  loadStrVec(disabledFeatures, "disabledFeatures");
  loadStrVec(requiredPacks, "requiredPacks");

  packSyncMode = root.value("packSyncMode", packSyncMode);
  if (packSyncMode != "all" && packSyncMode != "required") {
    spdlog::warn("Unknown packSyncMode '{}', falling back to 'all'", packSyncMode);
    packSyncMode = "all";
  }

  description         = root.value("description", description);
  iconUrl             = root.value("iconUrl", iconUrl);
  capacity            = root.value("capacity", capacity);
  tempBanTime         = root.value("tempBanTime", tempBanTime);
  motd                = root.value("motd", motd);
  roomCountPerThread  = root.value("roomCountPerThread", roomCountPerThread);
  maxPlayersPerDevice = root.value("maxPlayersPerDevice", maxPlayersPerDevice);
  prewarmThreads      = std::max(0, root.value("prewarmThreads", prewarmThreads));
  enableWhitelist     = root.value("enableWhitelist", enableWhitelist);
  titleAutoRewardsFile = root.value("titleAutoRewardsFile", titleAutoRewardsFile);

  // 兼容一下之前的配置信息
  if (root.value("enableBots", true) == false &&
    std::ranges::find(disabledFeatures, std::string_view("AddRobot")) == disabledFeatures.end())
    disabledFeatures.push_back("AddRobot");

  if (root.value("enableChangeRoom", true) == false &&
    std::ranges::find(disabledFeatures, std::string_view("ChangeRoom")) == disabledFeatures.end())
    disabledFeatures.push_back("ChangeRoom");
}

void Server::reloadConfig() {
  std::string jsonStr = "{}";

  std::ifstream file("freekill.server.config.json", std::ios::binary);
  if (file.is_open()) {
    file.seekg(0, std::ios::end);
    size_t size = file.tellg();
    jsonStr.resize(size);
    file.seekg(0, std::ios::beg);
    file.read(&jsonStr[0], size);
    file.close();
  }

  m_config = std::make_unique<ServerConfig>();
  m_config->loadConf(jsonStr.c_str());
}

const ServerConfig &Server::config() const { return *m_config; }

bool Server::checkBanWord(const std::string_view &str) {
  auto arr = m_config->banWords;
  for (auto &s : arr) {
    if (str.find(s) != std::string_view::npos) {
      return false;
    }
  }
  return true;
}

void Server::temporarilyBan(int playerId) {
  auto player = m_user_manager->findPlayer(playerId).lock();
  if (!player) return;

  auto socket = player->getRouter().getSocket();
  std::string addr;
  if (!socket) {
    static constexpr const char *sql_find =
      "SELECT lastLoginIp FROM userinfo WHERE id={};";
    auto result = db->select(fmt::format(sql_find, playerId));
    if (result.empty())
      return;

    auto obj = result[0];
    addr = obj["lastLoginIp"];
  } else {
    addr = socket->peerAddress();
  }
  temp_banlist.push_back(addr);

  auto time = m_config->tempBanTime;
  using namespace std::chrono;
  auto timer = std::make_shared<asio::steady_timer>(*main_io_ctx, seconds(time * 60));
  // Server不会析构，先不weak
  timer->async_wait([this, addr, timer](const std::error_code& ec){
    if (!ec) {
      auto it = std::ranges::find(temp_banlist, addr);
      if (it != temp_banlist.end())
        temp_banlist.erase(it);
    } else {
      spdlog::error("error in tempBan timer: {}", ec.message());
    }
  });
  player->emitKicked();
  spdlog::info("Temp banned {} for {} minute(s).", player->getScreenName(), time);
}

bool Server::isTempBanned(const std::string_view &addr) const {
  return (std::ranges::find(temp_banlist, addr) != temp_banlist.end());
}

int Server::isMuted(int playerId) const {
  auto result = db->select(fmt::format("SELECT expireAt, type FROM tempmute WHERE uid={};", playerId));
  if (result.empty())
    return 0; // 0为未被禁言

  auto obj = result[0];
  auto expireAt = std::stoll(obj["expireAt"]);
  auto now = std::chrono::duration_cast<std::chrono::seconds>(
    std::chrono::system_clock::now().time_since_epoch()).count();

  if (now > expireAt) {
    db->exec(fmt::format("DELETE FROM tempmute WHERE uid={};", playerId));
    return 0;
  }

  return 1; // 1为完全禁言
}

nlohmann::json Server::getOnlinePlayersJson(int excludeConnId, int excludeRoomId) const {
  nlohmann::json arr = nlohmann::json::array();
  for (const auto &[connId, p] : m_user_manager->getPlayers()) {
    if (!p->isOnline() || connId == excludeConnId) continue;
    auto room = p->getRoom().lock();
    int rid = room ? room->getId() : 0;
    if (excludeRoomId > 0 && rid == excludeRoomId) continue;
    arr.push_back({ p->getId(), connId, p->getScreenName(), p->getAvatar(), rid });
  }
  return arr;
}

void Server::beginTransaction() {
  transaction_mutex.lock();
  db->exec("BEGIN;");
}

void Server::endTransaction() {
  db->exec("COMMIT;");
  transaction_mutex.unlock();
}

const std::string &Server::getMd5() const {
  return md5;
}

void Server::refreshMd5() {
  if (!main_io_ctx) {
    return _refreshMd5();
  }
  asio::dispatch(*main_io_ctx, [this] { _refreshMd5(); });
}

void Server::_refreshMd5() {
  md5 = calcFileMD5();

  PackMan::instance().clearMetadata();
  PackMan::instance().refreshSummary();

  // 启动时若因核心包未安装而跳过了预热，或扩展包刚更新需要重建元信息，在这里补上。
  if (main_io_ctx && !m_shutting_down.load()) {
    const int desiredPrewarm = config().prewarmThreads > 0
      ? config().prewarmThreads
      : (config().packSyncMode == "required" ? 1 : 0);
    if (m_prewarm_tasks.empty() && desiredPrewarm > 0) {
      prewarmThreads(desiredPrewarm);
    } else if (config().packSyncMode == "required" && !PackMan::instance().hasMetadata() && canPrewarm()) {
      prewarmThreads(1);
    }
  }

  auto &rm = room_manager();
  for (auto &[_, room] : rm.getRooms()) {
    if (!room->isOutdated()) continue;

    if (!room->isStarted()) {
      for (auto pConnId : room->getPlayers()) {
        auto p = m_user_manager->findPlayerByConnId(pConnId).lock();
        if (p) p->emitKicked();
        // _checkAbandon无论如何都会通过asio::post延迟进行的
      }
    } else {
      // const char * 会给末尾加0 手造二进制数据的话必须考虑
      using namespace std::string_view_literals;
      static constexpr const auto log =
        "\xA2"                      // map(2)
        "\x44" "type"               // key(0) : bytes(4)
        "\x4D" "#RoomOutdated"      // value(0) : bytes(13)
        "\x45" "toast"              // key(1) : bytes(5)
        "\xF5"sv;                   // value(1): true
      room->broadcast("GameLog", log);
    }
  }

  std::vector<int> to_rm;
  {
    std::lock_guard lock(m_threads_mutex);
    for (auto &[id, thread] : m_threads) {
      if (thread->isOutdated() && thread->getRefCount() == 0)
        to_rm.push_back(id);
    }
  }
  for (auto id : to_rm) {
    removeThread(id);
  }

  std::vector<int> to_kick;
  for (auto &[pConnId, _] : rm.lobby().lock()->getPlayers()) {
    to_kick.push_back(pConnId);
  }
  for (auto pConnId : to_kick) {
    auto p = m_user_manager->findPlayerByConnId(pConnId).lock();
    if (p) p->emitKicked();
  }
}

int64_t Server::getUptime() const {
  using namespace std::chrono;
  auto now =
    duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();

  return now - start_timestamp;
}

bool Server::nameIsInWhiteList(const std::string_view &name) const {
  if (!m_config->enableWhitelist) return true;
  auto obj = db->select(fmt::format(
    "SELECT name FROM whitelist WHERE name='{}';", name));
  return !obj.empty();
}
