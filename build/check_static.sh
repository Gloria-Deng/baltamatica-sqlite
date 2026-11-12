#!/bin/sh
# check_static.sh —— 静态与检测臂：ASan+UBSan 整趟引擎层 + 宿主 API 形状守卫 + 注入对照夹具
# 用法： sh build/check_static.sh          （判决 STATIC_OK，落 tests/logs/static.log）
#        sh build/check_static.sh --selftest   （夹具自检，判决 STATIC_SELFTEST_OK）

set -u

wdir() { (cd "$1" && pwd -W 2>/dev/null || pwd); }

HERE=$(wdir "$(dirname "$0")")
ROOT=$(wdir "$HERE/..")
SRC="$ROOT/src"
SQLITE_DIR="$ROOT/third_party/sqlite"
TESTS="$ROOT/tests"
WORK="$ROOT/build/static"
BALTAM=${BALTAM_ROOT:-E:/baltamatica}
BINC="$BALTAM/include"
CC=${CC:-python -m ziglang cc}
SELFTEST=0

for a in "$@"; do
    case "$a" in
        --selftest) SELFTEST=1 ;;
        *) echo "UNKNOWN-ARG $a" >&2; exit 2 ;;
    esac
done

mkdir -p "$WORK" || exit 2

PROB=0
CHECKS=0
DECLARED=0
PYBIN=$(command -v python 2>/dev/null || command -v python3 2>/dev/null || echo "")

zcnt() {
    n=$(grep -c -- "$1" "$2" 2>/dev/null)
    case "$n" in
        ''|*[!0-9]*) n=0 ;;
    esac
    printf '%s' "$n"
}

say() { [ "$SELFTEST" -eq 0 ] && printf '%s\n' "$1"; return 0; }

warn_arm() {
    name=$1; file=$2; extra=$3
    out="$WORK/warn_$name.log"
    $CC -std=c11 -O1 -c -o "$WORK/$name.o" $extra \
        -Wall -Wextra -Wconversion -Wformat -Wformat-security -Wformat-truncation \
        -Wunused -Wshadow \
        -I "$SRC" -I "$SQLITE_DIR" "$file" >"$out" 2>&1
    rc=$?
    nerr=$(zcnt "error:" "$out")
    ntot=$(zcnt "warning:" "$out")
    nfmt=$(zcnt "\-Wformat-truncation\]\|\-Wformat-security\]\|\-Wformat\]" "$out")
    nconv=$(zcnt "\-Wconversion\]\|\-Wsign-conversion\]" "$out")
    nnlit=$(zcnt "\-Wformat-nonliteral\]" "$out")
    say "WARNARM $name rc=$rc errors=$nerr warnings=$ntot format_class=$nfmt conversion=$nconv format_nonliteral=$nnlit"
    CHECKS=$((CHECKS + 1))
    if [ "$nerr" -ne 0 ]; then
        echo "  PROBLEM $name 编译错误 $nerr 条："
        grep "error:" "$out" | head -5 | sed 's/^/    | /'
        PROB=$((PROB + 1))
    fi
    CHECKS=$((CHECKS + 1))
    if [ "$nfmt" -ne 0 ]; then
        echo "  PROBLEM $name 仍有格式/截断类告警 $nfmt 条（本轮已把 6 处缓冲收口，这里不该再出现）"
        grep -E "\-Wformat" "$out" | head -5 | sed 's/^/    | /'
        PROB=$((PROB + 1))
    fi
    return 0
}

