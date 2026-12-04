// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "c-wrapper.h"

#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct git_repository;

struct PackInfo {
  std::string name;
  std::string url;
  std::string hash;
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

  // 所有已启用包的元信息（服务器通过玩家可见的下载来源）
  std::vector<PackInfo> catalog() const;
  std::optional<PackInfo> findPack(const std::string &name) const;
  // 按名字挑出已安装的包
  std::vector<PackInfo> packsFor(const std::vector<std::string> &names) const;
  // 下发给客户端的包目录 CBOR，过滤掉内置包和 hiddenPacks
  std::string clientCatalogCbor(const std::vector<std::string> &hiddenPacks) const;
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

  std::unique_ptr<Sqlite3> db;
  std::vector<std::string> disabled_packs;

  mutable std::mutex m_mutex;
  std::vector<PackInfo> m_catalog;
  std::string m_summary;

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
