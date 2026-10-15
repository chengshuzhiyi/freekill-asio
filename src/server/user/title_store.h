// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <mutex>
#include <string>
#include <vector>

struct sqlite3;
struct AccountTitle {
  std::string id;
  std::string title;
  std::string style;
};
struct TitleProfile {
  std::vector<AccountTitle> owned;
  AccountTitle equipped;
};

class TitleStore {
public:
  explicit TitleStore(const char *filename);
  ~TitleStore();
  TitleStore(const TitleStore &) = delete;
  TitleStore &operator=(const TitleStore &) = delete;
  TitleProfile profile(int userId);
  bool equip(int userId, const std::string &titleId);
  std::vector<AccountTitle> catalog();
  static bool validTitle(const AccountTitle &title);
  bool upsertTitle(const AccountTitle &title);
  bool upsertTitles(const std::vector<AccountTitle> &titles);
  bool grantAutomatic(int userId, const std::string &titleId);
  bool grant(const std::vector<int> &userIds, const std::string &titleId);
  bool revoke(const std::vector<int> &userIds, const std::string &titleId);
private:
  bool changeOwnership(const std::vector<int> &userIds, const std::string &titleId, bool granting);
  std::mutex mutex;
  sqlite3 *db = nullptr;
};
