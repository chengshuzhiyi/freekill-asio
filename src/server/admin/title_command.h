// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "server/user/title_store.h"
#include <string_view>

struct TitleAdminCommand {
  enum class Operation { Help, List, Add, Grant, GrantAll, Revoke, Show, Reload, Rules, Progress, Load, Unload, Packages, Styles };
  Operation operation = Operation::Help;
  AccountTitle title;
  std::string package;
  std::vector<std::string> accounts;
};

TitleAdminCommand parseTitleCommand(const std::vector<std::string> &arguments);
std::string_view titleCommandHelp();
