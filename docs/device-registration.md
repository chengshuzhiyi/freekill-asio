# 设备注册数量限制排查

提示 `cannot register more new users on this device` 表示：当前输入的账号名在此服务器数据库中不存在，服务器尝试自动注册，但该设备 UUID 已占满 `maxPlayersPerDevice` 名额。它不是在线人数上限，也不是单纯按 IP 限制。

已存在的账号先从 userinfo 找到并返回，再校验密码，不经过新注册限额分支。老玩家遇到这个提示时，应先核对原注册账号名、服务器地址及用户库是否保持原样。改昵称或输入别的名字会触发自动注册；密码错误对已存在账号显示另一个错误。

## 旧版与新版的区别

本地保留的旧版代码按 uuidinfo 的全部历史行计数，长期不登录的账号和已删除账号遗留的绑定也占名额。当前 CNB 版按最近 30 天的 lastLoginTime 统计活跃账号；本次又增加了 userinfo 关联，只统计实际仍存在的正数账号 ID，已删除账号的残留绑定不再占名额。真实账号、战绩、称号及封禁记录保留。

新逻辑不是“账号超过 30 天就删除”，而是其不再占用当前设备的新注册名额；旧账号仍能正常登录。账号成功登录后会刷新最后一次设备绑定和登录时间。

## 新增只读控制台命令

```text
device info 原注册账号名
```

在 `fk-asio>` 控制台输入。显示该账号最近绑定的 UUID、同设备现存账号总数、最近 30 天活跃数、配置中的设备上限和孤儿绑定数量，不写入或清理任何数据。`help` 已包含此命令。

若多个本来不同设备的玩家都落在同一个 UUID 上，需检查其客户端上报的设备标识；空 UUID 是一个明确异常信号。仅凭截图不能确认是否存在此情况，诊断结果才能区分历史积累和共享标识。

旧服务器尚未更新时，可在已有数据库查询网站选择 users.db，执行以下只读查询，查看绑定最多的设备组：

```sql
SELECT u.uuid,
       COUNT(DISTINCT u.id) AS historical_bindings,
       COUNT(DISTINCT CASE WHEN a.id > 0 THEN a.id END) AS existing_accounts,
       COUNT(DISTINCT CASE
         WHEN a.id > 0 AND g.lastLoginTime > CAST(strftime('%s','now') AS INTEGER) - 30*86400
         THEN u.id END) AS active_30_days
FROM uuidinfo u
LEFT JOIN userinfo a ON a.id = u.id
LEFT JOIN usergameinfo g ON g.id = u.id
GROUP BY u.uuid
ORDER BY historical_bindings DESC
LIMIT 20;
```

historical_bindings 很大、active_30_days 很小，说明主要是旧绑定积累；现存账号数明显小于历史绑定数，则还有孤儿绑定。活跃数也很大时，应继续核对是否多人共享了标识，或该设备确实在使用很多账号。

## 操作顺序

1. 重新构建并部署更新后的 CNB Asio 程序，保留原 users.db、titles.db、配置及其它数据。确认 `--version` 为 v0.1.19；仍运行旧二进制时，新规则和新命令不会生效。
2. 用已有账号执行 device info，观察计数。新客户端首次连接时，确认其输入的是原注册账号名。
3. 若同设备确实有很多近期活跃账号，管理员按运营规则调整服务器配置的 maxPlayersPerDevice，再执行 reloadconf。0 或负数不会关闭限制，反而会阻止新账号注册；应使用正整数。
4. 若只有旧的绑定/不活跃账号占用，更新后的计数会自动排除，无需批量删除玩家账号。若仍大量共享 UUID，继续核对客户端的真实标识来源。

此次没有连接或修改线上游戏服数据库，也没有批量发放真实称号。全员发放命令写为 title grant-all <称号ID>，须由管理员在更新后的服务端执行。
