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
        git curl vim cmake build-base ca-certificates \
        sqlite-dev readline-dev nlohmann-json spdlog-dev openssl-dev \
        readline-static ncurses-static sqlite-static \
        openssl-libs-static zlib-static wget

# boost-dev 依赖整套 Boost（41 个子包），解包很慢，单独一层便于失败后复用前面的缓存
RUN apk add --no-cache boost-dev

# 标记：alpine-build.sh 检测到该文件就跳过 apk 安装
RUN touch /etc/freekill-asio-build-deps
