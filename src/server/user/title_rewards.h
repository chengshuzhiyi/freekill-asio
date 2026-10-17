// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "title_store.h"
#include "title_predicate.h"
#include <cstdint>
#include <cstddef>

struct TitleRewardRule {
  AccountTitle title;
  int64_t minGames = 0;
  int64_t minPlaySeconds = 0;
  bool requireAll = true;
  bool enabled = true;
  std::string package;
  std::string check;
  nlohmann::json params = nlohmann::json::object();
  bool matches(const TitleProgress &progress) const;
};

// Loaded and evaluated on the main server context, never from client packets.
class TitleRewards {
public:
  explicit TitleRewards(TitleStore &store) : store(store) {}
  struct Snapshot {
    std::vector<TitleRewardRule> rules;
    std::shared_ptr<const TitlePredicateProgram> program;
    bool enabled = false;
  };
  static Snapshot readFile(const std::string &filename, const std::vector<AccountTitle> *catalog = nullptr);
  static Snapshot combine(const std::map<std::string, Snapshot> &packages);
  void activate(Snapshot snapshot) noexcept;
  size_t loadFile(const std::string &filename);
  std::vector<AccountTitle> evaluate(int userId, const TitleProgress &progress);
  const std::vector<TitleRewardRule> &rules() const { return activeRules; }
  bool enabled() const { return active; }
  uint64_t generation() const { return revision; }
  std::shared_ptr<const TitlePredicateProgram> program() const { return script; }
  std::vector<TitleCheck> customChecks(int userId, bool includeOwned = false) const;
  bool hasCustomChecks() const { return bool(script); }
private:
  TitleStore &store;
  bool active = false;
  std::vector<TitleRewardRule> activeRules;
  uint64_t revision = 0;
  std::shared_ptr<const TitlePredicateProgram> script;
};
