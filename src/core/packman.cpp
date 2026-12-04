// SPDX-License-Identifier: GPL-3.0-or-later

#include <git2.h>
#include <git2/errors.h>
#include <algorithm>
#include <queue>
#include <set>
#include <string>
#include "core/packman.h"
#include "core/c-wrapper.h"

#include <nlohmann/json.hpp>
using json = nlohmann::json;

static std::unique_ptr<PackMan> pacman_instance = nullptr;

PackMan &PackMan::instance() {
  if (!pacman_instance) {
    pacman_instance = std::unique_ptr<PackMan>(new PackMan);

#ifdef FK_EMBEDDED
    // 静态编译版中，需要手动打包certs文件，过老的系统里面的证书不太可靠
    git_libgit2_opts(GIT_OPT_SET_SSL_CERT_LOCATIONS, NULL, "./certs");
#endif
  }

  return *pacman_instance;
}

void PackMan::destroy() {
  // spdlog::debug("[MEMORY] pacman_instance destructed");
  pacman_instance = nullptr;
}

PackMan::PackMan() {
  git_libgit2_init();
  db = std::make_unique<Sqlite3>("./packages/packages.db", "./packages/init.sql");

  for (auto &obj : db->select("SELECT name, enabled FROM packages;")) {
    auto pack = obj["name"];
    auto enabled = obj["enabled"] == "1";

    if (!enabled) {
      disabled_packs.push_back(pack);
    }
  }
}

PackMan::~PackMan() {
  git_libgit2_shutdown();
}

std::vector<std::string> &PackMan::getDisabledPacks() {
  return disabled_packs;
}

std::string PackMan::summary() const {
  std::lock_guard lock(m_mutex);
  return m_summary;
}

void PackMan::refreshSummary() {
  auto data = db->select("SELECT name, url, hash FROM packages WHERE enabled = 1;");

  json arr = json::array();
  std::vector<PackInfo> catalog;
  catalog.reserve(data.size());
  for (const auto &mp : data) {
    arr.push_back({
      { "name", mp.at("name") },
      { "hash", mp.at("hash") },
      { "url", mp.at("url") },
    });
    catalog.push_back({
      mp.at("name"),
      mp.at("url"),
      mp.at("hash"),
    });
  }

  auto bin = json::to_cbor(arr);
  std::lock_guard lock(m_mutex);
  m_catalog = std::move(catalog);
  m_summary = std::string(bin.begin(), bin.end());
}

std::vector<PackInfo> PackMan::catalog() const {
  std::lock_guard lock(m_mutex);
  return m_catalog;
}

std::optional<PackInfo> PackMan::findPack(const std::string &name) const {
  std::lock_guard lock(m_mutex);
  for (const auto &p : m_catalog) {
    if (p.name == name) return p;
  }
  return std::nullopt;
}

std::vector<PackInfo> PackMan::packsFor(const std::vector<std::string> &names) const {
  auto all = catalog();
  std::vector<PackInfo> ret;
  for (const auto &name : names) {
    for (const auto &p : all) {
      if (p.name != name) continue;
      ret.push_back(p);
      break;
    }
  }
  return ret;
}

void PackMan::clearMetadata() {
  std::lock_guard lock(m_mutex);
  m_hasMetadata = false;
  m_extensions.clear();
  m_pkgToExt.clear();
  m_modeToExt.clear();
  m_modeToBoardGame.clear();
  m_boardGameToExts.clear();
  m_modeDisabledPkgs.clear();
  m_cardPackExtsOrdered.clear();
}

bool PackMan::hasMetadata() const {
  std::lock_guard lock(m_mutex);
  return m_hasMetadata;
}

