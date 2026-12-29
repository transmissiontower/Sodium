#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
CROSS=${CROSS:-aarch64-elf-}
CC=${CC:-${CROSS}gcc}
LD=${LD:-${CROSS}ld}
OBJCOPY=${OBJCOPY:-${CROSS}objcopy}
CURL_SOURCE_DIR=${CURL_SOURCE_DIR:-}
USER_DIR=$ROOT/build_aarch64_user
CURL_REVISION=3163ec065643ba20709f190111f42c3e1fe95273

if (( $# == 0 )); then
    exec make -C "$ROOT" curl
fi

if [[ -z "$CURL_SOURCE_DIR" ]]; then
    CURL_SOURCE_DIR=$ROOT/build/curl-src-$CURL_REVISION
    if [[ ! -e "$CURL_SOURCE_DIR" ]]; then
        tmp=$(mktemp -d "$ROOT/build/curl-fetch.XXXXXX")
        trap 'rm -rf "$tmp"' EXIT
        git init -q "$tmp"
        git -C "$tmp" fetch --depth=1 https://github.com/curl/curl.git "$CURL_REVISION"
        git -C "$tmp" checkout -q --detach "$CURL_REVISION"
        mv "$tmp" "$CURL_SOURCE_DIR"
        trap - EXIT
    fi
fi
if [[ ! -e "$CURL_SOURCE_DIR/.git" || ! -f "$CURL_SOURCE_DIR/CMakeLists.txt" ]]; then
    echo "CURL_SOURCE_DIR must be a git checkout at revision $CURL_REVISION." >&2
    exit 2
fi
checked_out_revision=$(git -C "$CURL_SOURCE_DIR" rev-parse HEAD)
if [[ "$checked_out_revision" != "$CURL_REVISION" ]]; then
    echo "Expected curl revision $CURL_REVISION, got $checked_out_revision." >&2
    exit 2
fi
changes=$(git -C "$CURL_SOURCE_DIR" status --porcelain --untracked-files=normal)
if [[ -n "$changes" ]]; then
    echo "Use a clean curl checkout at $CURL_REVISION. Local changes found in $CURL_SOURCE_DIR." >&2
    exit 2
fi

# CMake records the absolute source directory in its cache.
CURL_SOURCE_DIR=$(cd "$CURL_SOURCE_DIR" && pwd -P)
source_id=$(printf '%s' "$CURL_SOURCE_DIR" | git hash-object --stdin)
CURL_BUILD_DIR=${CURL_BUILD_DIR:-$ROOT/build_curl/$source_id}

LIBGCC=$($CC -mcpu=cortex-a57 -print-libgcc-file-name)
USER_OBJECTS=("$@")
LINK_FLAGS="-nostdlib -Wl,-T,$ROOT/build/user.ld ${USER_OBJECTS[*]}"
USER_FLAGS="-ffreestanding -fno-builtin -I$ROOT/src/include -include sys/select.h"

cmake -S "$CURL_SOURCE_DIR" -B "$CURL_BUILD_DIR" \
    -DCMAKE_SYSTEM_NAME=Generic \
    -DCMAKE_C_COMPILER="$CC" \
    -DCMAKE_C_FLAGS="$USER_FLAGS" \
    -DCMAKE_EXE_LINKER_FLAGS="$LINK_FLAGS" \
    -DCMAKE_C_STANDARD_LIBRARIES="$LIBGCC" \
    -DCURL_ENABLE_SSL=OFF \
    -DCURL_USE_LIBPSL=OFF \
    -DCURL_USE_LIBSSH2=OFF \
    -DENABLE_THREADED_RESOLVER=OFF \
    -DENABLE_IPV6=OFF \
    -DENABLE_UNIX_SOCKETS=OFF \
    -DCURL_DISABLE_ALTSVC=ON \
    -DCURL_DISABLE_HSTS=ON \
    -DCURL_DISABLE_NETRC=ON \
    -DCURL_DISABLE_COOKIES=ON \
    -DCURL_DISABLE_PROXY=ON \
    -DCURL_DISABLE_BINDLOCAL=ON \
    -DCURL_DISABLE_SOCKETPAIR=ON \
    -DCURL_DISABLE_FILE=ON \
    -DCURL_DISABLE_FTP=ON \
    -DCURL_DISABLE_LDAP=ON \
    -DCURL_DISABLE_LDAPS=ON \
    -DCURL_DISABLE_TELNET=ON \
    -DCURL_DISABLE_TFTP=ON \
    -DCURL_DISABLE_IMAP=ON \
    -DCURL_DISABLE_POP3=ON \
    -DCURL_DISABLE_SMTP=ON \
    -DCURL_DISABLE_RTSP=ON \
    -DCURL_DISABLE_DICT=ON \
    -DCURL_DISABLE_GOPHER=ON \
    -DCURL_DISABLE_MQTT=ON \
    -DCURL_DISABLE_INSTALL=ON \
    -DHAVE_STRUCT_TIMEVAL:INTERNAL=1 \
    -DHAVE_SYS_SELECT_H:INTERNAL=1 \
    -DHAVE_UNISTD_H:INTERNAL=1 \
    -DHAVE_ATOMIC:INTERNAL= \
    -DHAVE_SCHED_YIELD:INTERNAL= \
    -DHAVE_FCNTL_O_NONBLOCK:INTERNAL=1 \
    -DHAVE_MEMSET_EXPLICIT:INTERNAL= \
    -DHAVE_MEMSET_S:INTERNAL= \
    -DHAVE_LOCALE_H:INTERNAL=1 \
    -DHAVE_GETPASS_R:INTERNAL= \
    -DHAVE_GETPWUID:INTERNAL= \
    -DHAVE_GETPWUID_R:INTERNAL= \
    -DHAVE_UTIMES:INTERNAL= \
    -DHAVE_UTIME:INTERNAL= \
    -DHAVE_CLOCK_GETTIME_MONOTONIC:INTERNAL=1

cmake --build "$CURL_BUILD_DIR" --target curl -j"${JOBS:-4}"

CLI_OBJECT_DIR=$CURL_BUILD_DIR/src/CMakeFiles/curl.dir
RENAMED_MAIN=$CLI_OBJECT_DIR/tool_main_sodium.obj
rm -f "$RENAMED_MAIN"
"$OBJCOPY" --redefine-sym main=curl_cli_main \
    "$CLI_OBJECT_DIR/tool_main.c.obj" "$RENAMED_MAIN"

"$CC" -mno-outline-atomics -ffreestanding -fno-builtin -O2 \
    -mcpu=cortex-a57 -mstrict-align -I"$ROOT/src" -I"$ROOT/src/include" \
    -c "$ROOT/src/user/bin/curl_command.c" -o "$USER_DIR/curl_command.o"

CLI_OBJECTS=()
for object in "$CLI_OBJECT_DIR"/*.obj; do
    case "$(basename "$object")" in
        tool_main.c.obj|tool_main_sodium.obj) continue ;;
    esac
    CLI_OBJECTS+=("$object")
done
for object in "$CLI_OBJECT_DIR"/toolx/*.obj; do
    CLI_OBJECTS+=("$object")
done
CLI_OBJECTS+=("$RENAMED_MAIN")

"$LD" -T "$ROOT/build/user.ld" -nostdlib \
    -o "$USER_DIR/command_curl.elf" \
    "${USER_OBJECTS[@]}" \
    "$USER_DIR/command_runtime.o" "$USER_DIR/curl_command.o" \
    "${CLI_OBJECTS[@]}" "$CURL_BUILD_DIR/lib/libcurl.a" "$LIBGCC"

"${CROSS}elfedit" --output-abiversion 1 "$USER_DIR/command_curl.elf"
cp "$CURL_SOURCE_DIR/COPYING" "$USER_DIR/curl-license.txt"
echo "Built $USER_DIR/command_curl.elf"
