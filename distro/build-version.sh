#!/bin/sh
# CMake is the single source of the binary and package version.
fk_project_version() (
  fk_version=$(sed -n 's/^project(freekill-asio VERSION \([0-9][0-9.]*\)).*/\1/p' "$1/CMakeLists.txt") || exit 1
  if ! printf '%s\n' "$fk_version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$'; then
    printf '[x] 无法读取有效的 CMake 项目版本：%s\n' "$1/CMakeLists.txt" >&2
    exit 1
  fi
  printf '%s\n' "$fk_version"
)

fk_check_release_tag() (
  [ -z "$2" ] && exit 0
  if [ "${2#v}" != "$1" ]; then
    printf '[x] Release 标签 %s 与源码版本 v%s 不一致；请先更新 CMakeLists.txt。\n' "$2" "$1" >&2
    exit 1
  fi
)

fk_check_binary_version() (
  fk_output=$("$2" --version) || {
    printf '[x] 无法核验构建程序版本：%s\n' "$2" >&2
    exit 1
  }
  fk_actual=$(printf '%s\n' "$fk_output" | sed -n '1s/.* v\([0-9][0-9.]*\)$/\1/p')
  if [ "$fk_actual" != "$1" ]; then
    printf '[x] 构建程序版本 %s 与源码版本 %s 不一致，拒绝打包旧程序。\n' "${fk_actual:-unknown}" "$1" >&2
    exit 1
  fi
  printf '[+] 已核验程序版本：v%s\n' "$fk_actual"
)