void PackMan::setMetadataFromJson(const std::string &jsonStr) {
  auto doc = json::parse(jsonStr, nullptr, false);
  if (doc.is_discarded() || !doc.is_object()) {
    spdlog::warn("Failed to parse pack metadata JSON from Lua");
    return;
  }

  std::map<std::string, ExtMeta> extensions;
  std::map<std::string, std::string> pkgToExt;
  std::map<std::string, std::string> modeToExt;
  std::map<std::string, std::string> modeToBoardGame;
  std::map<std::string, std::set<std::string>> boardGameToExts;
  std::map<std::string, std::set<std::string>> modeDisabledPkgs;
  std::vector<std::string> cardPackExtsOrdered;

  auto getStr = [](const json &obj, const char *key) -> std::string {
    if (obj.contains(key) && obj[key].is_string()) {
      return obj[key].get<std::string>();
    }
    return "";
  };

  if (doc.contains("extensions") && doc["extensions"].is_object()) {
    for (auto &[extName, jext] : doc["extensions"].items()) {
      if (!jext.is_object()) continue;
      ExtMeta meta;
      meta.name = getStr(jext, "name");
      if (meta.name.empty()) meta.name = extName;
      meta.label = getStr(jext, "label");
      meta.labelEn = getStr(jext, "labelEn");
      meta.hasCardPack = jext.value("hasCardPack", false);
      meta.cardPackOrder = jext.value("cardPackOrder", -1);
      meta.hasGlobalSkills = jext.value("hasGlobalSkills", false);

      if (jext.contains("boardGames") && jext["boardGames"].is_array()) {
        for (const auto &v : jext["boardGames"]) {
          if (v.is_string()) {
            auto bg = v.get<std::string>();
            meta.boardGames.push_back(bg);
            if (bg != "lunarltk") {
              boardGameToExts[bg].insert(meta.name);
            }
          }
        }
      }
      if (jext.contains("deps") && jext["deps"].is_array()) {
        for (const auto &v : jext["deps"]) {
          if (v.is_string()) meta.deps.push_back(v.get<std::string>());
        }
      }
      if (jext.contains("packages") && jext["packages"].is_array()) {
        for (const auto &jp : jext["packages"]) {
          if (!jp.is_object()) continue;
          SubPackMeta sp;
          sp.name = getStr(jp, "name");
          if (sp.name.empty()) continue;
          sp.label = getStr(jp, "label");
          sp.labelEn = getStr(jp, "labelEn");
          sp.type = getStr(jp, "type");
          if (sp.type.empty()) sp.type = "special";
          sp.generalCount = jp.value("generalCount", 0);
          sp.cardCount = jp.value("cardCount", 0);
          pkgToExt[sp.name] = meta.name;
          meta.packages.push_back(std::move(sp));
        }
      }
      if (jext.contains("modes") && jext["modes"].is_array()) {
        for (const auto &jm : jext["modes"]) {
          if (!jm.is_object()) continue;
          ModeMeta mm;
          mm.name = getStr(jm, "name");
          if (mm.name.empty()) continue;
          mm.label = getStr(jm, "label");
          mm.labelEn = getStr(jm, "labelEn");
          mm.gameName = getStr(jm, "gameName");
          if (mm.gameName.empty()) mm.gameName = "lunarltk";
          mm.minPlayer = jm.value("minPlayer", 1);
          mm.maxPlayer = jm.value("maxPlayer", 10);
          if (jm.contains("playerNums") && jm["playerNums"].is_array()) {
            for (const auto &n : jm["playerNums"]) {
              if (n.is_number_integer()) mm.playerNums.push_back(n.get<int>());
            }
          }
          if (mm.gameName != "lunarltk") {
            boardGameToExts[mm.gameName].insert(meta.name);
          }
          meta.modes.push_back(std::move(mm));
        }
      }

      extensions.emplace(meta.name, std::move(meta));
    }
  }

  if (doc.contains("modeToExt") && doc["modeToExt"].is_object()) {
    for (auto &[m, v] : doc["modeToExt"].items()) {
      if (v.is_string()) modeToExt[m] = v.get<std::string>();
    }
  }
  if (doc.contains("modeToBoardGame") && doc["modeToBoardGame"].is_object()) {
    for (auto &[m, v] : doc["modeToBoardGame"].items()) {
      if (v.is_string()) modeToBoardGame[m] = v.get<std::string>();
    }
  }
  if (doc.contains("modeDisabled") && doc["modeDisabled"].is_object()) {
    for (auto &[m, arr] : doc["modeDisabled"].items()) {
      if (!arr.is_array()) continue;
      auto &s = modeDisabledPkgs[m];
      for (const auto &v : arr) {
        if (v.is_string()) s.insert(v.get<std::string>());
      }
    }
  }
  if (doc.contains("cardPackExtsOrdered") && doc["cardPackExtsOrdered"].is_array()) {
    for (const auto &v : doc["cardPackExtsOrdered"]) {
      if (v.is_string()) cardPackExtsOrdered.push_back(v.get<std::string>());
    }
  }

  // 将依赖某个独立桌游的 DLC / 补充包自动归属到对应桌游（如 dr-marvel-* -> drmarvel）
  bool changed = true;
  while (changed) {
    changed = false;
    for (const auto &[extName, meta] : extensions) {
      for (const auto &dep : meta.deps) {
        for (auto &[bgName, extSet] : boardGameToExts) {
          if (bgName == "lunarltk") continue;
          if (extSet.contains(dep) && !extSet.contains(extName)) {
            extSet.insert(extName);
            changed = true;
          }
        }
      }
    }
  }

  std::lock_guard lock(m_mutex);
  m_extensions = std::move(extensions);
  m_pkgToExt = std::move(pkgToExt);
  m_modeToExt = std::move(modeToExt);
  m_modeToBoardGame = std::move(modeToBoardGame);
  m_boardGameToExts = std::move(boardGameToExts);
  m_modeDisabledPkgs = std::move(modeDisabledPkgs);
  m_cardPackExtsOrdered = std::move(cardPackExtsOrdered);
  m_hasMetadata = true;
  spdlog::info("[PackMan] Loaded pack metadata for {} extension(s), {} mode(s)",
               m_extensions.size(), m_modeToBoardGame.size());
}

