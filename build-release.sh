#!/usr/bin/env bash
# =============================================================
# freekill-asio 一键打包脚本 (Linux)
# 用法: ./build-release.sh
# 产物: dist/freekill-asio-v0.1.18.tar.gz
# 部署: tar xf 该包 → cd freekill-asio-v0.1.18 → ./start.sh
# =============================================================
set -e

VERSION="v0.1.18"          # 打包版本号（同时同步到 CMakeLists.txt，二进制会打印该版本）
NPROC="$(nproc 2>/dev/null || echo 4)"

# 包内运行的启动脚本（运行时依赖 ./packages ./server 等相对路径，必须先 cd 进包目录）
START_SCRIPT='#!/usr/bin/env sh
cd "$(dirname "$0")" || exit 1
[ -f freekill.server.config.json ] || cp freekill.server.config.json.example freekill.server.config.json
exec ./freekill-asio "$@"
'

say()   { printf '\033[1;36m[+] %s\033[0m\n' "$*"; }
warn()  { printf '\033[1;33m[!] %s\033[0m\n' "$*"; }
die()   { printf '\033[1;31m[x] %s\033[0m\n' "$*" >&2; exit 1; }

run_sudo() {
  if [ "$(id -u)" -eq 0 ]; then
    "$@"
  elif command -v sudo >/dev/null 2>&1; then
    sudo "$@"
  else
    die "需要 root 权限安装依赖，但找不到 sudo。请用 root 运行或先安装 sudo。"
  fi
}

# ---------- 0. 安装系统依赖（Debian/Ubuntu 与 Alpine） ----------
install_deps() {
  # cmake 和 g++ 都在则跳过（缺库的话 cmake 报错信息更准确）
  if command -v cmake >/dev/null 2>&1 && command -v g++ >/dev/null 2>&1 && [ -z "$FORCE_INSTALL" ]; then
    say "cmake/g++ 已存在，跳过依赖安装（如需强制安装请设 FORCE_INSTALL=1）"
    return
  fi
  if [ ! -r /etc/os-release ]; then
    die "无法识别发行版 (/etc/os-release 不存在)"
  fi
  . /etc/os-release
  say "检测到发行版: $ID ($VERSION_CODENAME) ，安装依赖..."
  case "$ID" in
    debian|ubuntu)
      run_sudo apt-get update
      run_sudo apt-get install -y git g++ cmake pkg-config \
        libasio-dev libssl-dev libcbor-dev nlohmann-json3-dev \
        libsqlite3-dev libgit2-dev libreadline-dev libspdlog-dev \
        lua5.4 lua-socket lua-filesystem
      ;;
    alpine)
      run_sudo apk add git cmake build-base sqlite-dev readline-dev \
        nlohmann-json spdlog-dev boost-dev libgit2-dev libcbor-dev \
        openssl-dev lua5.4 lua5.4-socket lua5.4-filesystem
      ;;
    *)
      die "暂不支持的发行版 $ID，请参照 README 手动安装依赖后重跑。"
      ;;
  esac
}

# ---------- 1. 检查编译器是否支持 C++26 #embed（源码用到了） ----------
check_compiler() {
  if ! printf '#embed "CMakeLists.txt"\nint main(){return 0;}\n' \
       | g++ -std=c++26 -x c++ - -o /tmp/fk_embed_test 2>/dev/null; then
    warn "当前 g++ 不支持 C++26 #embed（需要 GCC 15+），源码用 #embed 内嵌了 api_help.html。"
    warn "编译器版本过低将导致编译失败，建议先升级编译器（如 Ubuntu 25.04、安装 gcc-15），"
    warn "或告诉我你的发行版，我来调整。继续尝试编译..."
  fi
}

# ---------- 2. 同步版本号到 CMakeLists.txt ----------
bump_version() {
  local cur
  cur="$(sed -n 's/^project(freekill-asio VERSION \([0-9.]*\)).*/\1/p' CMakeLists.txt)"
  if [ -n "$cur" ] && [ "$cur" != "${VERSION#v}" ]; then
    say "同步版本号: CMakeLists.txt $cur -> ${VERSION#v}"
    sed -i "s/^project(freekill-asio VERSION [0-9.]*).*/project(freekill-asio VERSION ${VERSION#v})/" CMakeLists.txt
  fi
}

# ---------- 3. 编译 ----------
build() {
  say "cmake 配置中 (Release)..."
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
  say "编译中 (-j$NPROC)..."
  cmake --build build -j"$NPROC"
}

# ---------- 4. 打包 ----------
package() {
  local dist="dist/freekill-asio-$VERSION"
  rm -rf "$dist"
  mkdir -p "$dist/packages" "$dist/server"
  cp build/freekill-asio "$dist/freekill-asio"
  cp packages/init.sql "$dist/packages/init.sql"
  cp server/init.sql    "$dist/server/init.sql"
  cp freekill.server.config.json.example "$dist/freekill.server.config.json.example"
  printf '%s' "$START_SCRIPT" > "$dist/start.sh"
  chmod +x "$dist/start.sh"

  tar -czf "dist/freekill-asio-$VERSION.tar.gz" -C dist "freekill-asio-$VERSION"

  echo
  say "构建完成!"
  echo    "  包文件: $(pwd)/dist/freekill-asio-$VERSION.tar.gz"
  echo    "  部署方法:"
  echo    "    tar xf dist/freekill-asio-$VERSION.tar.gz"
  echo    "    cd freekill-asio-$VERSION"
  echo    "    ./start.sh"
  echo    "  启动后进入 CLI 安装游戏核心包（否则无法游玩）:"
  echo    "    install https://gitee.com/Qsgs-Fans/freekill-core"
}

cd "$(dirname "$0")" || die "无法进入仓库目录"
[ -f CMakeLists.txt ] || die "请在 freekill-asio 仓库根目录运行本脚本"

main() {
  install_deps
  check_compiler
  bump_version
  build
  package
}
main "$@"
