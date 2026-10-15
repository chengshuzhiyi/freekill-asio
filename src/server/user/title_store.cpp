// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_store.h"
#include <sqlite3.h>
#include <algorithm>
#include <stdexcept>

namespace {
bool validCode(const std::string &code) {
  if (code.empty() || code.size() > 64) return false;
  return std::all_of(code.begin(), code.end(), [](unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
      || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
  });
}

class Statement {
public:
  Statement(sqlite3 *db, const char *sql) : database(db) {
    if (sqlite3_prepare_v2(db, sql, -1, &value, nullptr) != SQLITE_OK)
      throw std::runtime_error(sqlite3_errmsg(db));
  }
  ~Statement() { sqlite3_finalize(value); }
  Statement(const Statement &) = delete;
  Statement &operator=(const Statement &) = delete;
  void bind(int index, int number) {
    if (sqlite3_bind_int(value, index, number) != SQLITE_OK)
      throw std::runtime_error(sqlite3_errmsg(database));
  }
  void bind(int index, const std::string &text) {
    if (sqlite3_bind_text(value, index, text.data(), static_cast<int>(text.size()), SQLITE_TRANSIENT) != SQLITE_OK)
      throw std::runtime_error(sqlite3_errmsg(database));
  }
  bool row() {
    int result = sqlite3_step(value);
    if (result == SQLITE_ROW) return true;
    if (result == SQLITE_DONE) return false;
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  std::string text(int column) {
    const auto *data = sqlite3_column_text(value, column);
    return data ? std::string(reinterpret_cast<const char *>(data), sqlite3_column_bytes(value, column)) : "";
  }
private:
  sqlite3 *database;
  sqlite3_stmt *value = nullptr;
};

void execute(sqlite3 *db, const char *sql) {
  if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg(db));
}
}

TitleStore::TitleStore(const char *filename) {
  if (sqlite3_open(filename, &db) != SQLITE_OK) {
    const std::string error = sqlite3_errmsg(db);
    sqlite3_close(db);
    db = nullptr;
    throw std::runtime_error(error);
  }
  try {
    sqlite3_busy_timeout(db, 3000);
    execute(db, R"(
      PRAGMA foreign_keys = ON;
      CREATE TABLE IF NOT EXISTS title_catalog (
        id TEXT PRIMARY KEY,
        title TEXT NOT NULL,
        style TEXT NOT NULL
      );
      CREATE TABLE IF NOT EXISTS owned_titles (
        user_id INTEGER NOT NULL CHECK (user_id > 0),
        title_id TEXT NOT NULL REFERENCES title_catalog(id) ON DELETE CASCADE,
        PRIMARY KEY (user_id, title_id)
      );
      CREATE TABLE IF NOT EXISTS equipped_titles (
        user_id INTEGER PRIMARY KEY,
        title_id TEXT NOT NULL,
        FOREIGN KEY (user_id, title_id) REFERENCES owned_titles(user_id, title_id) ON DELETE CASCADE
      );
      CREATE TABLE IF NOT EXISTS automatic_title_awards (
        user_id INTEGER NOT NULL CHECK (user_id > 0),
        title_id TEXT NOT NULL REFERENCES title_catalog(id) ON DELETE CASCADE,
        PRIMARY KEY (user_id, title_id)
      );
    )");
  } catch (...) {
    sqlite3_close(db);
    db = nullptr;
    throw;
  }
}

TitleStore::~TitleStore() { sqlite3_close(db); }

TitleProfile TitleStore::profile(int userId) {
  std::lock_guard<std::mutex> lock(mutex);
  TitleProfile result;
  if (userId <= 0) return result;
  Statement owned(db, R"(
    SELECT c.id, c.title, c.style FROM owned_titles o
    JOIN title_catalog c ON c.id = o.title_id WHERE o.user_id = ? AND substr(c.id, 1, 5) <> 'test_' ORDER BY c.id
  )");
  owned.bind(1, userId);
  while (owned.row()) result.owned.push_back({owned.text(0), owned.text(1), owned.text(2)});
  Statement equipped(db, R"(
    SELECT c.id, c.title, c.style FROM equipped_titles e
    JOIN owned_titles o ON o.user_id = e.user_id AND o.title_id = e.title_id
    JOIN title_catalog c ON c.id = e.title_id WHERE e.user_id = ? AND substr(c.id, 1, 5) <> 'test_'
  )");
  equipped.bind(1, userId);
  if (equipped.row()) result.equipped = {equipped.text(0), equipped.text(1), equipped.text(2)};
  return result;
}

bool TitleStore::equip(int userId, const std::string &titleId) {
  std::lock_guard<std::mutex> lock(mutex);
  if (userId <= 0 || titleId.size() > 64 || titleId.rfind("test_", 0) == 0) return false;
  execute(db, "BEGIN IMMEDIATE");
  try {
    if (titleId.empty()) {
      Statement clear(db, "DELETE FROM equipped_titles WHERE user_id = ?");
      clear.bind(1, userId);
      clear.row();
    } else {
      bool allowed;
      {
        Statement ownership(db, "SELECT 1 FROM owned_titles WHERE user_id = ? AND title_id = ?");
        ownership.bind(1, userId);
        ownership.bind(2, titleId);
        allowed = ownership.row();
      }
      if (!allowed) {
        execute(db, "ROLLBACK");
        return false;
      }
      Statement save(db, R"(
        INSERT INTO equipped_titles (user_id, title_id) VALUES (?, ?)
        ON CONFLICT (user_id) DO UPDATE SET title_id = excluded.title_id
      )");
      save.bind(1, userId);
      save.bind(2, titleId);
      save.row();
    }
    execute(db, "COMMIT");
    return true;
  } catch (...) {
    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    throw;
  }
}