nlohmann::json PackMan::packEntryJsonLocked(const PackInfo &info,
                                            bool outdated,
                                            bool isRequired) const {
  json obj = {
    { "name", info.name },
    { "url", info.url },
    { "hash", info.hash },
  };
  if (outdated) obj["outdated"] = true;
  if (isRequired) obj["required"] = true;

  auto it = m_extensions.find(info.name);
  if (it != m_extensions.end()) {
    const auto &meta = it->second;
    if (!meta.label.empty()) obj["label"] = meta.label;
    if (!meta.labelEn.empty()) obj["labelEn"] = meta.labelEn;
    if (!meta.boardGames.empty()) obj["boardGames"] = meta.boardGames;
    if (!meta.deps.empty()) obj["deps"] = meta.deps;
    if (meta.hasCardPack) {
      obj["hasCardPack"] = true;
      obj["cardPackOrder"] = meta.cardPackOrder;
    }
    if (meta.hasGlobalSkills) obj["hasGlobalSkills"] = true;

    json pkgs = json::array();
    for (const auto &sp : meta.packages) {
      json jp = {
        { "name", sp.name },
        { "type", sp.type },
      };
      if (!sp.label.empty()) jp["label"] = sp.label;
      if (!sp.labelEn.empty()) jp["labelEn"] = sp.labelEn;
      if (sp.generalCount > 0) jp["generalCount"] = sp.generalCount;
      if (sp.cardCount > 0) jp["cardCount"] = sp.cardCount;
      pkgs.push_back(std::move(jp));
    }
    obj["packages"] = std::move(pkgs);

    json modes = json::array();
    for (const auto &mm : meta.modes) {
      json jm = {
        { "name", mm.name },
        { "gameName", mm.gameName },
        { "minPlayer", mm.minPlayer },
        { "maxPlayer", mm.maxPlayer },
      };
      if (!mm.label.empty()) jm["label"] = mm.label;
      if (!mm.labelEn.empty()) jm["labelEn"] = mm.labelEn;
      if (!mm.playerNums.empty()) jm["playerNums"] = mm.playerNums;
      modes.push_back(std::move(jm));
    }
    obj["modes"] = std::move(modes);

    // 标明该包所属的非 lunarltk 桌游（便于客户端按桌游归组，例如漫威 DLC）
    json ownedByBgs = json::array();
    for (const auto &[bgName, extSet] : m_boardGameToExts) {
      if (bgName != "lunarltk" && extSet.contains(info.name)) {
        ownedByBgs.push_back(bgName);
      }
    }
    if (!ownedByBgs.empty()) obj["belongBoardGames"] = std::move(ownedByBgs);
  }
  return obj;
}

nlohmann::json PackMan::packEntryJson(const PackInfo &info,
                                      bool outdated,
                                      bool isRequired) const {
  std::lock_guard lock(m_mutex);
  return packEntryJsonLocked(info, outdated, isRequired);
}

std::string PackMan::clientCatalogCbor(const std::vector<std::string> &hiddenPacks,
                                       const std::vector<std::string> &requiredPacks) const {
  static const std::set<std::string> builtinPkgs = {
    "standard", "standard_cards", "maneuvering", "test"
  };

  std::lock_guard lock(m_mutex);
  json arr = json::array();
  for (const auto &p : m_catalog) {
    if (builtinPkgs.contains(p.name)) continue;
    if (std::ranges::find(hiddenPacks, p.name) != hiddenPacks.end()) continue;
    bool isReq = std::ranges::find(requiredPacks, p.name) != requiredPacks.end();
    arr.push_back(packEntryJsonLocked(p, false, isReq));
  }
  auto bin = json::to_cbor(arr);
  return std::string(bin.begin(), bin.end());
}

