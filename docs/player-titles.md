# 称号管理与部署

称号命令在运行中的 `fk-asio>` 服务端控制台输入，不是 Linux 系统命令。输入 `help` 或 `title help` 可查看完整用法，主命令支持已有的 Tab 补全。

## 源码基线

称号系统以 CNB 仓库 https://cnb.cool/Qsgs-Fans/freekill-asio 为维护基线，包含该仓库的构建脚本、房间日志和账号检测更新。后续从这份仓库构建和修改；不要用旧版仓库的整文件覆盖新版本。

当前称号系统版本为 `v0.1.21`。项目版本以根目录 `CMakeLists.txt` 为准，本地和 CNB 打包流程读取同一版本；构建后检查程序的 `--version` 输出，拒绝将旧程序打入新版本包。CNB 标签或手动 Release Tag 使用 `v0.1.21`，与源码不符会停止。

## 日常操作

```text
title add rem_supporter player_titles.gold 蕾姆守护者
title grant rem_supporter 玩家账号
title grant-all rem_supporter
title show 玩家账号
title list
title revoke rem_supporter 玩家账号
```

### 全部控制台命令与示例

以下示例中的“玩家一/玩家二”需替换为真实注册账号名；`rem_supporter` 需先通过 `title add` 注册。

| 命令 | 示例 | 行为 |
| --- | --- | --- |
| `title` / `title help` | `title help` | 显示完整帮助，包括自动发放说明。 |
| `title list` | `title list` | 查看已注册的正式称号 ID、文字和样式。 |
| `title add <id> <style> <text...>` | `title add rem_supporter player_titles.gold 蕾姆守护者` | 新增称号定义，不发放。再次使用同一 ID 会更新文字/样式并保留拥有、装备关系。 |
| `title grant <id> <name>...` | `title grant rem_supporter 玩家一 玩家二` | 向指定账号发放；可只写一个账号，支持离线账号，重复发放不重复添加。 |
| `title grant-all <id>` | `title grant-all rem_supporter` | 向执行时全部已注册账号发放，包含离线及仍存在的被封禁账号；不包含未来新账号。 |
| `title revoke <id> <name>...` | `title revoke rem_supporter 玩家一 玩家二` | 撤销指定账号的称号，若已装备会卸下；不删除定义。 |
| `title rm <id> <name>...` | `title rm rem_supporter 玩家一` | `revoke` 的别名，效果相同。 |
| `title show <name>` | `title show 玩家一` | 查看一个账号已拥有和已装备的称号。 |
| `title reload` | `title reload` | 重新读取服务器上的自动规则文件；成功后检查在线账号，失败保留原规则及定义。 |
| `title rules` | `title rules` | 查看已加载规则、门槛和启用状态；不会重新读取文件。 |
| `title progress <name>` | `title progress 玩家一` | 查询一个账号的累计有效局数和累计对局时长，不修改进度。 |

修改已有称号的样式或文字，例如：

```text
title add rem_supporter player_titles.frost 蕾姆守护者
```

按当前扩展包配置给全体已注册玩家发放“月露初弦”：

```text
title reload
title list
title grant-all rem_allplayers_freekill
title show 玩家一
```

`reload` 加载规则时会注册启用规则中的称号定义；手动 `grant`/`grant-all` 不要求达到自动门槛。当前没有删除定义、替玩家强制装备或清空自动领取记录的控制台命令。

- `add <id> <style> <text...>`：新增称号定义。同一个 ID 再次 add 会修改文字和样式，保留原来的拥有、装备关系。只注册，不发放、不自动装备。称号文字直接写在最后，无需引号，可以包含空格，最多 96 个 UTF-8 字节；聊天栏会根据宽度截断长文字，建议简短。
- `grant <id> <name>...`：向已经注册的账号发放，支持离线账号和批量账号，例如 `title grant rem_supporter 玩家一 玩家二`。全部账号先验证存在，再统一写入；输入错误不会只发放一部分。重复发放不会重复添加。
- `grant-all <id>`：在执行时读取全部已注册账号，一次性发放同一个称号；包含离线、被封禁但尚未删除的账号。重复执行不会重复添加，在线账号立即刷新。未来新注册的账号不会自动获得这次发放。所有账号在一个称号库事务中完成，失败全部回滚。
- `revoke <id> <name>...`：撤销账号拥有的称号，如果已装备，会同步卸下。`rm` 是别名，例如 `title rm rem_supporter 玩家账号`。这不删除称号定义，也不影响其他账号。
- `show <name>`：查询账号拥有列表和装备状态。
- `list`：查询全部正式称号定义、文字和样式代号。

