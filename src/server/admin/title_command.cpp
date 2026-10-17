// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_command.h"
#include <stdexcept>

std::string_view titleCommandHelp() {
  return R"(===== Title commands / 称号管理 =====
title list                 已注册的全部称号及样式。
title show <name>          账号已拥有和已装备的称号。
title grant <id> <name>... 给某个或某些账号发放称号。
title grant-all <id>       为全部已注册账号发放称号。
title revoke <id> <name>...撤销称号；rm 等价。
title progress <name>      累计与分模式统计，预览判断结果，不发放。
title add <id> <style> <文字...>  新增或更改定义，只注册不发放。
title load <package>       加载 packages/<包名>/title_pack.json 并注册定义。
title unload <package>     停用该包，保留拥有与装备关系，重新加载恢复。
title packages             已管理的包及启用状态。
title styles [package]     包声明的样式代号与显示名。
title reload               重载启用包的清单与规则，失败保留原规则。
title rules                当前自动发放规则及启用状态。

说明：<name> 为账号名；ID 与样式代号为 1~64 位字母、数字或 _ . -；文字最多 96 字节。

示例：
title load player_titles
title grant-all rem_allplayers_freekill
title add rem_supporter player_titles.gold 蕾姆守护者
title grant rem_supporter 玩家一 玩家二)";
}

TitleAdminCommand parseTitleCommand(const std::vector<std::string> &arguments) {
  using Operation = TitleAdminCommand::Operation;
  TitleAdminCommand result;
  if (arguments.empty()) return result;
  const auto &op = arguments[0];
  if (op == "help" && arguments.size() == 1) return result;
  if (op == "list" && arguments.size() == 1) {
    result.operation = Operation::List;
  } else if (op == "packages" && arguments.size() == 1) {
    result.operation = Operation::Packages;
  } else if ((op == "load" || op == "unload") && arguments.size() == 2) {
    result.operation = op == "load" ? Operation::Load : Operation::Unload;
    result.package = arguments[1];
  } else if (op == "styles" && arguments.size() <= 2) {
    result.operation = Operation::Styles;
    if (arguments.size() == 2) result.package = arguments[1];
  } else if (op == "reload" && arguments.size() == 1) {
    result.operation = Operation::Reload;
  } else if (op == "rules" && arguments.size() == 1) {
    result.operation = Operation::Rules;
  } else if (op == "grant-all" && arguments.size() == 2) {
    result.operation = Operation::GrantAll;
    result.title.id = arguments[1];
  } else if (op == "add" && arguments.size() >= 4) {
    result.operation = Operation::Add;
    result.title.id = arguments[1];
    result.title.style = arguments[2];
    result.title.title = arguments[3];
    for (size_t i = 4; i < arguments.size(); ++i) result.title.title += " " + arguments[i];
  } else if ((op == "grant" || op == "revoke" || op == "rm") && arguments.size() >= 3) {
    result.operation = op == "grant" ? Operation::Grant : Operation::Revoke;
    result.title.id = arguments[1];
    result.accounts.assign(arguments.begin() + 2, arguments.end());
  } else if ((op == "show" || op == "progress") && arguments.size() == 2) {
    result.operation = op == "show" ? Operation::Show : Operation::Progress;
    result.accounts.push_back(arguments[1]);
  } else {
    throw std::invalid_argument("称号命令参数错误，输入 title help 查看用法。");
  }
  return result;
}
