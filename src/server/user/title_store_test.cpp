#include "title_store.h"
#include "server/admin/title_command.h"
#include <sqlite3.h>
#include <cassert>
#include <iostream>
#include <string>
#include <stdexcept>
#include <thread>

static void exec(const char *path, const char *sql) {
  sqlite3 *db = nullptr;
  assert(sqlite3_open(path, &db) == SQLITE_OK);
  assert(sqlite3_exec(db, "PRAGMA foreign_keys = ON", nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(db) == SQLITE_OK);
}
static int count(const char *path, const char *sql) {
  sqlite3 *db = nullptr;
  sqlite3_stmt *stmt = nullptr;
  assert(sqlite3_open(path, &db) == SQLITE_OK);
  assert(sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK);
  assert(sqlite3_step(stmt) == SQLITE_ROW);
  int result = sqlite3_column_int(stmt, 0);
  sqlite3_finalize(stmt);
  assert(sqlite3_close(db) == SQLITE_OK);
  return result;
}

int main(int argc, char **argv) {
  assert(argc == 2);
  const char *path = argv[1];
  {
    TitleStore store(path);
    assert(count(path, "SELECT COUNT(*) FROM title_catalog") == 0);
    assert(store.profile(1).owned.empty());
    assert(store.profile(1).equipped.id.empty());
    assert(!store.equip(1, "test_123"));
    assert(!store.equip(-1, ""));
    exec(path, "INSERT INTO title_catalog VALUES ('rem_supporter', '蕾姆守护者', 'player_titles.gold');");
    assert(store.profile(1).owned.empty()); // Catalog registration never grants ownership.
    // Preserve development data, but never expose or equip it in production.
    exec(path, "INSERT INTO title_catalog VALUES ('test_123', '测试123', 'player_titles.orange');"
               "INSERT INTO owned_titles VALUES (1, 'test_123');"
               "INSERT INTO equipped_titles VALUES (1, 'test_123');");
    assert(store.profile(1).owned.empty());
    assert(store.profile(1).equipped.id.empty());
    assert(!store.equip(1, "test_123"));
    assert(count(path, "SELECT COUNT(*) FROM owned_titles WHERE title_id = 'test_123'") == 1);
    exec(path, "INSERT INTO owned_titles VALUES (1, 'rem_supporter');");
    assert(store.equip(1, "rem_supporter"));
    auto profile = store.profile(1);
    assert(profile.owned.size() == 1);
    assert(profile.equipped.title == "蕾姆守护者");
    assert(profile.equipped.style == "player_titles.gold");
    assert(!store.equip(2, "rem_supporter"));
    assert(!store.equip(1, "'; DELETE FROM owned_titles; --"));
    assert(!store.equip(1, std::string(65, 'x')));
    assert(store.profile(1).equipped.id == "rem_supporter");
  }
  {
    TitleStore store(path);
    assert(store.profile(1).equipped.id == "rem_supporter");
    exec(path, "UPDATE title_catalog SET style = 'custom.unknown' WHERE id = 'rem_supporter';");
    assert(store.profile(1).equipped.style == "custom.unknown");
    assert(store.equip(1, ""));
    assert(store.profile(1).equipped.id.empty());
    assert(store.profile(1).owned.size() == 1);
    assert(store.equip(1, "rem_supporter"));
    exec(path, "DELETE FROM owned_titles WHERE user_id = 1 AND title_id = 'rem_supporter';");
    assert(store.profile(1).owned.empty());
    assert(store.profile(1).equipped.id.empty());
    assert(count(path, "SELECT COUNT(*) FROM owned_titles WHERE title_id = 'test_123'") == 1);
  }
  {
    TitleStore store(path);
    assert(store.catalog().size() == 1); // Legacy test definitions stay hidden.
    assert(store.upsertTitle({"rem_guardian", "蕾姆的守护者", "player_titles.starlight"}));
    assert(store.profile(2).owned.empty()); // Add never grants or equips.
    assert(!store.upsertTitle({"test_demo", "测试", "player_titles.gold"}));
    assert(!store.upsertTitle({"bad'id", "称号", "player_titles.gold"}));
    assert(!store.upsertTitle({"rem_bad", "称号", "../path.qml"}));
    assert(!store.upsertTitle({"rem_bad", std::string(97, 'x'), "player_titles.gold"}));
    assert(!store.upsertTitle({"rem_bad", "line\nbreak", "player_titles.gold"}));
    assert(!store.upsertTitle({"rem_bad", "", "player_titles.gold"}));
    assert(!store.grant({2}, "test_123"));
    assert(!store.grant({2}, "unregistered"));
    assert(!store.grant({2, 0}, "rem_guardian"));
    assert(store.profile(2).owned.empty());
    assert(store.grant({2, 3}, "rem_guardian"));
    assert(store.grant({2, 2}, "rem_guardian")); // Idempotent batch grants.
    assert(store.profile(2).owned.size() == 1);
    assert(store.profile(2).equipped.id.empty());
    assert(store.equip(2, "rem_guardian"));
    assert(store.equip(3, "rem_guardian"));
    assert(store.upsertTitle({"rem_guardian", "守护者's 光", "player_titles.frost"}));
    assert(store.profile(2).equipped.title == "守护者's 光");
    assert(store.profile(2).equipped.style == "player_titles.frost");
    assert(store.profile(2).owned.size() == 1); // UPSERT must not cascade-delete grants.
    assert(store.revoke({2}, "rem_guardian"));
    assert(store.profile(2).owned.empty());
    assert(store.profile(2).equipped.id.empty());
    assert(store.profile(3).equipped.id == "rem_guardian");
    assert(store.revoke({2}, "rem_guardian"));
    // A failure midway through a batch must roll back all new grants.
    exec(path, "CREATE TRIGGER fail_grant BEFORE INSERT ON owned_titles WHEN NEW.user_id = 13 "
               "BEGIN SELECT RAISE(ABORT, 'controlled rollback test'); END;");
    bool rolledBack = false;
    try { store.grant({12, 13}, "rem_guardian"); }
    catch (const std::runtime_error &) { rolledBack = true; }
    assert(rolledBack);
    assert(store.profile(12).owned.empty());
    assert(store.profile(13).owned.empty());
    exec(path, "DROP TRIGGER fail_grant;");
    // Admin mutations and player equipment must not interleave SQLite transactions.
    std::thread admin([&] {
      for (int i = 0; i < 100; ++i) {
        assert(store.grant({2}, "rem_guardian"));
        assert(store.revoke({2}, "rem_guardian"));
      }
    });
    std::thread player([&] {
      for (int i = 0; i < 100; ++i) {
        assert(store.equip(3, "rem_guardian"));
        assert(store.profile(3).equipped.id == "rem_guardian");
      }
    });
    admin.join();
    player.join();
    assert(store.profile(2).owned.empty());
  }
  {
    TitleStore store(path);
    assert(store.profile(3).equipped.style == "player_titles.frost");
    using Op = TitleAdminCommand::Operation;
    assert(parseTitleCommand({}).operation == Op::Help);
    assert(parseTitleCommand({"help"}).operation == Op::Help);
    assert(parseTitleCommand({"list"}).operation == Op::List);
    auto add = parseTitleCommand({"add", "rem_guardian", "player_titles.gold", "蕾姆", "守护者"});
    assert(add.operation == Op::Add && add.title.title == "蕾姆 守护者");
    assert(add.title.id == "rem_guardian" && add.title.style == "player_titles.gold");
    auto grant = parseTitleCommand({"grant", "rem_guardian", "玩家一", "玩家二"});
    assert(grant.operation == Op::Grant && grant.accounts.size() == 2);
    assert(grant.title.id == "rem_guardian" && grant.accounts[1] == "玩家二");
    assert(parseTitleCommand({"rm", "rem_guardian", "玩家一"}).operation == Op::Revoke);
    assert(parseTitleCommand({"revoke", "rem_guardian", "玩家一"}).operation == Op::Revoke);
    assert(parseTitleCommand({"show", "玩家一"}).operation == Op::Show);
    for (const auto &args : std::vector<std::vector<std::string>>{
         {"add", "id", "style"}, {"grant", "id"}, {"revoke"},
         {"show"}, {"list", "extra"}, {"unknown"}}) {
      bool rejected = false;
      try { parseTitleCommand(args); }
      catch (const std::invalid_argument &) { rejected = true; }
      assert(rejected);
    }
    for (auto usage : {"title add", "title grant", "title revoke", "title list", "title show"})
      assert(titleCommandHelp().find(usage) != std::string_view::npos);
  }
  std::cout << "PASS: production/test isolation, authorized equipment, catalog UPSERT, batch grant/revoke, cascade cleanup, rollback, persistence, concurrent admin/player access, CLI parsing and help\n";
}