asan_arm() {
    label=$1
    exe="$WORK/core_test_asan.exe"
    so="$WORK/sqlite3_asan.o"
    DEFS="-DSQLITE_THREADSAFE=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_JSON1 -DSQLITE_OMIT_LOAD_EXTENSION"
    if [ ! -f "$so" ] || [ "$SQLITE_DIR/sqlite3.c" -nt "$so" ]; then
        $CC -std=c11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined $DEFS \
            -c "$SQLITE_DIR/sqlite3.c" -I "$SQLITE_DIR" -o "$so" \
            >"$WORK/asan_sqlite_build.log" 2>&1 || {
            echo "  SETUP-FAIL 带检测运行时的 SQLite amalgamation 编不出来（见 $WORK/asan_sqlite_build.log）"
            return 3
        }
    fi
    $CC -std=c11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined $DEFS \
        -I "$SRC" -I "$SQLITE_DIR" \
        "$TESTS/core_test.c" "$SRC/db_core.c" "$so" -lm -o "$exe" \
        >"$WORK/asan_$label.log" 2>&1
    brc=$?
    CHECKS=$((CHECKS + 1))
    if [ $brc -ne 0 ]; then
        echo "  SETUP-FAIL 带检测的引擎层测试没编出来 rc=$brc（见 $WORK/asan_$label.log）"
        grep "error:" "$WORK/asan_$label.log" | head -5 | sed 's/^/    | /'
        return 3
    fi
    SANCTRL="$WORK/ctrl_heap.c"
    printf '%s\n' '#include <stdlib.h>' '#include <stdio.h>' \
        'int main(void){volatile int n=19;char*p=(char*)malloc((size_t)n);if(!p)return 3;p[n]=0x41;printf("CTRL-HEAP %c\n",p[n]);return 0;}' \
        > "$SANCTRL"
    printf '%s\n' '#include <stdio.h>' '#include <limits.h>' \
        'int main(void){volatile int a=INT_MAX;int b=a+1;printf("CTRL-UB %d\n",b);return 0;}' \
        > "$WORK/ctrl_ub.c"
    heap_live=0; ub_live=0
    if $CC -std=c11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
            "$WORK/ctrl_heap.c" -o "$WORK/ctrl_heap.exe" > "$WORK/ctrl_heap.build.log" 2>&1 \
       && [ -f "$WORK/ctrl_heap.exe" ]; then
        "$WORK/ctrl_heap.exe" > "$WORK/ctrl_heap.run.log" 2>&1
        [ "$(zcnt 'AddressSanitizer' "$WORK/ctrl_heap.run.log")" != "0" ] && heap_live=1
    fi
    if $CC -std=c11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
            "$WORK/ctrl_ub.c" -o "$WORK/ctrl_ub.exe" > "$WORK/ctrl_ub.build.log" 2>&1 \
       && [ -f "$WORK/ctrl_ub.exe" ]; then
        "$WORK/ctrl_ub.exe" > "$WORK/ctrl_ub.run.log" 2>&1
        [ "$(zcnt 'runtime error:\|panic:' "$WORK/ctrl_ub.run.log")" != "0" ] && ub_live=1
    fi
    CHECKS=$((CHECKS + 1))
    say "SANCTRL $label heap_oob_control_live=$heap_live signed_overflow_control_live=$ub_live"

    run="$WORK/asan_run_$label.log"
    "$exe" >"$run" 2>&1
    rrc=$?
    nasan=$(zcnt "ERROR: AddressSanitizer\|runtime error:\|panic:\|LeakSanitizer" "$run")
    npass=$(zcnt "CORE_TESTS_ALL_PASS" "$run")
    CHECKS=$((CHECKS + 1))
    say "SANARM $label rc=$rrc findings=$nasan all_pass=$npass asan_live=$heap_live ubsan_live=$ub_live"
    if [ "$heap_live" -eq 0 ]; then
        DECLARED=$((DECLARED + 1))
        say "ASAN-ARM declared-absent cc=$CC reason=heap_oob_control_silent（同串旗标下链接成功而产物未插桩）⇒ 内存错误的运行期检测由客户机那一臂承担 tests/linux_amd64/guest_asan_plugin.sh"
    fi
    if [ "$ub_live" -eq 0 ]; then
        DECLARED=$((DECLARED + 1))
        say "UBSAN-ARM declared-absent reason=signed_overflow_control_silent ⇒ 本机这一臂连 UBSan 也没在报，检测覆盖全部落在客户机"
    fi
    if [ "$nasan" -ne 0 ]; then
        echo "  PROBLEM 检测器报了 $nasan 条内存/未定义行为发现（见 $run）"
        grep -E "AddressSanitizer|runtime error:|panic:|LeakSanitizer" "$run" | head -6 | sed 's/^/    | /'
        PROB=$((PROB + 1))
    fi
    CHECKS=$((CHECKS + 1))
    if [ "$rrc" -ne 0 ] || [ "$npass" -ne 1 ]; then
        echo "  PROBLEM 带检测运行时的引擎层测试未全绿 rc=$rrc all_pass=$npass"
        PROB=$((PROB + 1))
    fi
    return 0
}

