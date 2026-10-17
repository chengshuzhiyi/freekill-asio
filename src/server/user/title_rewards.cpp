// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_rewards.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>
#include <filesystem>
#include <cctype>

namespace {
using json = nlohmann::json;
void keys(const json &object, std::initializer_list<std::string_view> allowed) {
  if (!object.is_object()) throw std::invalid_argument("称号规则必须使用 JSON 对象。");
  for (auto it = object.begin(); it != object.end(); ++it) {
    if (std::none_of(allowed.begin(), allowed.end(), [&](std::string_view name) { return name == it.key(); }))
      throw std::invalid_argument("未知称号规则字段：" + it.key());
  }
}
int64_t threshold(const json &object, const char *key, int64_t multiplier) {
  if (!object.contains(key)) return 0;
  const auto &value = object.at(key);
  if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<int64_t>() <= 0))
    throw std::invalid_argument(std::string(key) + " 必须是正整数。");
  const auto number = value.get<uint64_t>();
  if (number == 0 || number > uint64_t(std::numeric_limits<int64_t>::max() / multiplier))
    throw std::invalid_argument(std::string(key) + " 超出允许范围。");
  return int64_t(number) * multiplier;
}
}

bool TitleRewardRule::matches(const TitleProgress &progress) const {
  if (!enabled || !check.empty()) return false; // Custom rules run only on the worker.
  if (progress.games < 0 || progress.playSeconds < 0) return false;
  if (requireAll)
    return (minGames == 0 || progress.games >= minGames)
      && (minPlaySeconds == 0 || progress.playSeconds >= minPlaySeconds);
  return (minGames > 0 && progress.games >= minGames)
    || (minPlaySeconds > 0 && progress.playSeconds >= minPlaySeconds);
}

TitleRewards::Snapshot TitleRewards::readFile(const std::string &filename, const std::vector<AccountTitle> *catalog) {
  std::ifstream file(filename, std::ios::binary | std::ios::ate);
  if (!file) throw std::runtime_error("称号规则文件不存在或不可读取：" + filename);
  const auto size = file.tellg();
  if (size <= 0 || size > 65536) throw std::invalid_argument("称号规则文件应为 1~65536 字节。");
  std::string data(static_cast<size_t>(size), '\0');
  file.seekg(0);
  if (!file.read(data.data(), static_cast<std::streamsize>(data.size())))
    throw std::runtime_error("读取称号规则失败：" + filename);
  const auto root = json::parse(data);
  keys(root, {"version", "enabled", "titles", "description", "script"});
  if (!root.at("version").is_number_integer() || (root.at("version") != 1 && root.at("version") != 2))
    throw std::invalid_argument("不支持的称号规则版本，version 应为整数 1 或 2。");
  const bool enabled = root.value("enabled", true);
  const auto &entries = root.at("titles");
  if (!entries.is_array() || entries.size() > 128)
    throw std::invalid_argument("titles 必须是数组，最多 128 条规则。");
  std::map<std::string, AccountTitle> definitions;
  if (catalog) for (const auto &title : *catalog) {
    if (!TitleStore::validTitle(title) || !definitions.emplace(title.id,title).second)
      throw std::invalid_argument("清单称号定义无效或ID重复："+title.id);
  }
  std::vector<TitleRewardRule> next;
  std::set<std::string> ids;
  std::vector<std::string> checks;
  for (const auto &entry : entries) {
    keys(entry, {"id", "title", "style", "conditions", "match", "enabled", "description", "check", "params"});
    TitleRewardRule rule;
    rule.enabled = enabled;
    if (!entry.at("id").is_string()) throw std::invalid_argument("称号规则的 id 必须为字符串。");
    const auto id = entry.at("id").get<std::string>();
    if (catalog) {
      const auto found = definitions.find(id);
      if (found==definitions.end()) throw std::invalid_argument("自动规则引用了未在清单定义的称号："+id);
      rule.title = found->second;
      if ((entry.contains("title") && entry.at("title")!=rule.title.title)
          || (entry.contains("style") && entry.at("style")!=rule.title.style))
        throw std::invalid_argument("自动规则的名称/样式与清单冲突："+id);
    } else {
      if (!entry.at("title").is_string() || !entry.at("style").is_string())
        throw std::invalid_argument("称号规则的 title/style 必须为字符串："+id);
      rule.title = {id, entry.at("title").get<std::string>(), entry.at("style").get<std::string>()};
    }
    if (!TitleStore::validTitle(rule.title) || !ids.insert(rule.title.id).second)
      throw std::invalid_argument("称号 ID/样式/文字无效，或 ID 重复：" + rule.title.id);
    if (entry.contains("check")) {
      if (entry.contains("conditions") || entry.contains("match"))
        throw std::invalid_argument("check 不可与 conditions/match 混用："+rule.title.id);
      if (!entry.at("check").is_string()) throw std::invalid_argument("check 必须为字符串："+rule.title.id);
      rule.check = entry.at("check").get<std::string>();
      if (rule.check.empty() || rule.check.size()>64 ||
          !(std::isalpha(static_cast<unsigned char>(rule.check[0])) || rule.check[0]=='_') ||
          !std::all_of(rule.check.begin(),rule.check.end(),[](unsigned char c) { return (c<128 && std::isalnum(c)) || c=='_'; }))
        throw std::invalid_argument("check 必须为有效函数名称："+rule.title.id);
      rule.params = entry.value("params", nlohmann::json::object());
      if (!rule.params.is_object() || rule.params.dump().size()>8192)
        throw std::invalid_argument("params 必须为不超过8192字节的对象："+rule.title.id);
      checks.push_back(rule.check);
    } else {
      if (entry.contains("params")) throw std::invalid_argument("params 必须搭配 check。");
      const auto &conditions = entry.at("conditions");
      keys(conditions, {"games", "play_minutes"});
      rule.minGames = threshold(conditions, "games", 1);
      rule.minPlaySeconds = threshold(conditions, "play_minutes", 60);
      if (rule.minGames == 0 && rule.minPlaySeconds == 0)
        throw std::invalid_argument("至少指定一个局数或对局时长条件：" + rule.title.id);
      const auto match = entry.value("match", std::string("all"));
      if (match != "all" && match != "any") throw std::invalid_argument("match 只能为 all 或 any。");
      rule.requireAll = match == "all";
    }
    if (entry.value("enabled", true)) {
      next.push_back(std::move(rule));
    }
  }
  std::shared_ptr<const TitlePredicateProgram> nextScript;
  if (!checks.empty() || root.contains("script")) {
    if (root.at("version")!=2) throw std::invalid_argument("自定义判断需要 version: 2。");
    if (!root.contains("script")) throw std::invalid_argument("使用 check 时必须声明 script。");
    if (!root.at("script").is_string()) throw std::invalid_argument("script 必须为字符串。");
    const std::filesystem::path relative(root.at("script").get<std::string>());
    if (relative.empty() || relative.is_absolute() || relative.extension()!=".lua")
      throw std::invalid_argument("script 必须为规则文件目录内的相对 Lua 路径。");
    for (const auto &part : relative) if (part=="..") throw std::invalid_argument("script 不允许跳出扩展包。");
    const auto base = std::filesystem::canonical(std::filesystem::path(filename).parent_path().empty() ? "." : std::filesystem::path(filename).parent_path());
    const auto path = std::filesystem::canonical(base/relative);
    const auto inside = path.lexically_relative(base);
    if (inside.empty() || *inside.begin()=="..") throw std::invalid_argument("script 不允许链接到扩展包之外。");
    const auto length = std::filesystem::file_size(path);
    if (length==0 || length>262144) throw std::invalid_argument("称号脚本应为1~262144字节。");
    std::ifstream input(path,std::ios::binary);
    std::string source(length,'\0');
    if (!input.read(source.data(),static_cast<std::streamsize>(length))) throw std::runtime_error("读取称号脚本失败。");
    nextScript = std::make_shared<TitlePredicateProgram>(std::move(source));
    nextScript->validate(checks);
  }
  return {std::move(next), std::move(nextScript), enabled};
}

