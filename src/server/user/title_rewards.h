// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "title_store.h"
#include <cstdint>
#include <cstddef>

struct TitleProgress {
  int64_t games = 0;
  int64_t playSeconds = 0;
};

struct TitleRewardRule {
  AccountTitle title;
  int64_t minGames = 0;
  int64_t minPlaySeconds = 0;
  bool requireAll = true;
  bool matches(const TitleProgress &progress) const;
};

// Loaded and evaluated on the main server context, never from client packets.
class TitleRewards {
public:
  explicit TitleRewards(TitleStore &store) : store(store) {}
  size_t loadFile(const std::string &filename);
  std::vector<AccountTitle> evaluate(int userId, const TitleProgress &progress);
  const std::vector<TitleRewardRule> &rules() const { return activeRules; }
  bool enabled() const { return active; }
private:
  TitleStore &store;
  bool active = false;
  std::vector<TitleRewardRule> activeRules;
};
