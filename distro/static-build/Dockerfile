# ============================================================
#  freekill-asio 静态构建环境（Alpine / musl）
#
#  把 alpine-build.sh 需要的 apk 依赖预装进镜像，
#  CNB 发版时只拉镜像 + 编译，不再每次安装 116 个包。
#
#  构建（在仓库根目录执行）：
#    docker build -f distro/static-build/Dockerfile \
#      -t docker.cnb.cool/chenshuzhiyi/freekill-asio/build-env:latest .
#
#  推送：
#    docker login docker.cnb.cool -u cnb -p $CNB_TOKEN
#    docker push docker.cnb.cool/chenshuzhiyi/freekill-asio/build-env:latest
#
#  国内网络默认走腾讯云镜像；如需官方源：
#    docker build ... --build-arg APK_MIRROR= .
# ============================================================
FROM alpine:latest

ARG APK_MIRROR=mirrors.cloud.tencent.com

RUN if [ -n "$APK_MIRROR" ]; then \
      sed -i "s#dl-cdn.alpinelinux.org#${APK_MIRROR}#g" /etc/apk/repositories; \
    fi \
    && apk add --no-cache \
        git curl cmake build-base ca-certificates \
        sqlite-dev readline-dev nlohmann-json spdlog-dev openssl-dev \
        readline-static ncurses-static sqlite-static \
        openssl-libs-static zlib-static wget

# 服务端只用 Boost.Asio / Beast 头文件，CMake 里没有任何 boost 链接。
# 直接装 boost-dev 会连带 python3、icu、全部 boost 库等 40+ 个子包，
# 在这台构建机上要几十分钟；这里只取 dev 包里的头文件。
RUN apk update \
    && apk fetch -o /tmp boost1.84-dev \
    && mkdir -p /tmp/boost \
    && tar -xzf /tmp/boost1.84-dev-*.apk -C /tmp/boost \
    && cp -a /tmp/boost/usr/include/boost /usr/include/ \
    && rm -rf /tmp/boost /tmp/boost1.84-dev-*.apk \
    && printf '#include <boost/asio.hpp>\n#include <boost/beast.hpp>\nint main(){return 0;}\n' > /tmp/t.cpp \
    && g++ -std=c++20 -fsyntax-only /tmp/t.cpp \
    && rm -f /tmp/t.cpp

# 标记：alpine-build.sh 检测到该文件就跳过 apk 安装
RUN touch /etc/freekill-asio-build-deps
