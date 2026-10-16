#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$SCRIPT_DIR/../fetch-source.sh"
fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' 0
trap 'exit 1' 1 2 15
mkdir -p "$fixture/bin" "$fixture/archive/project" "$fixture/output"
printf 'source content\n' > "$fixture/archive/project/CMakeLists.txt"
printf 'hidden content\n' > "$fixture/archive/project/.hidden"
tar -czf "$fixture/source.tar.gz" -C "$fixture/archive" project
checksum=$(sha256sum "$fixture/source.tar.gz" | cut -d ' ' -f 1)
printf 'not a tar archive\n' > "$fixture/invalid.tar.gz"
invalid_checksum=$(sha256sum "$fixture/invalid.tar.gz" | cut -d ' ' -f 1)

# Simulate transport failures and malformed responses without using the network.
cat > "$fixture/bin/curl" <<'EOF'
#!/bin/sh
set -eu
printf '%s\n' "$@" >> "$FK_FIXTURE/curl-arguments"
output=
while [ "$#" -gt 0 ]; do
  if [ "$1" = --output ]; then
    output=$2
    shift
  fi
  shift
done
case "$FK_CURL_MODE" in
  fail) printf 'partial download' > "$output"; exit 22 ;;
  invalid) cp "$FK_FIXTURE/invalid.tar.gz" "$output" ;;
  race)
    cp "$FK_FIXTURE/source.tar.gz" "$output"
    mkdir "$FK_FIXTURE/output/race"
    printf 'keep me\n' > "$FK_FIXTURE/output/race/user-file"
    ;;
  *) cp "$FK_FIXTURE/source.tar.gz" "$output" ;;
esac
EOF
chmod +x "$fixture/bin/curl"
PATH="$fixture/bin:$PATH"
FK_FIXTURE=$fixture
FK_CURL_MODE=ok
export PATH FK_FIXTURE FK_CURL_MODE

expect_failure() {
  if fk_fetch_github_source test owner/project v1 "$1" "$fixture/output/$2"; then
    echo "Unexpected success: $2" >&2
    exit 1
  fi
}
assert_clean() {
  [ ! -e "$fixture/output/$1" ]
  for leftover in "$fixture/output/$1".download.*; do
    [ ! -e "$leftover" ]
  done
}

fk_fetch_github_source test owner/project v1 "$checksum" "$fixture/output/good"
cmp "$fixture/archive/project/CMakeLists.txt" "$fixture/output/good/CMakeLists.txt"
cmp "$fixture/archive/project/.hidden" "$fixture/output/good/.hidden"
[ "$(cat "$fixture/output/good/.fk-source-sha256")" = "$checksum" ]
for option in --fail --location --retry --retry-all-errors --connect-timeout --max-time --proto --proto-redir; do
  grep -q -x -- "$option" "$fixture/curl-arguments"
done
grep -q -x 'https://codeload.github.com/owner/project/tar.gz/refs/tags/v1' "$fixture/curl-arguments"

# A valid cache is reused even when the transport is down.
FK_CURL_MODE=fail
cp "$fixture/curl-arguments" "$fixture/curl-before"
fk_fetch_github_source test owner/project v1 "$checksum" "$fixture/output/good"
cmp "$fixture/curl-before" "$fixture/curl-arguments"
expect_failure "$checksum" failed-download
assert_clean failed-download

FK_CURL_MODE=ok
expect_failure 0000000000000000000000000000000000000000000000000000000000000000 bad-checksum
assert_clean bad-checksum
FK_CURL_MODE=invalid
expect_failure "$invalid_checksum" bad-archive
assert_clean bad-archive

mkdir "$fixture/output/existing"
printf 'preserve me\n' > "$fixture/output/existing/user-file"
expect_failure "$checksum" existing
[ "$(cat "$fixture/output/existing/user-file")" = 'preserve me' ]
expect_failure 0000000000000000000000000000000000000000000000000000000000000000 good
cmp "$fixture/archive/project/CMakeLists.txt" "$fixture/output/good/CMakeLists.txt"

FK_CURL_MODE=race
expect_failure "$checksum" race
[ "$(cat "$fixture/output/race/user-file")" = 'keep me' ]
[ ! -e "$fixture/output/race/CMakeLists.txt" ]
for leftover in "$fixture/output/race".download.*; do
  [ ! -e "$leftover" ]
done
echo 'PASS: source extraction, cache reuse, transport/checksum/archive failures and existing directory protection'