std::vector<PackInfo> PackMan::requiredPacksForRoom(
    const std::string &gameMode,
    const std::set<std::string> &roomDisabledPacks,
    const std::vector<std::string> &hiddenPacks,
    const std::vector<std::string> &requiredPacks) const {
  static const std::set<std::string> builtinPkgs = {
    "standard", "standard_cards", "maneuvering", "test"
  };

  std::lock_guard lock(m_mutex);

  auto isHidden = [&](const std::string &name) {
    return std::ranges::find(hiddenPacks, name) != hiddenPacks.end();
  };

  // 元信息尚未加载（例如旧版 freekill-core 或首线程未就绪）：退化为保守全集判断
  if (!m_hasMetadata) {
    std::vector<PackInfo> ret;
    for (const auto &info : m_catalog) {
      if (builtinPkgs.contains(info.name)) continue;
      if (isHidden(info.name)) continue;
      if (roomDisabledPacks.contains(info.name)) continue;
      ret.push_back(info);
    }
    return ret;
  }

  std::set<std::string> neededExts;
  for (const auto &req : requiredPacks) {
    if (!builtinPkgs.contains(req)) {
      neededExts.insert(req);
    }
  }

  // 构建房间实际禁用的大包和小包集合（含 hiddenPacks 与模式白/黑名单）
  std::set<std::string> effectiveDisabledExts;
  std::set<std::string> effectiveDisabledPkgs;
  auto markDisabled = [&](const std::string &name) {
    effectiveDisabledPkgs.insert(name);
    effectiveDisabledExts.insert(name);
    auto extIt = m_extensions.find(name);
    if (extIt != m_extensions.end()) {
      for (const auto &sp : extIt->second.packages) {
        effectiveDisabledPkgs.insert(sp.name);
      }
    }
  };

  for (const auto &d : roomDisabledPacks) markDisabled(d);
  for (const auto &h : hiddenPacks) markDisabled(h);
  if (auto mdIt = m_modeDisabledPkgs.find(gameMode); mdIt != m_modeDisabledPkgs.end()) {
    for (const auto &p : mdIt->second) {
      effectiveDisabledPkgs.insert(p);
    }
  }

  // 模式所属扩展
  if (auto meIt = m_modeToExt.find(gameMode); meIt != m_modeToExt.end()) {
    if (!meIt->second.empty() && !builtinPkgs.contains(meIt->second) && !isHidden(meIt->second)) {
      neededExts.insert(meIt->second);
    }
  }

  std::string bgName = "lunarltk";
  if (auto bgIt = m_modeToBoardGame.find(gameMode); bgIt != m_modeToBoardGame.end() && !bgIt->second.empty()) {
    bgName = bgIt->second;
  }

  if (bgName != "lunarltk") {
    // 独立桌游房间：仅需要该桌游自身扩展及其全部 DLC/补充包，无需下载其它桌游或三国杀包
    if (auto it = m_boardGameToExts.find(bgName); it != m_boardGameToExts.end()) {
      for (const auto &ext : it->second) {
        if (builtinPkgs.contains(ext) || isHidden(ext) || effectiveDisabledExts.contains(ext)) {
          continue;
        }
        neededExts.insert(ext);
      }
    }
  } else {
    // 三国杀（lunarltk）房间：排除其它独立桌游扩展与纯 UI/皮肤包，仅要求实际启用的扩展
    std::set<std::string> otherBgExts;
    for (const auto &[otherBg, extSet] : m_boardGameToExts) {
      if (otherBg == "lunarltk") continue;
      otherBgExts.insert(extSet.begin(), extSet.end());
    }

    int maxCardOrder = -1;
    for (const auto &info : m_catalog) {
      if (builtinPkgs.contains(info.name) || info.name == "freekill-core") continue;
      if (isHidden(info.name) || otherBgExts.contains(info.name)) continue;

      auto extIt = m_extensions.find(info.name);
      if (extIt == m_extensions.end()) continue;
      const auto &meta = extIt->second;

      bool extEnabledInRoom = false;
      bool extCardEnabled = false;
      for (const auto &sp : meta.packages) {
        if (sp.type == "ui" || sp.type == "skin") continue;
        if (effectiveDisabledPkgs.contains(sp.name)) continue;

        if (sp.type == "general" && sp.generalCount > 0) {
          extEnabledInRoom = true;
        } else if (sp.type == "card" && sp.cardCount > 0) {
          extEnabledInRoom = true;
          extCardEnabled = true;
        } else if (sp.type == "special" && meta.hasGlobalSkills && !effectiveDisabledExts.contains(info.name)) {
          extEnabledInRoom = true;
        }
      }

      if (extEnabledInRoom) {
        neededExts.insert(info.name);
      }
      if (extCardEnabled && meta.cardPackOrder >= 0) {
        maxCardOrder = std::max(maxCardOrder, meta.cardPackOrder);
      }
    }

    // 卡牌 ID 连续递增分配：若启用了第 K 个非内置卡牌包扩展，
    // 则其之前加载的所有卡牌包扩展也必须存在于客户端，以保证 card.id 完全对齐。
    if (maxCardOrder >= 0) {
      for (int i = 0; i <= maxCardOrder && i < static_cast<int>(m_cardPackExtsOrdered.size()); ++i) {
        const auto &cardExt = m_cardPackExtsOrdered[i];
        if (!builtinPkgs.contains(cardExt) && !isHidden(cardExt)) {
          neededExts.insert(cardExt);
        }
      }
    }
  }

  // 依赖闭包：自动补全被依赖的前置扩展包
  std::queue<std::string> q;
  for (const auto &e : neededExts) q.push(e);
  while (!q.empty()) {
    auto cur = std::move(q.front());
    q.pop();
    auto it = m_extensions.find(cur);
    if (it == m_extensions.end()) continue;
    for (const auto &dep : it->second.deps) {
      if (builtinPkgs.contains(dep) || isHidden(dep)) continue;
      if (neededExts.insert(dep).second) {
        q.push(dep);
      }
    }
  }

  // 按 catalog 顺序输出最终需要校验的包
  std::vector<PackInfo> ret;
  for (const auto &info : m_catalog) {
    if (neededExts.contains(info.name)) {
      ret.push_back(info);
    }
  }
  return ret;
}