`<name>` 是注册账号名，与 whitelist 命令使用的账号名称一致，不是账号数字 ID。不要添加引号；账号名称遵守现有注册和控制台规则。ID 和样式代号支持 1~64 个英文字母、数字以及 `_`、`.`、`-`。`test_` 前缀只用于隔离测试，不能由正式命令注册、发放、撤销或装备；旧测试记录保留但不会显示在正式列表中。

在线账号在命令成功后收到个人称号列表和装备状态的刷新，修改定义会刷新在线拥有者；离线账号下次登录读取。发放不会替玩家装备，玩家进入“个人信息 → 称号”选择已拥有的称号。新账号没有默认称号。

## 可用样式

| 代号 | 当前效果 |
| --- | --- |
| `player_titles.starlight` | 动态流光 |
| `player_titles.ember` | 动态呼吸亮边 |
| `player_titles.gold` | 静态金色墨底 |
| `player_titles.frost` | 静态冰蓝浅底 |
| `player_titles.orange` | 基础橙色徽标 |
| `player_titles.indigo` | 基础青色徽标 |
| `player_titles.purple` | 基础紫色徽标 |

服务器只保存代号，不保存样式文件，也不会下载或执行代号对应的文件。客户端 `packages/player_titles/styles.lua` 把代号映射到本地 QML；新增样式后，需要向客户端发布这份映射和对应文件，再在 title add 中使用新代号。未知样式显示默认徽标。四款定制样式高 14 px、宽不超过 100 px，在聊天头像旁与昵称同行显示，长内容省略以保持单行。

## 部署顺序

本次提供源码和客户端资源更新，未部署远端服务器。asio 完整程序需要在项目支持的 Linux 构建环境重新编译。

1. 在有权管理的游戏服备份现有服务程序和 `server/` 数据目录。如果称号库已存在，用 SQLite 在线备份功能，或停服后复制；不要在写入时只复制数据库主文件。
2. 使用更新后的完整 asio 源码构建。示例在 Linux 仓库目录执行：

   ```sh
   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
   cmake --build build -j2
   ./build/freekill-asio --version
   ```

   版本输出应包含 `v0.1.21`。构建依赖见仓库 README。`title_store_test.cpp` 是独立模块测试，不编入服务器主程序。
3. 停止旧服务，将新的 `build/freekill-asio` 安装到原服务程序位置，从原服务工作目录启动；保留 `server/users.db`、原配置和已有 `server/titles.db`。首次启动会自动创建称号数据库表；安装启用的自动规则文件后会注册其中的正式定义，账号达标后发放。
4. 发布匹配的客户端称号核心代码（`Fk`，以及项目中的 `packages/freekill-core/Fk`）和正式样式包 `packages/player_titles`。客户端重启加载更新。只有样式压缩包不能代替核心代码更新，也不能代替 asio 程序更新。
5. 确认服务器 `disabledFeatures` 没有禁用 `PlayerTitles`。正式客户端/服务器保持 `consoleTitles: false`、`titleTestMode: false`，不复制 `test/player_titles` 的测试扩展或测试账号数据库到正式环境。
6. 手动称号在 `fk-asio>` 中用 title add 注册，再用 title grant 发放；自动称号将扩展包的 auto_rewards.json 部署到服务器，执行 title reload。测试玩家打开“个人信息 → 称号”装备，并发一条聊天消息验证。

仅增加或发放称号不需要再次编译或重启服务器；新增 QML 样式需要更新客户端。临时修改正式数据库不再是日常管理方式。

