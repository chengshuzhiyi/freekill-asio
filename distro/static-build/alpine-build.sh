#!/bin/sh
set -e  # 遇到任何错误立即退出

# -------------------------------
# 配置参数
# -------------------------------
LUA_VERSION="5.4.8"
LIBGIT2_VERSION="v1.9.7"
LIBGIT2_SHA256="1a4fbe7589e814777ae76b64734ad80f4ecad22cd33a22682a2aaea4ae5375e7"
LIBCBOR_VERSION="v0.14.0"
LIBCBOR_SHA256="a8c1516e741562cf95aa4479c64916c3d4d2623e24fdc35e414e2320e7300aae"
LUASOCKET_VERSION="v3.1.0"
LUASOCKET_SHA256="bf033aeb9e62bcaa8d007df68c119c966418e8c9ef7e4f2d7e96bddeca9cca6e"
LFS_VERSION="v1_8_0"
LFS_SHA256="16d17c788b8093f2047325343f5e9b74cccb1ea96001e45914a58bbae8932495"
ROOT_DIR="/root"
NPROC="${FK_NPROC:-$(nproc 2>/dev/null || echo 4)}"
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SOURCE_DIR=$(CDPATH= cd -- "${FK_SOURCE_DIR:-$SCRIPT_DIR/../..}" && pwd)
. "$SOURCE_DIR/distro/build-version.sh"
. "$SCRIPT_DIR/fetch-source.sh"
FK_PROJECT_VERSION=$(fk_project_version "$SOURCE_DIR")
fk_check_release_tag "$FK_PROJECT_VERSION" "${RELEASE_TAG:-}"
echo "[+] 使用当前源码快照：$SOURCE_DIR (v$FK_PROJECT_VERSION)"

echo '[+] 设置构建环境'

# -------------------------------
# 安装系统依赖
# -------------------------------
echo '[+] 安装系统依赖'
# 镜像已预装依赖时跳过
if [ -f /etc/freekill-asio-build-deps ]; then
  echo '[*] 构建镜像已预装系统依赖，跳过 apk'
else
  apk add --no-cache git curl cmake build-base ca-certificates \
    sqlite-dev readline-dev nlohmann-json spdlog-dev openssl-dev \
    readline-static ncurses-static sqlite-static \
    openssl-libs-static zlib-static wget

  # 只取 Boost 头文件，避免安装整套 Boost
  apk update
  BOOST_DEV=$(apk search -q 'boost*-dev' 2>/dev/null |
    sed -n 's/^\(boost[0-9][0-9.]*-dev\)-[0-9].*/\1/p' | head -n1)
  BOOST_DEV=${BOOST_DEV:-boost-dev}
  if ! { rm -rf /tmp/boost /tmp/"$BOOST_DEV"-*.apk \
        && apk fetch -o /tmp "$BOOST_DEV" \
        && mkdir -p /tmp/boost \
        && tar -xzf /tmp/"$BOOST_DEV"-*.apk -C /tmp/boost \
        && cp -a /tmp/boost/usr/include/boost /usr/include/; }; then
    echo '[!] Boost 头文件提取失败，回退安装 boost-dev'
    apk add --no-cache boost-dev
  fi
  rm -rf /tmp/boost /tmp/"$BOOST_DEV"-*.apk
fi

# -------------------------------
# 编译安装 libgit2（静态库）
# -------------------------------
fk_fetch_github_source libgit2 libgit2/libgit2 "$LIBGIT2_VERSION" \
  "$LIBGIT2_SHA256" "$ROOT_DIR/libgit2"

if [ ! -f "$ROOT_DIR/libgit2/build/libgit2.a" ]; then
  echo '[+] 编译安装 libgit2（静态库）'
  cd "$ROOT_DIR/libgit2"
  mkdir -p build && cd build
  cmake .. -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_CLI=OFF
  make -j$NPROC
  make install
  cd "$ROOT_DIR"
else
  echo '[*] libgit2 已编译，跳过...'
fi

# -------------------------------
# 编译安装 libcbor（静态库）
# -------------------------------
fk_fetch_github_source libcbor PJK/libcbor "$LIBCBOR_VERSION" \
  "$LIBCBOR_SHA256" "$ROOT_DIR/libcbor"

if [ ! -f "$ROOT_DIR/libcbor/build/src/libcbor.a" ]; then
  echo '[+] 编译安装 libcbor'
  cd "$ROOT_DIR/libcbor"
  mkdir -p build && cd build
  cmake ..
  make -j$NPROC
  make install
  cd "$ROOT_DIR"
else
  echo '[*] libcbor 已编译，跳过...'
fi

# -------------------------------
# 编译 Lua 解释器（静态）
# -------------------------------
LUA_DIR="$ROOT_DIR/lua-$LUA_VERSION"
if [ ! -f "$LUA_DIR/src/liblua.a" ]; then
  if [ ! -d "$LUA_DIR" ]; then
    echo '[+] 下载 Lua 源码'
    cd "$ROOT_DIR"
    wget "https://www.lua.org/ftp/lua-$LUA_VERSION.tar.gz"
    tar xf "lua-$LUA_VERSION.tar.gz"
    rm "lua-$LUA_VERSION.tar.gz"
  fi

  echo '[+] 编译静态 Lua 5.4'
  cd "$LUA_DIR"
  make clean
  make linux MYLDFLAGS="-static -Wl,--gc-sections" MYCFLAGS="-fPIC" -j$NPROC
  make install
  cd "$ROOT_DIR"
else
  echo '[*] Lua 已编译，跳过...'
fi

# -------------------------------
# 编译 luasocket（静态库）
# -------------------------------
LUASOCKET_DIR="$LUA_DIR/luasocket"
fk_fetch_github_source luasocket lunarmodules/luasocket "$LUASOCKET_VERSION" \
  "$LUASOCKET_SHA256" "$LUASOCKET_DIR"