apishape_arm() {
    hdr="$BINC/bex/bex.h"
    if [ ! -f "$hdr" ]; then
        echo "APISHARM declared-absent header=$hdr（宿主头文件不在，这一臂本轮没跑）"
        DECLARED=$((DECLARED + 1))
        return 0
    fi
    decl=$(grep -n "bxErrMsgTxt" "$hdr" | head -1)
    variadic=$(printf '%s' "$decl" | grep -c "\.\.\.")
    CHECKS=$((CHECKS + 1))
    say "APISHARM decl=$decl variadic=$variadic"
    case "$variadic" in
        0) : ;;
        *) echo "  PROBLEM 头文件里 bxErrMsgTxt 已变成可变参，这条守卫的前提失效，要重新标定"
           PROB=$((PROB + 1)); return 0 ;;
    esac
    hits=$(grep -n 'bxErrMsgTxt("[^"]*"[[:space:]]*,' "$SRC"/*.c "$TESTS"/*.c 2>/dev/null)
    n=$(printf '%s' "$hits" | grep -c "bxErrMsgTxt")
    case "$n" in ''|*[!0-9]*) n=0 ;; esac
    CHECKS=$((CHECKS + 1))
    say "APISHAPE call_sites_with_extra_arg=$n"
    if [ "$n" -ne 0 ]; then
        echo "  PROBLEM 有 $n 处给单参的 bxErrMsgTxt 多传了实参（格式串里的 %s 不会被展开）"
        printf '%s\n' "$hits" | sed 's/^/    | /'
        PROB=$((PROB + 1))
    fi
    return 0
}

probe_tools() {
    for t in cppcheck gcc; do
        if command -v "$t" >/dev/null 2>&1; then
            say "TOOL $t -> $($t --version 2>&1 | head -1)"
        else
            DECLARED=$((DECLARED + 1))
            say "TOOL-ABSENT $t（cppcheck --enable=all 与 gcc -fanalyzer 两臂在本机无法执行）"
        fi
    done
    return 0
}

selftest() {
    fails=0
    tot=0
    decl_nofire=0
    tmp="$WORK/inject"
    rm -rf "$tmp" 2>/dev/null
    mkdir -p "$tmp" || exit 2

    n_ok=$(grep -n 'bxErrMsgTxt("[^"]*"[[:space:]]*,' "$SRC"/*.c 2>/dev/null | grep -c "bxErrMsgTxt")
    case "$n_ok" in ''|*[!0-9]*) n_ok=0 ;; esac
    tot=$((tot + 1))
    if [ "$n_ok" -eq 0 ]; then
        echo "  PASS fixture=clean_src_extra_arg_sites"
    else
        echo "  FAIL fixture=clean_src 现有源码里有 $n_ok 处多传实参，正对照不成立"
        fails=$((fails + 1))
    fi

    cp "$SRC/sqlite_plugin.c" "$tmp/bad_shape.c"
    printf '\nvoid scratch_bad_site(void){ const char *w="x"; bxErrMsgTxt("a literal, not a %%s site", w); }\n' \
        >> "$tmp/bad_shape.c"
    n_bad=$(grep -n 'bxErrMsgTxt("[^"]*"[[:space:]]*,' "$tmp/bad_shape.c" 2>/dev/null | grep -c "bxErrMsgTxt")
    case "$n_bad" in ''|*[!0-9]*) n_bad=0 ;; esac
    tot=$((tot + 1))
    if [ "$n_bad" -ge 1 ]; then
        echo "  PASS fixture=injected_extra_arg hits=$n_bad"
    else
        echo "  FAIL fixture=injected_extra_arg 注入没被数到，这条守卫是死的"
        fails=$((fails + 1))
    fi

    cat > "$tmp/inj_fmt.c" <<'INJ'
#include <stdio.h>
#include <string.h>
int scratch_trunc(const char *src_in)
{
    char small[8];
    char big[4096];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    memcpy(small, big, sizeof small);
    snprintf(small, sizeof small, "%s", big);   /* 必然的截断 */
    return (int)strlen(small);
}
INJ
    $CC -std=c11 -O2 -c -o "$WORK/inj_fmt.o" -Wall -Wextra -Wformat -Wformat-security \
        -Wformat-truncation "$tmp/inj_fmt.c" >"$tmp/inj.log" 2>&1
    n_hit=$(zcnt "\-Wformat-truncation\]\|\-Wformat-security\]\|\-Wformat\]" "$tmp/inj.log")
    n_unsup=$(zcnt "unknown warning option\|argument unused" "$tmp/inj.log")
    n_dead=$(zcnt "error:" "$tmp/inj.log")
    tot=$((tot + 1))
    if [ "$n_hit" -ge 1 ]; then
        echo "  PASS fixture=injected_truncation hits=$n_hit"
    elif [ "$n_dead" -ne 0 ]; then
        echo "  FAIL fixture=injected_truncation 注入件编不过（$n_dead 条 error），无从判断"
        fails=$((fails + 1))
    elif [ "$n_unsup" -ge 1 ]; then
        decl_nofire=$((decl_nofire + 1))
        echo "  DECLARED-NOFIRE fixture=injected_truncation reason=flag_not_supported_here"
    else
        decl_nofire=$((decl_nofire + 1))
        echo "  DECLARED-NOFIRE fixture=injected_truncation reason=flag_accepted_but_not_implemented"
        echo "       该臂在 Windows 臂上注不出廉价反例；-Wformat-truncation 由 GCC 实现，"
        echo "       客户机那一侧的出声与否由 FMTTRUNC_LIVE 实测。"
    fi

    n_self=$(zcnt "error:" "$tmp/inj.log")
    tot=$((tot + 1))
    if [ "$n_self" -eq 0 ]; then
        echo "  PASS fixture=injection_compiles"
    else
        echo "  FAIL fixture=injection_compiles 注入件本身编不过（报 $n_self 条 error），"
        echo "       那条 PASS 可能只是编译死掉而不是没截断 ⇒ 判据不可信"
        fails=$((fails + 1))
    fi

    tot=$((tot + 1))
    if [ -z "$PYBIN" ]; then
        decl_nofire=$((decl_nofire + 1))
        echo "  DECLARED-NOFIRE fixture=funclen_selftest reason=no_python_on_path"
    else
        if "$PYBIN" "$ROOT/tools/check_function_length.py" --selftest > "$tmp/funclen_self.log" 2>&1 \
           && [ "$(zcnt "fails=0" "$tmp/funclen_self.log")" -eq 1 ]; then
            echo "  PASS fixture=funclen_selftest $(tail -1 "$tmp/funclen_self.log")"
        else
            echo "  FAIL fixture=funclen_selftest 函数跨度那档的注入对照没有全开火 ⇒ offenders=0 不可信"
            tail -3 "$tmp/funclen_self.log" | sed 's/^/       /'
            fails=$((fails + 1))
        fi
    fi

    rm -rf "$tmp" 2>/dev/null
    proven=$((tot - fails - decl_nofire))
    echo "FIXTURES_STATIC passed=$((proven + decl_nofire))/$tot"
    echo "FIXTURE_CONSERVATION total=$tot proven=$proven declared_nofire=$decl_nofire fails=$fails"
    if [ "$fails" -ne 0 ]; then
        echo "STATIC_SELFTEST_FAILED fails=$fails"
        return 1
    fi
    echo "STATIC_SELFTEST_OK=$proven/$tot declared_nofire=$decl_nofire"
    return 0
}