## 基于局数和对局时长的自动发放

二创条件放在扩展包 `packages/player_titles/auto_rewards.json`，由服务器读取；服务器配置 `titleAutoRewardsFile` 可指定其他路径。打包 asio 不会自动安装客户端扩展包，因此部署时必须把该规则文件一并安装到游戏服务器。仅修改玩家电脑上的文件不能改变发放结果。

```json
{
  "version": 1,
  "enabled": true,
  "titles": [
    {
      "id": "my_games_100",
      "title": "百战老兵",
      "style": "player_titles.gold",
      "conditions": { "games": 100, "play_minutes": 600 },
      "match": "all"
    }
  ]
}
```

conditions.games 为跨模式累计有效局数；conditions.play_minutes 为累计对局分钟。可仅配置一种条件，或同时使用两种。match 默认为 all（全部满足）；any 为至少满足一种。阈值必须是正整数。全局/单条 enabled 均支持关闭发放，规则描述使用 description；没有配置任何条件、重复 ID、未知字段及非法样式代号会使本次加载失败。

复用 users.db 中既有 pWinRateView 和 usergameinfo.totalGameTime，系统上线前的历史统计继续有效。局数是所有模式胜局＋负局＋平局合计，不是某一个模式的局数或单独胜场数；登录会补发历史已达标称号。局数沿用模式本身的胜率记分规则，时长沿用现有服务端对局计时；大厅在线时长不计入。两类统计口径独立，机器人/旁观者不计账号进度。玩家不能通过装备请求提交进度。

```text
title reload
title rules
title progress 玩家账号
```

新命令已加入 help/title help。reload 校验整个文件并在事务内更新称号定义，失败保留旧规则和旧定义；成功会检查在线账号并刷新显示。离线账号下次登录检查。首次更新需要编译服务器，此后改规则无需再次编译。

每局完成结算后自动执行以下流程，无需管理员逐局输入命令：

1. 对局胜负/有效局数按现有模式规则写入，累计对局时长入库。
2. 读取玩家最新的跨模式累计进度与已拥有称号，只检查未拥有称号的启用规则。
3. 满足门槛时保存称号拥有关系和一次性领取记录；一次结算可以获得多个称号。
4. 立即向在线账号刷新称号列表，玩家自行装备。未达标的称号在下一局结算后继续检查。

例如玩家由 99 局完成第 100 局，结算后获得“百阵观局”；累计对局时长达到 10800 分钟（180 小时），结算后获得“核心玩家”。历史进度也参与判断，登录和成功重载规则时补查，不必再等待一局。

启用规则会自动注册其正式定义；新账号零进度不获赠称号，达标后仅发放一次且不自动装备。一次性领取/管理员撤销记录保存在 titles.db 的 automatic_title_awards，新表在启动时自动创建，无需手动迁移。管理员 revoke 后不会自动补回，需要恢复用 grant。移除或关闭规则不撤销已有称号；稳定 ID 不应随门槛修改而改变。

原有五条配置保持如下；新增15条模式/身份勋章见下文及配套player_titles配置。二创可修改服务器规则文件后执行 `title reload`：

| ID | 称号 | 自动条件 |
| --- | --- | --- |
| `rem_games_100` | 百阵观局 | 100 局 |
| `rem_games_1000` | 千弈论牌 | 1000 局 |
| `rem_time_1080m` | 核心玩家 | 10800 分钟（180 小时） |
| `rem_time_4200m` | 名士玩家 | 42000 分钟（700 小时） |
| `rem_allplayers_freekill` | 月露初弦 | 999999 局；可用 `title grant-all rem_allplayers_freekill` 手动全员发放 |

提高门槛只影响尚未拥有该称号的账号；已经发放的继续保留。修改门槛时保持 ID 不变，核心玩家仍为 rem_time_1080m，名士玩家仍为 rem_time_4200m，避免重复注册同名称号。

正式 `test_` 隔离和本地样式映射仍沿用原规则。

## 通用Lua判断（v0.1.20）

