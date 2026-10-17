#!/bin/sh

# Download a public GitHub tag without Git smart HTTP or credential helpers.
# The destination is published only after download, checksum and extraction pass.
fk_fetch_github_source() (
  name=$1
  repository=$2
  version=$3
  checksum=$4
  destination=$5

  if [ -e "$destination" ] || [ -L "$destination" ]; then
    if [ -d "$destination" ] && [ -f "$destination/.fk-source-sha256" ] &&
       [ "$(cat "$destination/.fk-source-sha256")" = "$checksum" ]; then
      echo "[*] 复用 $name ($version) 源码"
      exit 0
    fi
    echo "[!] $destination 已存在，但不匹配固定源码；请移走旧目录后重新构建。" >&2
    exit 1
  fi

  mkdir -p "$(dirname "$destination")" || exit 1
  temporary=$(mktemp -d "${destination}.download.XXXXXX") || exit 1
  trap 'rm -rf "$temporary"' 0
  trap 'exit 1' 1 2 15

  url="https://codeload.github.com/$repository/tar.gz/refs/tags/$version"
  echo "[+] 下载 $name ($version)：$url"
  if ! curl --fail --location --show-error \
      --proto '=https' --proto-redir '=https' \
      --retry 3 --retry-all-errors --retry-delay 2 \
      --connect-timeout 20 --max-time 300 \
      --output "$temporary/source.tar.gz" "$url"; then
    echo "[!] $name 源码下载失败，请检查构建环境到 codeload.github.com 的网络。" >&2
    exit 1
  fi

  printf '%s  %s\n' "$checksum" "$temporary/source.tar.gz" |
    sha256sum -c - || exit 1
  mkdir "$temporary/source" || exit 1
  tar -xzf "$temporary/source.tar.gz" -C "$temporary/source" --strip-components=1 || exit 1
  printf '%s\n' "$checksum" > "$temporary/source/.fk-source-sha256" || exit 1
  # Do not merge into a directory created by another build during the download.
  if [ -e "$destination" ] || [ -L "$destination" ]; then
    echo "[!] $destination 在下载期间被创建，停止构建以避免覆盖。" >&2
    exit 1
  fi
  mv "$temporary/source" "$destination" || exit 1
)