std::vector<AccountTitle> TitleStore::catalog() {
  std::lock_guard<std::mutex> lock(mutex);
  std::vector<AccountTitle> result;
  Statement query(db, "SELECT id, title, style FROM title_catalog WHERE substr(id, 1, 5) <> 'test_' ORDER BY id");
  while (query.row()) result.push_back({query.text(0), query.text(1), query.text(2)});
  return result;
}

bool TitleStore::validTitle(const AccountTitle &title) {
  return validCode(title.id) && title.id.rfind("test_", 0) != 0 && validCode(title.style)
      && !title.title.empty() && title.title.size() <= 96
      && !std::any_of(title.title.begin(), title.title.end(), [](unsigned char c) {
        return c < 0x20 || c == 0x7f;
      });
}

bool TitleStore::upsertTitle(const AccountTitle &title) {
  return upsertTitles({title});
}

bool TitleStore::upsertTitles(const std::vector<AccountTitle> &titles) {
  if (std::any_of(titles.begin(), titles.end(), [](const AccountTitle &title) {
        return !validTitle(title);
      })) return false;
  std::lock_guard<std::mutex> lock(mutex);
  // UPSERT preserves ownership and equipment; REPLACE would trigger cascading deletes.
  execute(db, "BEGIN IMMEDIATE");
  try {
    for (const auto &title : titles) {
      Statement save(db, R"(
        INSERT INTO title_catalog (id, title, style) VALUES (?, ?, ?)
        ON CONFLICT (id) DO UPDATE SET title = excluded.title, style = excluded.style
      )");
      save.bind(1, title.id);
      save.bind(2, title.title);
      save.bind(3, title.style);
      save.row();
    }
    execute(db, "COMMIT");
  } catch (...) {
    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    throw;
  }
  return true;
}

bool TitleStore::grantAutomatic(int userId, const std::string &titleId) {
  if (userId <= 0 || !validCode(titleId) || titleId.rfind("test_", 0) == 0) return false;
  std::lock_guard<std::mutex> lock(mutex);
  execute(db, "BEGIN IMMEDIATE");
  try {
    {
      Statement exists(db, "SELECT 1 FROM title_catalog WHERE id = ?");
      exists.bind(1, titleId);
      if (!exists.row()) {
        execute(db, "ROLLBACK");
        return false;
      }
    }
    Statement claim(db, R"(
      INSERT INTO automatic_title_awards (user_id, title_id) VALUES (?, ?)
      ON CONFLICT (user_id, title_id) DO NOTHING
    )");
    claim.bind(1, userId);
    claim.bind(2, titleId);
    claim.row();
    if (sqlite3_changes(db) == 0) {
      execute(db, "COMMIT");
      return false;
    }
    Statement owned(db, R"(
      INSERT INTO owned_titles (user_id, title_id) VALUES (?, ?)
      ON CONFLICT (user_id, title_id) DO NOTHING
    )");
    owned.bind(1, userId);
    owned.bind(2, titleId);
    owned.row();
    const bool added = sqlite3_changes(db) != 0;
    execute(db, "COMMIT");
    return added;
  } catch (...) {
    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    throw;
  }
}

bool TitleStore::grant(const std::vector<int> &userIds, const std::string &titleId) {
  return changeOwnership(userIds, titleId, true);
}

bool TitleStore::revoke(const std::vector<int> &userIds, const std::string &titleId) {
  return changeOwnership(userIds, titleId, false);
}

bool TitleStore::changeOwnership(const std::vector<int> &userIds, const std::string &titleId, bool granting) {
  if (!validCode(titleId) || titleId.rfind("test_", 0) == 0 || userIds.empty()
      || std::any_of(userIds.begin(), userIds.end(), [](int id) { return id <= 0; })) return false;
  std::lock_guard<std::mutex> lock(mutex);
  execute(db, "BEGIN IMMEDIATE");
  try {
    {
      Statement exists(db, "SELECT 1 FROM title_catalog WHERE id = ?");
      exists.bind(1, titleId);
      if (!exists.row()) {
        execute(db, "ROLLBACK");
        return false;
      }
    }
    for (int userId : userIds) {
      Statement change(db, granting
        ? "INSERT INTO owned_titles (user_id, title_id) VALUES (?, ?) ON CONFLICT (user_id, title_id) DO NOTHING"
        : "DELETE FROM owned_titles WHERE user_id = ? AND title_id = ?");
      change.bind(1, userId);
      change.bind(2, titleId);
      change.row();
      // An explicit admin revoke must not be undone by the next automatic check.
      if (!granting) {
        Statement suppress(db, R"(
          INSERT INTO automatic_title_awards (user_id, title_id) VALUES (?, ?)
          ON CONFLICT (user_id, title_id) DO NOTHING
        )");
        suppress.bind(1, userId);
        suppress.bind(2, titleId);
        suppress.row();
      }
    }
    execute(db, "COMMIT");
    return true;
  } catch (...) {
    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    throw;
  }
}