TitleRewards::Snapshot TitleRewards::combine(const std::map<std::string, Snapshot> &packages) {
  Snapshot result;
  std::set<std::string> ids;
  std::map<std::string, std::shared_ptr<const TitlePredicateProgram>> programs;
  for (const auto &[name, snapshot] : packages) {
    result.enabled = result.enabled || snapshot.enabled;
    for (auto rule : snapshot.rules) {
      if (!ids.insert(rule.title.id).second)
        throw std::invalid_argument("不同称号包中存在重复称号 ID：" + rule.title.id);
      rule.package = name;
      if (!rule.check.empty() && snapshot.program) programs.emplace(rule.title.id, snapshot.program);
      result.rules.push_back(std::move(rule));
    }
  }
  if (result.rules.size() > 1024) throw std::invalid_argument("已加载称号规则总数不能超过1024。");
  if (!programs.empty()) result.program = std::make_shared<TitlePredicateProgram>(std::move(programs));
  return result;
}

void TitleRewards::activate(Snapshot snapshot) noexcept {
  activeRules = std::move(snapshot.rules);
  script = std::move(snapshot.program);
  active = snapshot.enabled;
  ++revision;
}

std::vector<TitleCheck> TitleRewards::customChecks(int userId, bool includeOwned) const {
  std::vector<TitleCheck> result;
  if (!active || !script || userId<=0) return result;
  std::set<std::string> owned;
  for (const auto &title : store.profile(userId).owned) owned.insert(title.id);
  for (const auto &rule : activeRules)
    if (rule.enabled && !rule.check.empty() && (includeOwned || !owned.contains(rule.title.id)))
      result.push_back({rule.title.id,rule.check,rule.params});
  return result;
}

std::vector<AccountTitle> TitleRewards::evaluate(int userId, const TitleProgress &progress) {
  std::vector<AccountTitle> granted;
  if (!active || userId <= 0) return granted;
  std::set<std::string> owned;
  for (const auto &title : store.profile(userId).owned) owned.insert(title.id);
  for (const auto &rule : activeRules) {
    // Check only unowned titles; the atomic claim also honors admin revocations.
    if (owned.contains(rule.title.id)) continue;
    if (rule.matches(progress) && store.grantAutomatic(userId, rule.title.id))
      granted.push_back(rule.title);
  }
  return granted;
}