SOCKET_A="$LUASOCKET_DIR/src/socket.a"
MIME_A="$LUASOCKET_DIR/src/mime.a"
if [ ! -f "$SOCKET_A" ] || [ ! -f "$MIME_A" ]; then
  echo '[+] 编译 luasocket 静态库'
  cd "$LUASOCKET_DIR"
  # 修改 Makefile：生成 .a 而非 .so
  sed -i 's/^all:.*/all: socket.a mime.a/' src/makefile

  # 添加静态库打包规则（兼容 busybox sed）
  cat >> src/makefile << 'EOF'

socket.a: $(SOCKET_OBJS)
	$(AR) rcs socket.a $(SOCKET_OBJS)

mime.a: $(MIME_OBJS)
	$(AR) rcs mime.a $(MIME_OBJS)
EOF

  make LUAV=5.4 clean
  make LUAV=5.4 -j$NPROC
  cd "$LUA_DIR"
else
  echo '[*] luasocket 已编译，跳过...'
fi

# -------------------------------
# 编译 luafilesystem（静态库）
# -------------------------------
LFS_DIR="$LUA_DIR/luafilesystem"
LFS_A="$LFS_DIR/src/lfs.a"
fk_fetch_github_source luafilesystem lunarmodules/luafilesystem "$LFS_VERSION" \
  "$LFS_SHA256" "$LFS_DIR"

if [ ! -f "$LFS_A" ]; then
  echo '[+] 编译 luafilesystem 静态库'
  cd "$LFS_DIR/src"
  gcc -c lfs.c -o lfs.o -I"$LUA_DIR/src"
  ar rcs lfs.a lfs.o
  cd "$LUA_DIR"
else
  echo '[*] luafilesystem 已编译，跳过...'
fi

# -------------------------------
# 静态链接 Lua 解释器（带模块）
# -------------------------------
echo '[+] 静态链接嵌入模块的 Lua 解释器'
cd "$LUA_DIR"
cp src/lua.c src/lua_patched.c

sed -i '/^static/ i\
int luaopen_lfs(lua_State *L);\
int luaopen_socket_core(lua_State *L);\
int luaopen_mime_core(lua_State *L);\
' src/lua_patched.c

printf '%s\n' \
  '  luaL_requiref(L, "lfs", luaopen_lfs, 1);' \
  '  lua_pop(L, 1);' \
  '  luaL_requiref(L, "socket.core", luaopen_socket_core, 1);' \
  '  lua_pop(L, 1);' \
  '  luaL_requiref(L, "mime.core", luaopen_mime_core, 1);' \
  '  lua_pop(L, 1);' > /tmp/lua_inject.txt
sed -i '/luaL_openlibs(L);/r /tmp/lua_inject.txt' src/lua_patched.c

# 链接静态库
gcc src/lua_patched.c -o lua \
  -Isrc \
  -Lsrc -llua \
  "$LUASOCKET_DIR/src/socket.a" \
  "$LUASOCKET_DIR/src/mime.a" \
  "$LFS_DIR/src/lfs.a" \
  -static -Wl,--gc-sections \
  -lm -ldl

# -------------------------------
# 编译 freekill-asio（静态）
# -------------------------------
echo '[+] 静态编译 freekill-asio'
cmake -S "$SOURCE_DIR" -B "$SOURCE_DIR/build" --toolchain="$SOURCE_DIR/distro/static-build/alpine_static.cmake" \
  -DLUA_INCLUDE_DIR="$LUA_DIR/src" -DLUA_LIBRARY="$LUA_DIR/src/liblua.a"
cmake --build "$SOURCE_DIR/build" --clean-first -j"$NPROC"
fk_check_binary_version "$FK_PROJECT_VERSION" "$SOURCE_DIR/build/freekill-asio"
cd "$ROOT_DIR"

# -------------------------------
# 打包发布
# -------------------------------
echo '[+] 打包为 freekill-asio-static.tar.gz'

DIST_DIR="$ROOT_DIR/freekill-asio-static"
rm -rf "$DIST_DIR"
mkdir -p "$DIST_DIR"

cd "$DIST_DIR"

cp -r "$SOURCE_DIR/packages" .
rm -f packages/.gitignore
rm -f packages/*.db

cp -r "$SOURCE_DIR/server" .
rm -f server/*.db
rm -f server/rsa*
cp -r "$SOURCE_DIR/freekill.server.config.json.example" .

# 复制 CA 证书
mkdir -p certs
cp -rL /etc/ssl/certs/* certs/ 2>/dev/null || true

# 创建 bin 目录并复制二进制
mkdir -p bin
cp "$SOURCE_DIR/build/freekill-asio" bin/
cp "$LUA_DIR/lua" bin/lua5.4

strip bin/freekill-asio
strip bin/lua5.4

# 复制 Lua 脚本
mkdir -p luasocket
cp "$LUASOCKET_DIR/src/"*.lua luasocket/

# 创建启动脚本
cat << 'EOF' > freekill-asio
#!/bin/sh

# 令freekill-asio在execlp时能找到lua5.4
export PATH=$(pwd)/bin:${PATH}

# 令lua5.4能正确require "socket"
# 我也不知道为什么这里不需要写一个?.lua跟在后面 但总之这样就能跑 不能跑的话就补个?.lua
export LUA_PATH=";;$(pwd)/luasocket/"

freekill-asio $@
EOF

chmod +x freekill-asio

# 打包
cd "$ROOT_DIR"
tar -czf freekill-asio-static.tar.gz freekill-asio-static/

echo '[*] 构建完成！输出文件：freekill-asio-static.tar.gz'
