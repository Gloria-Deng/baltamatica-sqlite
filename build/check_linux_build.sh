#!/bin/sh
# check_linux_build.sh —— 交叉编译验证 Linux 目标：能编译、能链接成 .so、入口符号确实导出。
# 它只覆盖编译级 + 链接级 + 导出符号；运行期由客户机那一臂负责，两档不许互相顶替。
# 用法： BALTAM_ROOT=/e/baltamatica sh build/check_linux_build.sh
#        TARGET=aarch64-linux-gnu sh build/check_linux_build.sh
#        CCV="x86_64-linux-gnu-gcc" sh build/check_linux_build.sh   （自带交叉编译器时）
# 退出码：0 判绿 / 3 缺外部输入 / 5 环境缺依赖 / 1 判红
set -e
cd "$(dirname "$0")/.."
ROOT=$(pwd)
OUT=$ROOT/build/linux_cross
TARGET=${TARGET:-x86_64-linux-gnu}
BALTAM_ROOT=${BALTAM_ROOT:-/e/baltamatica}
LOGF=$ROOT/tests/logs/linux_build_check.log
WROTE=0
vlog() {
    WROTE=1
    printf '%s\n' "$*"
    printf '%s\n' "$*" > "$LOGF"
}
trap 'if [ "$WROTE" = 0 ]; then printf "%s\n" \
    "LINUX_BUILD_NOT_ATTEMPTED 本臂中途退出（set -e），没有可引用的判决" > "$LOGF"; fi' EXIT

if [ ! -d "$BALTAM_ROOT/include/bex" ]; then
    echo "找不到北太天元 SDK 头文件（$BALTAM_ROOT/include/bex）。用 BALTAM_ROOT 指定。" >&2
    vlog "LINUX_BUILD_NOT_ATTEMPTED rc=3 缺 SDK 头文件 $BALTAM_ROOT/include/bex"
    exit 3
fi
if [ -z "$CCV" ]; then
    if ! python -m ziglang version >/dev/null 2>&1; then
        echo "DEPENDENCY-MISSING ziglang  用途：本臂的交叉编译器（python -m ziglang cc）" >&2
        echo "安装：pip install -r tools/requirements.txt；或自带交叉编译器时给 CCV=x86_64-linux-gnu-gcc" >&2
        vlog "LINUX_BUILD_NOT_ATTEMPTED rc=5 DEPENDENCY-MISSING ziglang（本臂的交叉编译器）"
        exit 5
    fi
    CCV="python -m ziglang cc"
fi

rm -rf "$OUT"
mkdir -p "$OUT"

if [ -z "${CROSS+SET}" ]; then
    CROSS="-target $TARGET"
fi
case "$CROSS" in
    *-target*) CROSSOK=1 ;;
    *)         CROSSOK=0 ;;
esac
if [ "$CROSSOK" = 0 ] && [ -z "${NATIVE_XCC:-}" ]; then
    echo "SETUP-FAIL CROSS 为空且没给 NATIVE_XCC：要么传 -target，要么点名自带三元组的交叉编译器"
    exit 3
fi
if [ "$CROSSOK" = 0 ]; then
    echo "CROSS-NATIVE 由 $CCV 自带目标三元组（调用方显式声明）"
fi
CFLAGS="-std=c11 -O2 -fPIC -Wall -Wextra -Wno-unused-parameter -D_FILE_OFFSET_BITS=64"
DEFS="-DSQLITE_THREADSAFE=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_JSON1 -DSQLITE_OMIT_LOAD_EXTENSION"

echo "--- 目标 $TARGET"
echo "--- 1/4 编译 SQLite amalgamation"
$CCV $CROSS $CFLAGS $DEFS -c third_party/sqlite/sqlite3.c -Ithird_party/sqlite -o "$OUT/sqlite3.o"
echo "--- 2/4 编译引擎层"
$CCV $CROSS $CFLAGS $DEFS -c src/db_core.c -Isrc -Ithird_party/sqlite -o "$OUT/db_core.o"
echo "--- 3/4 编译接口层（同一份平台中立的 SDK 头文件）"
$CCV $CROSS $CFLAGS $DEFS -c src/sqlite_plugin.c -Isrc -Ithird_party/sqlite \
    -I"$BALTAM_ROOT/include" -o "$OUT/sqlite_plugin.o"

echo "--- 4/4 链接共享库与引擎层测试程序"
$CCV $CROSS -shared $CFLAGS -Wl,--version-script="$ROOT/build/exports.map" \
    "$OUT/sqlite_plugin.o" "$OUT/db_core.o" "$OUT/sqlite3.o" \
    -lm -lpthread -ldl -o "$OUT/main.so"
python "$ROOT/build/elf_exports.py" "$OUT/main.so" --expect-count 3
$CCV $CROSS $CFLAGS "$ROOT/tests/core_test.c" "$OUT/db_core.o" "$OUT/sqlite3.o" \
    -Isrc -Ithird_party/sqlite -lm -lpthread -ldl -o "$OUT/core_test_linux"

python "$ROOT/build/check_artifacts.py" "$OUT"
vlog "LINUX_BUILD_OK  （本臂只判到编译 + 链接 + 导出符号；主程序内真加载真跑看 tests/logs/linux_plugin_test.log 那一臂）"