// RAII wrapper for libgit2 git_repository
struct PackMan::GitRepo {
  git_repository *repo = NULL;

  GitRepo() noexcept = default;
  GitRepo(GitRepo &) = delete;
  GitRepo(GitRepo &&) = delete;
  ~GitRepo() { if (repo) git_repository_free(repo); }
};


/*
void PackMan::loadSummary(const QString &jsonData, bool useThread) {
  // First, disable all packages
  for (auto e : db->select("SELECT name FROM packages;")) {
    disablePack(e["name"]);
  }

  // Then read conf from string
  auto doc = QJsonDocument::fromJson(jsonData.toUtf8());
  auto arr = doc.array();
  for (auto e : arr) {
    auto obj = e.toObject();
    auto name = obj["name"].toString();
    auto url = obj["url"].toString();
    int err = 0;

    if (db->select(
      QString("SELECT name FROM packages WHERE name='{}';").arg(name))
      .isEmpty()) {
      err = downloadNewPack(url);
      if (err != 0) {
        continue;
      }
    }

    enablePack(name);

    if (head(name) != obj["hash"].toString()) {
      err = updatePack(name, obj["hash"].toString());
      if (err != 0) {
        continue;
      }
    }

    db->exec(QString("UPDATE packages SET hash='{}' WHERE name='{}'")
             .arg(obj["hash"].toString())
             .arg(name));
  }
}
*/

int PackMan::downloadNewPack(const char *u) {
  static constexpr const char *sql_select = "SELECT name FROM packages \
    WHERE name = '{}';";
  static constexpr const char *sql_update = "INSERT INTO packages (name,url,hash,enabled) \
    VALUES ('{}','{}','{}',1);";

  GitRepo raii_repo;
  int err = clone(u, raii_repo);
  if (err < 0)
    return err;

  auto repo = raii_repo.repo;

  auto url = std::string { u };
  while (!url.empty() && url.back() == '/') {
    url.pop_back();
  }

  auto fileName = url.substr(url.find_last_of('/') + 1);
  if (fileName.size() > 4 && fileName.substr(fileName.size() - 4) == ".git") {
    fileName = fileName.substr(0, fileName.size() - 4);
  }

  auto result = db->select(fmt::format(sql_select, fileName));
  if (result.empty()) {
    db->exec(fmt::format(sql_update, fileName, url, head(repo)));
  }

  return err;
}

void PackMan::enablePack(const char *pack) {
  db->exec(
      fmt::format("UPDATE packages SET enabled = 1 WHERE name = '{}';", pack));

  auto it = std::remove(disabled_packs.begin(), disabled_packs.end(), pack);
  if (it != disabled_packs.end()) {
    disabled_packs.erase(it, disabled_packs.end());
  }
}

void PackMan::disablePack(const char *pack) {
  if (strcmp(pack, "freekill-core") == 0) {
    spdlog::warn("Package 'freekill-core' cannot be disabled.");
    return;
  }

  db->exec(
    fmt::format("UPDATE packages SET enabled = 0 WHERE name = '{}';", pack));

  auto it = std::ranges::find(disabled_packs, pack);
  if (it == disabled_packs.end())
    disabled_packs.push_back(pack);
}