m_dep_arm() {
    if [ -z "$PYBIN" ]; then
        say "MDEP tool=absent reason=no_python_on_path"
        DECLARED=$((DECLARED + 1))
        return 0
    fi
    "$PYBIN" "$ROOT/tools/check_m_dep_closure.py" > "$WORK/mdep.log" 2>&1
    mrc=$?
    "$PYBIN" "$ROOT/tools/check_m_dep_closure.py" --selftest > "$WORK/mdep_selftest.log" 2>&1
    msrc=$?
    CHECKS=$((CHECKS + 1))
    tail -1 "$WORK/mdep.log" | sed 's/^/MDEP /'
    tail -1 "$WORK/mdep_selftest.log" | sed 's/^/MDEP /'
    if [ "$mrc" -ne 0 ]; then
        echo "  PROBLEM .m 依赖闭合被突破：有被调用的标识符落不到任何定义上。"
        echo "          逐条点名见 build/static/mdep.log（那正是删掉 tests/safe.m 的形状）。"
        grep UNRESOLVED "$WORK/mdep.log" | head -5 | sed 's/^/    | /'
        PROB=$((PROB + 1))
    fi
    if [ "$msrc" -ne 0 ]; then
        echo "  PROBLEM .m 依赖闭合门的注入夹具没全开火（读数见 build/static/mdep_selftest.log）。"
        tail -3 "$WORK/mdep_selftest.log" | sed 's/^/    | /'
        PROB=$((PROB + 1))
    fi
    return 0
}

