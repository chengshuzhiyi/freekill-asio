// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "c-wrapper.h"

#include <nlohmann/json.hpp>

#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct git_repository;

struct PackInfo {
  std::string name;
  std::string url;
  std::string hash;
};

struct SubPackMeta {
  std::string name;
  std::string label;
  std::string labelEn;
  std::string type; // "general" | "card" | "special" | "ui" | "skin"
  int generalCount = 0;
  int cardCount = 0;
};

struct ModeMeta {
  std::string name;
  std::string label;
  std::string labelEn;
  std::string gameName;
  int minPlayer = 1;
  int maxPlayer = 10;
  std::vector<int> playerNums;
};

struct ExtMeta {
  std::string name;
  std::string label;
  std::string labelEn;
  std::vector<std::string> boardGames;
  std::vector<std::string> deps;
  bool hasCardPack = false;
  int cardPackOrder = -1;
  bool hasGlobalSkills = false;
  std::vector<SubPackMeta> packages;
  std::vector<ModeMeta> modes;
};

class PackMan {

public:
  static PackMan &instance();
  static void destroy();
  PackMan(PackMan &) = delete;
  PackMan(PackMan &&) = delete;
  ~PackMan();

  std::vector<std::string> &getDisabledPacks();
  std::string summary() const;
  void refreshSummary();

  // 从 Lua 侧加载的扩展包完整元信息（子包、模式、武将/卡牌统计、依赖与卡牌包次序）
  void setMetadataFromJson(const std::string &jsonStr);
  bool hasMetadata() const;
  void clearMetadata();

  // 所有已启用包的元信息（服务器通过玩家可见的下载来源）
  std::vector<PackInfo> catalog() const;
  std::optional<PackInfo> findPack(const std::string &name) const;
  // 按名字挑出已安装的包
  std::vector<PackInfo> packsFor(const std::vector<std::string> &names) const;
  // 下发给客户端的包目录 CBOR，过滤掉内置包和 hiddenPacks，附带可读元信息
  std::string clientCatalogCbor(const std::vector<std::string> &hiddenPacks,
                                const std::vector<std::string> &requiredPacks = {}) const;
  // 精准计算指定房间（模式 + disabledPack）所需的服务端扩展包清单
  std::vector<PackInfo> requiredPacksForRoom(
      const std::string &gameMode,
      const std::set<std::string> &roomDisabledPacks,
      const std::vector<std::string> &hiddenPacks,
      const std::vector<std::string> &requiredPacks) const;
  // 将单个包转为附带可读元信息的 JSON（用于 MissingPacks 等）
  nlohmann::json packEntryJson(const PackInfo &info,
                               bool outdated = false,
                               bool isRequired = false) const;
  /*
  // server用不到loadSummary，但还是先留着
  void loadSummary(const QString &, bool useThread = false);
  */
  int downloadNewPack(const char *url);
  void enablePack(const char *pack);
  void disablePack(const char *pack);
  int updatePack(const char *pack, const char *hash);
  int upgradePack(const char *pack);
  void removePack(const char *pack);
  Sqlite3::QueryResult listPackages();

  void forceCheckoutMaster(const char *pack);

  // 从数据库读取所有包。将repo的实际HEAD写入到db
  // 适用于自己手动git pull包后使用
  void syncCommitHashToDatabase();

private:
  PackMan();

  nlohmann::json packEntryJsonLocked(const PackInfo &info,
                                     bool outdated,
                                     bool isRequired) const;

  std::unique_ptr<Sqlite3> db;
  std::vector<std::string> disabled_packs;

  mutable std::mutex m_mutex;
  std::vector<PackInfo> m_catalog;
  std::string m_summary;

  bool m_hasMetadata = false;
  std::map<std::string, ExtMeta> m_extensions;
  std::map<std::string, std::string> m_pkgToExt;
  std::map<std::string, std::string> m_modeToExt;
  std::map<std::string, std::string> m_modeToBoardGame;
  std::map<std::string, std::set<std::string>> m_boardGameToExts;
  std::map<std::string, std::set<std::string>> m_modeDisabledPkgs;
  std::vector<std::string> m_cardPackExtsOrdered;

  struct GitRepo;

  int open(const char *name, GitRepo &repo);
  int clone(const char *url, GitRepo &repo);
  int pull(git_repository *repo);
  int checkout(git_repository *repo, const char *hash);
  int checkout_branch(git_repository *repo, const char *branch);
  int status(git_repository *repo); // return 1 if the workdir is modified
  std::string head(git_repository *repo); // get commit hash of HEAD
  std::string generate_changelog(git_repository *repo, const char *commit_range);
};