v0.1.20链接Lua 5.4开发库，在独立工作线程中执行扩展包规则，不调用房间Lua。现有version 1配置与累计局数/时长条件继续有效。扩展包可提供version 2配置：根节点 `script` 指向同包内相对Lua路径，单条规则使用 `check` 函数名和 `params` 参数对象；与 `conditions/match` 二选一。脚本返回函数表，函数接收只读可信统计，返回布尔值和可选说明字符串。返回true后仍由主线程和TitleStore完成一次性领取、撤销保护与在线刷新。

上下文包括账号ID/名称、当前Unix秒、累计局数/胜负平/对局时长，以及按模式ID索引的胜负平和总局数。v0.1.21另外提供 `mode_roles[模式ID][身份ID]`，从已有pWinRate读取历史身份战绩；不与分模式/累计数重复累加，不新增数据库表。不存在的统计维度需要另行记录。胜率按胜/(胜+负+平)，建议同时设最低局数，并直接比较原始计数。

完整字段、内置局数/胜率/身份/组合函数及限制见配套 `player_titles/server/README.md`；默认关闭的 `auto_rewards.custom.example.json` 不会被自动加载。当前正式包保留五条旧规则并新增15个模式/身份勋章，使用version 2。必须先升级至asio v0.1.21再部署新配置，避免旧服务器没有mode_roles而无法判定身份规则。

`title reload` 同时校验并更新脚本快照，失败保留旧规则；已排队的旧版本结果不会在重载后发放。`title rules` 显示check/params；`title progress` 显示分模式、分模式身份统计和异步判断预览，预览不写拥有关系。自定义检查异步完成；登录、结算和重载触发点保持不变。队列合并同账号旧请求，但预览与正式判断分开。回调重新核对规则版本、功能开关、账号存在及撤销记录。

脚本只可读取数据，不提供I/O、数据库、系统命令或任意代码加载接口。每个条件使用独立Lua状态，限制8MiB内存、初始化/判断各200000条指令及约20毫秒，单账号批次约200毫秒；异常记日志并不发放。Lua判断不能阻塞对局线程，不共享账号或条件状态。管理员撤销、稳定称号ID和永久拥有语义不变。

普通Linux构建增加 `liblua5.4-dev`（Debian/Ubuntu）或 `lua5.4-dev`（Alpine）；静态构建使用现有alpine-build.sh已编译安装的liblua.a。通用判断自v0.1.20起需要Lua依赖，分模式身份战绩需要v0.1.21；不应把旧二进制标记为新版本。

隔离单元测试需要更新后的player_titles包：

```sh
cmake -S . -B build -DFK_TITLE_TESTS=ON -DFK_TITLE_PACKAGE_DIR=/path/to/player_titles
cmake --build build --target title_predicate_test -j2
ctest --test-dir build --output-on-failure
```

测试使用构建目录中的独立临时数据，不读取或修改正式数据库，不注册线上称号。

## 分模式身份勋章（v0.1.21）

服务器仅提供 `mode_roles` 只读统计，不内置具体勋章门槛；身份ID、合并模式、最低局数及胜率均在player_titles中配置。`aaa_role_mode`为普通身份局，`vanished_dragon`为忠胆英杰，`m_2v2_mode`为2v2，`m_1v2_mode`为欢乐斗地主，`new_heg_mode`为国战。主忠反内仅合并前两种模式，不能把2v2/斗地主重用的同名role算入身份勋章。野心家读取国战的 `wild` 身份。

分模式15条新增规则及名称以配套 `player_titles/auto_rewards.json` 和README表格为准。2v2“合锋克敌”严格大于100局，配置最低101局；斗地主“独御双锋”是至少100局。胜率按原始胜场除以胜负平总和，不按四舍五入的显示值判断。历史战绩可补发；发放、永久拥有、撤销保护、登录/结算/重载触发方式保持不变。

本地源码更新不表示线上生效。先构建并按维护授权部署v0.1.21，再发布匹配的player_titles并执行title reload/title rules/title progress核验。
