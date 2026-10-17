// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_command.h"
#include <stdexcept>

std::string_view titleCommandHelp() {
  return R"(===== Title commands / 称号管理 =====
title help                          显示称号命令帮助；只输入 title 也可。
title list                          查看已注册的正式称号、文字和样式代号。
title add <id> <style> <text...>      新增称号；同 ID 更新文字/样式，保留拥有和装备关系。
title grant <id> <name>...           按账号名发放称号，可一次指定多个账号。
title grant-all <id>                 给执行时全部已注册账号发放，包含离线账号；重复执行不重复添加。
title revoke <id> <name>...          撤销称号，已装备的该称号同时卸下；rm 是 revoke 的别名。
title show <name>                   查看一个账号已拥有和已装备的称号。
title load <package>                加载 packages/<包名> 的样式与可选自动规则；不发放私人称号。
title unload <package>              停用包的样式和自动规则，保留拥有、装备和领取记录。
title packages                      查询已管理包及启用状态；选择持久保存，重启后恢复。
title styles [package]              查询包提供的样式代号和显示名。
title reload                        重载所有启用称号包；失败保留原快照，并检查在线账号。
title rules                         查看当前自动发放条件和启用状态。
title progress <name>               查看累计/分模式统计并预览判断结果，不发放称号。
每个包使用 styles.lua（声明式返回表）与可选 auto_rewards.json，多个包可共存；样式代号/称号ID冲突会拒绝。
首次运行兼容 titleAutoRewardsFile（默认 packages/player_titles/auto_rewards.json）；之后以数据库记录的启用包为准。
卸载后该包称号暂不显示、不可装备或发放；重新加载恢复原记录。不会删除包目录或替客户端安装资源。
conditions.games 为所有模式胜/负/平合计的有效局数，play_minutes 为累计对局分钟；match=all 全部满足，any 满足其一。
version=2 可指定包内 script 与 check/params；Lua判断异步执行，出错不发放。
每局结算后用最新累计统计检查未拥有称号，达标立即发放并刷新在线账号；登录和重载也会补查。
统计包含系统上线前的历史进度；登录时会补发历史已达标称号。
每个账号同一称号自动发放一次；管理员撤销后不会自动补回，可用 title grant 恢复。
===== Examples / 完整示例 =====
title help
title list
title add rem_supporter player_titles.gold 蕾姆守护者
title add rem_supporter player_titles.frost 蕾姆守护者
title grant rem_supporter 玩家一
title grant rem_supporter 玩家一 玩家二
title grant-all rem_supporter
title revoke rem_supporter 玩家一 玩家二
title rm rem_supporter 玩家一
title show 玩家一
title packages
title load my_titles
title styles my_titles
title unload player_titles
title reload
title rules
title progress 玩家一
（玩家一/玩家二需替换为真实账号名；第二条 add 示例修改同 ID 的样式。）
注册不会自动发放；发放不会强制装备，玩家在个人信息/称号中选择。
<name> 为已注册的账号名，不是账号 ID；离线账号也可发放。
ID 和样式代号为 1~64 个英文字母、数字或 _.-；test_ 前缀仅用于隔离测试。
称号文字最多 96 个 UTF-8 字节，可以包含空格，末尾直接输入文字，无需引号。
使用 title styles 查看已加载样式；新增包需同时更新客户端 styles.lua 和样式文件。
在线账号会立即刷新，离线账号下次登录读取；新账号不默认发放称号。)";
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
