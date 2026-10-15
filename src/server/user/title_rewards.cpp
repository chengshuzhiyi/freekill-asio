// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_rewards.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>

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
  if (progress.games < 0 || progress.playSeconds < 0) return false;
  if (requireAll)
    return (minGames == 0 || progress.games >= minGames)
      && (minPlaySeconds == 0 || progress.playSeconds >= minPlaySeconds);
  return (minGames > 0 && progress.games >= minGames)
    || (minPlaySeconds > 0 && progress.playSeconds >= minPlaySeconds);
}

size_t TitleRewards::loadFile(const std::string &filename) {
  std::ifstream file(filename, std::ios::binary | std::ios::ate);
  if (!file) throw std::runtime_error("称号规则文件不存在或不可读取：" + filename);
  const auto size = file.tellg();
  if (size <= 0 || size > 65536) throw std::invalid_argument("称号规则文件应为 1~65536 字节。");
  std::string data(static_cast<size_t>(size), '\0');
  file.seekg(0);
  if (!file.read(data.data(), static_cast<std::streamsize>(data.size())))
    throw std::runtime_error("读取称号规则失败：" + filename);
  const auto root = json::parse(data);
  keys(root, {"version", "enabled", "titles", "description"});
  if (!root.at("version").is_number_integer() || root.at("version") != 1)
    throw std::invalid_argument("不支持的称号规则版本，version 应为整数 1。");
  const bool enabled = root.value("enabled", true);
  const auto &entries = root.at("titles");
  if (!entries.is_array() || entries.size() > 128)
    throw std::invalid_argument("titles 必须是数组，最多 128 条规则。");
  std::vector<TitleRewardRule> next;
  std::vector<AccountTitle> definitions;
  std::set<std::string> ids;
  for (const auto &entry : entries) {
    keys(entry, {"id", "title", "style", "conditions", "match", "enabled", "description"});
    TitleRewardRule rule;
    rule.title = {entry.at("id").get<std::string>(), entry.at("title").get<std::string>(),
                  entry.at("style").get<std::string>()};
    if (!TitleStore::validTitle(rule.title) || !ids.insert(rule.title.id).second)
      throw std::invalid_argument("称号 ID/样式/文字无效，或 ID 重复：" + rule.title.id);
    const auto &conditions = entry.at("conditions");
    keys(conditions, {"games", "play_minutes"});
    rule.minGames = threshold(conditions, "games", 1);
    rule.minPlaySeconds = threshold(conditions, "play_minutes", 60);
    if (rule.minGames == 0 && rule.minPlaySeconds == 0)
      throw std::invalid_argument("至少指定一个局数或对局时长条件：" + rule.title.id);
    const auto match = entry.value("match", std::string("all"));
    if (match != "all" && match != "any") throw std::invalid_argument("match 只能为 all 或 any。");
    rule.requireAll = match == "all";
    if (entry.value("enabled", true)) {
      definitions.push_back(rule.title);
      next.push_back(std::move(rule));
    }
  }
  // Validate the entire file before updating catalog/cache, keeping failed reloads atomic.
  if (!store.upsertTitles(definitions)) throw std::invalid_argument("称号定义保存失败。");
  activeRules = std::move(next);
  active = enabled;
  return activeRules.size();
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