int PackMan::updatePack(const char *pack, const char *hash) {
  GitRepo raii_repo;
  int err = open(pack, raii_repo);
  if (err < 0)
    return err;
  auto repo = raii_repo.repo;

  // 先status 检查dirty 后面全是带--force的操作
  err = status(repo);
  if (err != 0)
    return err;
  err = pull(repo);
  if (err < 0)
    return err;
  err = checkout(repo, hash);
  if (err < 0)
    return err;
  return 0;
}

int PackMan::upgradePack(const char *pack) {
  GitRepo raii_repo;
  int err = open(pack, raii_repo);
  if (err < 0)
    return err;
  auto repo = raii_repo.repo;

  // 先status 检查dirty 后面全是带--force的操作
  err = status(repo);
  if (err != 0)
    return err;

  // 记录当前commit hash
  auto old_hash = head(repo);

  err = pull(repo);
  if (err < 0)
    return err;

  // 至此upgrade命令把包升到了FETCH_HEAD的commit
  // 我们稍微操作一下，让HEAD指向最新的master
  // 这样以后就能开新分支干活了
  err = checkout_branch(repo, "master");
  if (err < 0)
    return err;

  auto hash = head(repo);
  auto commit_range = fmt::format("{}..{}", old_hash, hash);
  auto changelog = generate_changelog(repo, commit_range.c_str());
  if (!changelog.empty()) {
    spdlog::info("New changes of package '{}':\n{}", pack, changelog);
  }

  db->exec(fmt::format("UPDATE packages SET hash = '{}' WHERE name = '{}';",
                  head(repo), pack));
  return 0;
}

void PackMan::removePack(const char *pack) {
  auto result = db->select(fmt::format("SELECT enabled FROM packages \
    WHERE name = '{}';", pack));
  if (result.empty())
    return;

  db->exec(fmt::format("DELETE FROM packages WHERE name = '{}';", pack));

  std::error_code ec;
  std::filesystem::remove_all(fmt::format("packages/{}", pack), ec);
  if (ec) {
    spdlog::error("Failed to remove directory: {}", ec.message());
  }
}

Sqlite3::QueryResult PackMan::listPackages() {
  return db->select("SELECT * FROM packages;");
}

void PackMan::forceCheckoutMaster(const char *pack) {
  GitRepo repo;
  int err = open(pack, repo);
  if (err < 0)
    return;
  checkout_branch(repo.repo, "master");
}

void PackMan::syncCommitHashToDatabase() {
  for (auto e : db->select("SELECT name FROM packages;")) {
    auto pack = e["name"];
    GitRepo repo;
    int err = open(pack.c_str(), repo);
    if (err < 0)
      continue;
    db->exec(fmt::format("UPDATE packages SET hash = '{}' WHERE name = '{}';",
             head(repo.repo), pack));
  }
}

#define GIT_FAIL                                                               \
  const git_error *e = git_error_last();                                       \
  spdlog::error("Error {}/{}: {}", err, e->klass, e->message)

#define GIT_CHK_CLEAN  \
  if (err < 0) {     \
    GIT_FAIL;          \
    goto clean;        \
  }

int PackMan::open(const char *name, GitRepo &repo) {
  git_repository *raw = NULL;
  auto path = fmt::format("packages/{}", name);
  int err = git_repository_open(&raw, path.c_str());
  if (err < 0) {
    GIT_FAIL;
    return err;
  }
  repo.repo = raw;
  return 0;
}

static int transfer_progress_cb(const git_indexer_progress *stats,
                                void *payload) {
  if (stats->received_objects == stats->total_objects) {
    printf("Resolving deltas %u/%u\r", stats->indexed_deltas,
           stats->total_deltas);
  } else if (stats->total_objects > 0) {
    printf("Received %u/%u objects (%u) in %zu bytes\r",
           stats->received_objects, stats->total_objects,
           stats->indexed_objects, stats->received_bytes);
  }

  return 0;
}

