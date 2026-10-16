// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <map>
#include <string>

struct TitleModeProgress {
  int64_t games = 0, wins = 0, losses = 0, draws = 0;
};

struct TitleProgress {
  // Keep these first for existing callers and native rule compatibility.
  int64_t games = 0;
  int64_t playSeconds = 0;
  int64_t wins = 0, losses = 0, draws = 0;
  int userId = 0;
  std::string userName;
  int64_t now = 0;
  std::map<std::string, TitleModeProgress> modes;
  std::map<std::string, std::map<std::string, TitleModeProgress>> modeRoles;
};