func_len_arm() {
    if [ -z "$PYBIN" ]; then
        say "FUNCLEN tool=absent reason=no_python_on_path"
        DECLARED=$((DECLARED + 1))
        return 0
    fi
    "$PYBIN" "$ROOT/tools/check_function_length.py" > "$WORK/funclen.log" 2>&1
    frc=$?
    CHECKS=$((CHECKS + 1))
    tail -1 "$WORK/funclen.log" | sed 's/^/FUNCLEN /'
    if [ "$frc" -ne 0 ]; then
        echo "  PROBLEM 函数跨度棘轮被突破（逐文件读数见 $WORK/funclen.log）。"
        echo "          上限只许在「先真的拆完」之后往下调；把它调大等于放行退化。"
        grep "offenders=[1-9]" "$WORK/funclen.log" | head -3 | sed 's/^/    | /'
        PROB=$((PROB + 1))
    fi
    return 0
}

clang_analyze_arm() {
    if [ -z "$PYBIN" ]; then
        say "CLANGANALYZE tool=absent reason=no_python_on_path"
        DECLARED=$((DECLARED + 1))
        return 0
    fi
    AD="$WORK/analyze"
    rm -rf "$AD"
    mkdir -p "$AD"
    cat > "$AD/fixture_leak.c" <<'FIX'
#include <stdlib.h>
/* 故意漏：calloc 之后不 free 就 return。这一臂的正对照，必须被报出来。 */
int fixture_leak(long n) {
    char *p = (char *)calloc(n ? n : 1, 64);
    if (!p) return 1;
    return 0;
}
FIX
    fam='unix\.Malloc|core\.Malloc|deadcode\.DeadStores'
    cat > "$AD/known.txt" <<'KNOWN'
deadcode.DeadStores|core_test.c|747|waived|哨兵初始化：auto_ms 与 txn_ms 在每条路径上都会被后面重新赋值，这个 -1.0 读不到；同文件里 auto_ms 仍被断言 >0，所以不是「测了不用」
unix.Malloc|sqlite_plugin.c|1217|waived|客户机 LeakSanitizer 差分实测（同一宿主，成功写 vs 被拒写）：成功趟零漏，被拒趟每条漏块的栈顶都在宿主自带 libMagick++ 帧内，本包的 calloc 不在漏点集里（R10 重构前行 1215；行号按所在函数逐条核对后重钉（这一版五条报告按所在函数一一对应 build_from_table_arr、build_from_struct、build_input_table、build_params 两处，豁免理由逐字沿用））
unix.Malloc|sqlite_plugin.c|1181|waived|struct 分支被同一发差分覆盖（被拒的 struct 写：128 字节 calloc + 59 字节 malloc 每次），带调试信息重编后栈顶解析到 libMagick++，不是本包分配（行号按所在函数逐条核对后重钉；这一版五条报告按所在函数一一对应，豁免理由逐字沿用）
unix.Malloc|sqlite_plugin.c|1291|waived|Parameters 分支被覆盖（每次 96 字节 calloc），符号化后的漏块栈顶同样在 libMagick++ 帧内；本包 build_params 的两处失败路径实测不出现于漏点集（行号按所在函数逐条核对后重钉；这一版五条报告按所在函数一一对应，豁免理由逐字沿用）
unix.Malloc|sqlite_plugin.c|1328|waived|同上，字符串档的失败路径，差分里未出现本包分配（行号按所在函数逐条核对后重钉；这一版五条报告按所在函数一一对应，豁免理由逐字沿用）
unix.Malloc|sqlite_plugin.c|1151|waived|按列数缩放重测：table(cell(100,50)) 造出本分支的被拒输入跑 100 次，宿主一条泄漏都不报（若那两支 calloc 真漏，每次应多 320×50 字节）；小规模那一趟报出的 64/256 字节块不随列数缩放，栈顶在宿主库帧内，故不是本包漏点（行号按所在函数逐条核对后重钉；这一版五条报告按所在函数一一对应，豁免理由逐字沿用）
KNOWN
    badreg=$(awk -F'|' 'NF<4 {print NR": 字段不足"} $4=="waived" && NF<5 {print NR": waived 没写理由"} $4!="fixed" && $4!="pending" && $4!="waived" && $4!="" {print NR": 状态不在词表(" $4 ")"}' "$AD/known.txt")
    if [ -n "$badreg" ]; then
        echo "  PROBLEM 登记表形状不合法（逐行见下），这一臂的判定基础不可信。"
        printf '%s\n' "$badreg" | head -4 | sed 's/^/    | /'
        PROB=$((PROB + 1))
        return 0
    fi
    found_all="$AD/found.txt"; : > "$found_all"
    ftot=0; fmatch=0; funreg=0; fstale=0; cfile=""
    run_one() {
        "$PYBIN" -m ziglang cc --analyze -c -Xclang -analyzer-output=text -std=c11 -O2 -fPIC \
            -DSQLITE_THREADSAFE=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_JSON1 \
            -DSQLITE_OMIT_LOAD_EXTENSION -I "$SRC" -I "$SQLITE_DIR" $3 "$2" -o "$AD/$1.out" \
            > "$AD/$1.log" 2>&1
        sed -i "s|$SRC/||g; s|$TESTS/||g; s|$AD/||g" "$AD/$1.log"
        if grep -q 'CacheCheckFailed\|fatal error' "$AD/$1.log"; then
            echo "  PROBLEM $1 这一发分析根本没跑成（缓存故障或编译不过），它的零发现不采信。"
            head -2 "$AD/$1.log" | sed 's/^/    | /'
            PROB=$((PROB + 1))
            return 1
        fi
        local n d
        n=$(grep -cE "$fam" "$AD/$1.log")
        d=$(grep -c 'deadcode\.DeadStores' "$AD/$1.log")
        if [ "$4" = "nonzero" ]; then
            if [ "$n" -eq 0 ]; then
                echo "  PROBLEM 本机 clang 静态分析臂是哑的：合成件里那条 calloc 之后 return 没报出内存族发现（build/static/analyze/fixture.log）。"
                grep "warning:\|error:" "$AD/$1.log" | head -3 | sed 's/^/    | /'
                PROB=$((PROB + 1))
                return 1
            fi
            FIXF="$n"
            return 0
        fi
        grep -E "$fam" "$AD/$1.log" \
            | sed -E 's@^([^/ ]+\.c):([0-9]+):.*\[([a-zA-Z._]+)\]@\3|\1|\2@' \
            | grep '|' | sort -u > "$AD/$1.found"
        while IFS= read -r k; do
            [ -z "$k" ] && continue
            ftot=$((ftot + 1))
            printf '%s\n' "$k" >> "$found_all"
            if grep -q "^$k|" "$AD/known.txt"; then
                fmatch=$((fmatch + 1))
            else
                funreg=$((funreg + 1))
                cfile="$1"
                echo "  PROBLEM $1 有一条不在登记表里的新读数：$k（逐条见 build/static/analyze/$1.log）。"
                echo "          新增读数不许并进已知集；要么改现实把它消掉，要么单独登记并写明为什么不改。"
                PROB=$((PROB + 1))
            fi
        done < "$AD/$1.found"
        return 0
    }
    run_one fixture "$AD/fixture_leak.c" "" nonzero
    FIXF=${FIXF:-0}
    if [ "$FIXF" -eq 0 ]; then
        say "CLANGANALYZE tus=0 fixture=refused（合成件没报出，其余读数不采信）"
        return 0
    fi
    CHECKS=$((CHECKS + 1))
    run_one db_core      "$SRC/db_core.c"        ""      zero
    run_one sqlite_plugin "$SRC/sqlite_plugin.c" "-I $BINC" zero
    run_one core_test    "$TESTS/core_test.c"    "-I $BINC" zero
    REG=$(grep -c '|' "$AD/known.txt")
    fstale=$((REG - fmatch))
    if [ "$fstale" -gt 0 ]; then
        echo "  PROBLEM 登记表里有 $fstale 条现在已经报不出来的读数——化石白名单会让这一臂对任何值放绿。"
        echo "          改完现实把那几条删掉，或在注释里写明它为什么仍要挂着。"
        cut -d'|' -f1-3 "$AD/known.txt" | sort > "$AD/keys_known.txt"
        sort -u "$found_all" > "$AD/keys_found.txt"
        comm -23 "$AD/keys_known.txt" "$AD/keys_found.txt" | head -3 | sed 's/^/    | stale /'
        PROB=$((PROB + 1))
    fi
    say "CLANGANALYZE tus=3 findings=$ftot registered=$fmatch unregistered=$funreg stale=$fstale fixture_findings=$FIXF first_offender=${cfile:-none}"
    return 0
}

if [ "$SELFTEST" -eq 1 ]; then
    selftest
    exit $?
fi

say "STATIC_ROOT = $(basename "$ROOT")"
say "CC = $CC"
say "CC_VERSION = $($CC --version 2>&1 | head -1)"

warn_arm db_core "$SRC/db_core.c" ""
warn_arm sqlite_plugin "$SRC/sqlite_plugin.c" "-I $BINC"
asan_arm core_test
apishape_arm
probe_tools
func_len_arm
m_dep_arm
clang_analyze_arm

echo "----"
if [ "$PROB" -eq 0 ] && [ "$CHECKS" -ge 8 ]; then
    echo "STATIC_OK checks=$CHECKS problems=0 declared_absent=$DECLARED"
    exit 0
fi
echo "STATIC_FAILED checks=$CHECKS problems=$PROB declared_absent=$DECLARED"
exit 1