int PackMan::clone(const char *u, GitRepo &repo) {
  auto url = std::string { u };
  while (!url.empty() && url.back() == '/') {
    url.pop_back();
  }

  auto fileName = url.substr(url.find_last_of('/') + 1);
  if (fileName.size() > 4 && fileName.substr(fileName.size() - 4) == ".git") {
    fileName = fileName.substr(0, fileName.size() - 4);
  }
  auto clonePath = std::filesystem::path("packages") / fileName;

  git_repository *raw = NULL;
  git_clone_options opt;
  git_clone_init_options(&opt, GIT_CLONE_OPTIONS_VERSION);
  opt.fetch_opts.proxy_opts.version = 1;
  opt.fetch_opts.callbacks.transfer_progress = transfer_progress_cb;
  int err = git_clone(&raw, url.c_str(), clonePath.string().c_str(), &opt);
  if (err < 0) {
    std::error_code ec;
    std::filesystem::remove_all(clonePath, ec);
    if (ec) {
      spdlog::error("Failed to remove directory: {}", ec.message());
    }
    GIT_FAIL;
  } else {
    repo.repo = raw;
    printf("\n");
  }

  return err;
}

// git fetch && git checkout FETCH_HEAD -f
int PackMan::pull(git_repository *repo) {
  int err;
  git_remote *remote = NULL;
  git_fetch_options opt;
  git_fetch_init_options(&opt, GIT_FETCH_OPTIONS_VERSION);
  opt.proxy_opts.version = 1;
  opt.callbacks.transfer_progress = transfer_progress_cb;

  git_checkout_options opt2 = GIT_CHECKOUT_OPTIONS_INIT;
  opt2.checkout_strategy = GIT_CHECKOUT_FORCE;

  // first git fetch origin
  err = git_remote_lookup(&remote, repo, "origin");
  GIT_CHK_CLEAN;

  err = git_remote_fetch(remote, NULL, &opt, NULL);
  GIT_CHK_CLEAN;

  // then git checkout FETCH_HEAD
  err = git_repository_set_head(repo, "FETCH_HEAD");
  GIT_CHK_CLEAN;

  err = git_checkout_head(repo, &opt2);
  GIT_CHK_CLEAN;

  printf("\n");

clean:
  git_remote_free(remote);
  return err;
}

int PackMan::checkout(git_repository *repo, const char *hash) {
  int err;
  git_oid oid = {0};
  git_checkout_options opt = GIT_CHECKOUT_OPTIONS_INIT;
  opt.checkout_strategy = GIT_CHECKOUT_FORCE;
  err = git_oid_fromstr(&oid, hash);
  GIT_CHK_CLEAN;
  err = git_repository_set_head_detached(repo, &oid);
  GIT_CHK_CLEAN;
  err = git_checkout_head(repo, &opt);
  GIT_CHK_CLEAN;

clean:
  return err;
}

// git checkout -B branch origin/branch --force
int PackMan::checkout_branch(git_repository *repo, const char *branch) {
  git_oid oid = {0};
  int err;
  git_object *obj = NULL;
  git_reference *branch_ref = NULL;
  git_reference *remote_ref = NULL;
  git_reference *new_branch_ref = NULL;
  git_checkout_options checkout_opts = GIT_CHECKOUT_OPTIONS_INIT;
  checkout_opts.checkout_strategy = GIT_CHECKOUT_FORCE;

  std::string local_branch;
  std::string remote_branch;

  // 查找远程分支的引用 (refs/remotes/origin/branch)
  remote_branch = fmt::format("refs/remotes/origin/{}", branch);
  err = git_reference_lookup(&remote_ref, repo, remote_branch.c_str());
  GIT_CHK_CLEAN;

  // 获取远程分支指向的对象
  err = git_reference_peel(&obj, remote_ref, GIT_OBJECT_COMMIT);
  GIT_CHK_CLEAN;

  // 获取commit的OID
  git_oid_cpy(&oid, git_object_id(obj));

   // 查找本地分支的引用
  local_branch = fmt::format("refs/heads/{}", branch);
  err = git_reference_lookup(&branch_ref, repo, local_branch.c_str());
  if (err == 0) {
    // 分支存在，强制重置
    err = git_reference_set_target(&new_branch_ref, branch_ref, &oid, "reset: moving to remote branch");
    GIT_CHK_CLEAN;
  } else {
    // 分支不存在，创建新分支
    err = git_branch_create(&new_branch_ref, repo, branch,
        (git_commit*)obj, 0);
    GIT_CHK_CLEAN;
  }

  // 设HEAD到分支
  err = git_repository_set_head(repo, git_reference_name(new_branch_ref));
  GIT_CHK_CLEAN;

  // 强制检出到HEAD
  err = git_checkout_head(repo, &checkout_opts);
  GIT_CHK_CLEAN;

clean:
  git_reference_free(new_branch_ref);
  git_reference_free(branch_ref);
  git_reference_free(remote_ref);
  git_object_free(obj);

  return err;
}

