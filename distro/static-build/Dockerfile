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

# 只取 Boost 头文件，避免安装整套 Boost 依赖
RUN apk update \
    && apk fetch -o /tmp boost1.84-dev \
    && mkdir -p /tmp/boost \
    && tar -xzf /tmp/boost1.84-dev-*.apk -C /tmp/boost \
    && cp -a /tmp/boost/usr/include/boost /usr/include/ \
    && rm -rf /tmp/boost /tmp/boost1.84-dev-*.apk \
    && printf '#include <boost/asio.hpp>\n#include <boost/beast.hpp>\nint main(){return 0;}\n' > /tmp/t.cpp \
    && g++ -std=c++20 -fsyntax-only /tmp/t.cpp \
    && rm -f /tmp/t.cpp

# 标记：alpine-build.sh 检测到后跳过 apk
RUN touch /etc/freekill-asio-build-deps
