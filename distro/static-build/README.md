# Alpine 静态构建

本目录包含静态构建工具链及启动包装脚本。完整静态构建说明见[开发文档](https://fkbook-all-in-one.readthedocs.io/zh-cn/latest/for-devs/asio/static.html)。

在 Alpine 容器中，从仓库根目录执行：

```sh
FK_SOURCE_DIR="$PWD" sh distro/static-build/alpine-build.sh
```

构建版本来自当前源码的 `CMakeLists.txt`，不重新克隆 asio。发布标签与源码版本不一致时停止构建。

## GitHub 依赖

libgit2、libcbor、LuaSocket、LuaFileSystem 使用官方 `codeload.github.com` 的固定标签源码归档，不再通过 `git clone` 下载。无需 GitHub 账号或令牌，也不受 Git 凭据助手及 `url.insteadOf` 重写影响。

版本和 SHA256 固定在 `alpine-build.sh` 开头。更新依赖时，应同时核对官方标签、归档的 SHA256 和构建兼容性，不能只改版本号或跳过校验。当前固定版本：

| 依赖 | 标签 |
| --- | --- |
| libgit2 | v1.9.7 |
| libcbor | v0.14.0 |
| LuaSocket | v3.1.0 |
| LuaFileSystem | v1_8_0 |

下载使用 curl，失败最多重试 3 次，连接超时 20 秒、每次传输超时 300 秒；HTTP 错误、校验不一致或解压失败都会停止构建。仅完整且校验通过的源码目录才会放入最终位置，下载失败不会留下被下次构建误用的半成品目录。

相同 SHA256 的源码可直接复用。构建机如保留了旧的 Git 克隆目录或其他版本目录，脚本会要求先移走旧目录，避免覆盖本地修改或混用不同版本的构建产物。CNB 使用新容器时无需处理。

若仍提示下载失败，应检查构建容器能否访问 `https://codeload.github.com`；公开依赖无需补充 GitHub 登录凭据。

## 下载逻辑回归测试

```sh
sh distro/static-build/tests/fetch-source-test.sh
```

测试使用本地归档与模拟传输，覆盖正常下载解压、缓存复用、下载中断、校验错误、损坏归档、旧目录及并发创建目录的保护，不连接外网。该测试不代替完整 Alpine 服务端构建。