int PackMan::status(git_repository *repo) {
  int err;
  git_status_list *status_list = NULL;
  size_t i, maxi;
  const git_status_entry *s;
  err = git_status_list_new(&status_list, repo, NULL);
  GIT_CHK_CLEAN;
  maxi = git_status_list_entrycount(status_list);
  for (i = 0; i < maxi; ++i) {
    // char *istatus = NULL;
    s = git_status_byindex(status_list, i);
    if (s->status != GIT_STATUS_CURRENT && s->status != GIT_STATUS_IGNORED) {
      git_status_list_free(status_list);
      spdlog::error("Workspace is dirty.");
      return 100;
    }
  }

clean:
  git_status_list_free(status_list);
  return err;
}

std::string PackMan::head(git_repository *repo) {
  int err;
  git_object *obj = NULL;
  const git_oid *oid;
  char buf[42] = {0};
  err = git_revparse_single(&obj, repo, "HEAD");
  GIT_CHK_CLEAN;

  oid = git_object_id(obj);
  git_oid_tostr(buf, 41, oid);
  git_object_free(obj);
  return std::string { buf };

clean:
  git_object_free(obj);
  return "0000000000000000000000000000000000000000";
}

struct ConvCommit {
  std::string raw_message_head;
  enum { Feat, Fix } type;
  bool breaking = false;
  std::string subtype;
  std::string message_title;
};

// 根据Conventional Commit规范，对于给定commit_range生成摘要
// 但是实际上是简化版方法，只检测feat: 和 fix:，以及他俩携带括号的版本和携带感叹号的版本
// 比如feat(foo)!: message title\n\n  LONG MESSAGE BODY
// 这单独一条显示为 - **破坏性!** (foo) message title
std::string PackMan::generate_changelog(git_repository *repo, const char *commit_range) {
  int err;
  git_revwalk *walk = NULL;
  git_oid oid;
  std::vector<ConvCommit> feats;
  std::vector<ConvCommit> fixes;
  std::string result;

  err = git_revwalk_new(&walk, repo);
  GIT_CHK_CLEAN;

  err = git_revwalk_push_range(walk, commit_range);
  GIT_CHK_CLEAN;

  while (!git_revwalk_next(&oid, walk)) {
    git_commit *commit = NULL;
    err = git_commit_lookup(&commit, repo, &oid);
    if (err < 0) continue;

    const char *msg = git_commit_message(commit);
    std::string msg_str(msg);
    auto first_line = msg_str.substr(0, msg_str.find('\n'));

    ConvCommit cc;
    cc.raw_message_head = first_line;

    size_t pos = 0;
    if (first_line.starts_with("feat")) {
      cc.type = ConvCommit::Feat;
      pos = 4;
    } else if (first_line.starts_with("fix")) {
      cc.type = ConvCommit::Fix;
      pos = 3;
    } else {
      git_commit_free(commit);
      continue;
    }

    if (pos < first_line.size() && first_line[pos] == '(') {
      size_t end = first_line.find(')', pos);
      if (end != std::string::npos) {
        cc.subtype = first_line.substr(pos + 1, end - pos - 1);
        pos = end + 1;
      }
    }

    if (pos < first_line.size() && first_line[pos] == '!') {
      cc.breaking = true;
      pos++;
    }

    if (pos < first_line.size() && first_line[pos] == ':') {
      pos++;
      if (pos < first_line.size() && first_line[pos] == ' ') {
        pos++;
      }
    }

    cc.message_title = first_line.substr(pos);

    if (cc.type == ConvCommit::Feat) {
      feats.push_back(cc);
    } else {
      fixes.push_back(cc);
    }

    git_commit_free(commit);
  }

  std::reverse(feats.begin(), feats.end());
  std::reverse(fixes.begin(), fixes.end());

  if (!feats.empty()) {
    result += "## Feature(s)\n\n";
    for (const auto &c : feats) {
      result += "- ";
      if (c.breaking) {
        result += "**BREAKING!** ";
      }
      if (!c.subtype.empty()) {
        result += "(" + c.subtype + ") ";
      }
      result += c.message_title + "\n";
    }
    result += "\n";
  }

  if (!fixes.empty()) {
    result += "## Fix(es)\n\n";
    for (const auto &c : fixes) {
      result += "- ";
      if (c.breaking) {
        result += "**BREAKING!** ";
      }
      if (!c.subtype.empty()) {
        result += "(" + c.subtype + ") ";
      }
      result += c.message_title + "\n";
    }
    result += "\n";
  }

clean:
  git_revwalk_free(walk);
  return result;
}

#undef GIT_FAIL
#undef GIT_CHK_CLEAN
