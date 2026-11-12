#!/bin/sh
# build.sh —— 构建 SQLite 插件动态库与引擎层测试
# 用法： sh build/build.sh                 （自动探测编译器与北太天元安装目录）
#       BALTAM_ROOT="C:/Program Files/baltamatica" sh build/build.sh   （显式指定）
#       CC=gcc sh build/build.sh          （指定编译器）
# 产物： build/main.dll（Linux 为 build/main.so）、build/core_test(.exe)、dist/sqlite/
set -e

cd "$(dirname "$0")/.."
ROOT=$(pwd)
BUILD=$ROOT/build
DIST=$ROOT/dist/sqlite
SRC=$ROOT/src
SQLITE=$ROOT/third_party/sqlite

if [ -z "$BALTAM_ROOT" ]; then
    for cand in "/e/baltamatica" "/c/Program Files/baltamatica" "$HOME/baltamatica" "/opt/baltamatica"; do
        if [ -d "$cand/include/bex" ]; then BALTAM_ROOT=$cand; break; fi
    done
fi
if [ -z "$BALTAM_ROOT" ] || [ ! -d "$BALTAM_ROOT/include/bex" ]; then
    echo "找不到北太天元 SDK。请用 BALTAM_ROOT=<安装目录> 指定（需含 include/bex/bex.h）。" >&2
    exit 3
fi
echo "BALTAM_ROOT = $BALTAM_ROOT"
INC="$BALTAM_ROOT/include"

pick_cc() {
    if [ -n "$CC" ]; then echo "$CC"; return; fi
    if command -v gcc >/dev/null 2>&1; then echo "gcc"; return; fi
    if command -v clang >/dev/null 2>&1; then echo "clang"; return; fi
    if python -m ziglang version >/dev/null 2>&1; then echo "python -m ziglang cc"; return; fi
    echo ""
}
REALCC=$(pick_cc)
if [ -z "$REALCC" ]; then
    echo "未找到 C 编译器（gcc / clang / zig cc）。" >&2
    exit 4
fi
echo "CC = $REALCC"

CFLAGS="-std=c11 -O2 -fPIC -Wall -Wextra -Wno-unused-parameter"
DEFS="-DSQLITE_THREADSAFE=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_JSON1 -DSQLITE_OMIT_LOAD_EXTENSION"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*|Windows*) PLAT=win; OUT=main.dll ;;
    *) PLAT=unix; OUT=main.so ;;
esac

if [ "$PLAT" = win ]; then
    IMPORT_LIB="$BALTAM_ROOT/lib/libbex.lib"
    SYS_LIBS="-lwinmm -luuid"
    if [ ! -f "$IMPORT_LIB" ]; then
        echo "找不到导入库 $IMPORT_LIB。" >&2
        exit 5
    fi
else
    IMPORT_LIB=""
    SYS_LIBS="-lpthread -ldl -lm -lbex -L$BALTAM_ROOT/lib"
fi

mkdir -p "$BUILD" "$DIST"

need() {
    tgt=$1; shift
    [ -f "$tgt" ] || return 0
    for d in "$@"; do
        [ "$tgt" -nt "$d" ] || return 0
    done
    return 1
}

if need "$BUILD/sqlite3.o" "$SQLITE/sqlite3.c"; then
    echo "--- 编译 SQLite amalgamation（首次约 1-2 分钟）"
    $REALCC $CFLAGS $DEFS -c "$SQLITE/sqlite3.c" -I "$SQLITE" -o "$BUILD/sqlite3.o"
else
    echo "--- 跳过 sqlite3.c（产物已是最新）"
fi

echo "--- 编译引擎层 db_core.c"
$REALCC $CFLAGS $DEFS -c "$SRC/db_core.c" -I "$SRC" -I "$SQLITE" -o "$BUILD/db_core.o"

echo "--- 编译接口层 sqlite_plugin.c"
$REALCC $CFLAGS $DEFS -c "$SRC/sqlite_plugin.c" -I "$SRC" -I "$SQLITE" -I "$INC" \
    -o "$BUILD/sqlite_plugin.o"

echo "--- 链接插件 $OUT"
if [ "$PLAT" = win ]; then
    $REALCC -shared $CFLAGS "$BUILD/sqlite_plugin.o" "$BUILD/db_core.o" "$BUILD/sqlite3.o" \
        $IMPORT_LIB $SYS_LIBS -o "$BUILD/$OUT"
else
    $REALCC -shared $CFLAGS -Wl,--version-script="$ROOT/build/exports.map" \
        "$BUILD/sqlite_plugin.o" "$BUILD/db_core.o" "$BUILD/sqlite3.o" \
        $SYS_LIBS -o "$BUILD/$OUT"
fi

echo "--- 组装发布目录 dist/sqlite"
cp -f "$BUILD/$OUT" "$DIST/$OUT"
cp -f "$ROOT/config.json" "$DIST/config.json"

echo "--- 编译引擎层测试 core_test"
TESTEXE="$BUILD/core_test"
[ "$PLAT" = win ] && TESTEXE="$BUILD/core_test.exe"
$REALCC -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter $DEFS \
    "$ROOT/tests/core_test.c" "$BUILD/db_core.o" "$BUILD/sqlite3.o" \
    -I "$SRC" -I "$SQLITE" -lm -o "$TESTEXE"

echo "构建完成：dist/sqlite/$OUT（拷进主程序 plugins/ 即可），测试程序 $TESTEXE"
echo "BUILD_OK"
