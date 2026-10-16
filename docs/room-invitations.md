# 房间邀请（v0.1.22）

此功能需要配套更新 asio 程序和 freekill-core 客户端资源。只更新 QML 不能让旧 asio 获得邀请功能；旧服务端不声明 `RoomInvitations`，客户端不显示邀请入口。可在 `disabledFeatures` 中加入 `RoomInvitations` 关闭服务。

## 行为

- 等待室与对局内有座位的真人玩家可以邀请大厅玩家；旁观者、机器人不能发起。目标必须是真正保持连接、处于大厅、未屏蔽邀请的账号；其他房间和旁观中的玩家不列出。
- 打开列表立即获取名单，服务器每 500ms 检查一次变化，只向仍打开列表的连接推送改变后的名单；关闭即取消订阅。
- 每个“邀请人账号—目标账号”至少间隔 5 秒。冷却由服务端执行，重连不会绕过同一对账号已有的冷却。成功后客户端显示“已邀请”。
- 邀请在 60 秒内有效。每个接收者最多保留 8 条待处理邀请，同一邀请人再次邀请会撤销上一条并替换新令牌。弹窗显示服务端取得的邀请人名、模式标识的客户端翻译和房间名。
- 点击拒绝直接关闭。点击确定时重新校验邀请绑定的接收连接、有效期、邀请人及所在房间；房间未开始且有空位则入座，满员或已开局则旁观，沿用既有房间拒绝名单和过期资源检查。
- 邀请视为房间成员给予的入房授权，可直接进入该密码房间，协议不会发送房间密码。房间关闭、邀请人离房/掉线、接收者离开大厅/掉线或打开屏蔽后，邀请撤销。
- 个人信息 → 游戏控制 → 隐藏所有换肤下面新增“屏蔽所有房间邀请”。此设置是服务端账号设置，存于 `users.db` 的 `room_invite_preferences`，重连和更换设备后保持。开启后立即撤销待处理邀请、阻止发送，并从可邀请名单移除；关闭后恢复。
- 账号偏好保存失败会返回失败且保留原状态；读取失败会临时屏蔽并提示，不把数据库错误当成允许接收。
- 所有邀请消息都不写入对局录像，回放时忽略；单机测试不发送这些网络请求。

## 协议

以下都是已有通知通道内的 CBOR 数据，无需扩展原生 Qt 客户端协议编解码。

| 客户端 → asio | 数据 |
|---|---|
| `SubscribeRoomInvites` | `true` / `false`，打开 / 关闭订阅 |
| `InviteRoomPlayer` | 正整数目标账号 ID |
| `RespondRoomInvitation` | `{token: string, accept: boolean}` |
| `SetRoomInviteBlocked` | 布尔值 |

| asio → 客户端 | 数据 |
|---|---|
| `RoomInviteSettings` | `{supported, blocked, ok, error}`，登录/重连/修改设置时发送 |
| `RoomInvitePlayers` | `{players: [{id, name}], error}` |
| `RoomInviteResult` | `{playerId, ok, error, retryAfterMs}` |
| `RoomInvitation` | `{token, inviterName, roomName, mode, expiresInMs}` |
| `RoomInvitationClosed` | `{token}` |

邀请令牌使用 OpenSSL 生成的 128 位随机数，并绑定接收者连接，不能由其他账号消费。加入房间使用同一主线程的现有 `Room::addPlayer` / `Room::addObserver` 和大厅删除流程，不在邀请时预占座位。

## 验证与部署

独立服务模块测试使用生产 `room_invitations.cpp`、真实 CBOR、OpenSSL 随机数、Boost 定时器与 SQLite 临时内存库。仅网络连接和房间成员容器使用测试替身，不启动监听端口，不打开正式数据库。

```sh
cmake -S tests/room_invitations -B build-room-invitations
cmake --build build-room-invitations -j2
ctest --test-dir build-room-invitations --output-on-failure
```

覆盖名单资格与实时变化、5 秒冷却、拒绝/确定、令牌重放和跨账号消费、入座/满员/开局旁观分流、房间拒绝名单、屏蔽持久化与写入失败、过期和生命周期撤销、队列上限、异常数据与退出清理。客户端测试见 freekill-core 的 `test/room_invitations/README.md`。

完整服务端仍需 Linux 项目构建；构建后 `--version` 应为 `v0.1.22`。部署时保留原数据库和配置，更新程序及 `server/init.sql`，新表可自动创建。客户端与服务端匹配更新后再做两个真实客户端的互邀、满员旁观联调；代码编辑和本地测试不等于已部署。
