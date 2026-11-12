/* core_test.c —— 数据引擎层（db_core）独立测试，不需要北太天元主程序。 */
#include "db_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <sys/stat.h>

static int g_pass = 0, g_fail = 0, g_total = 0;
static const char *g_case = "(none)";

static void begin(const char *name)
{
    g_case = name;
    printf("\n### %s\n", name);
    fflush(stdout);
}

static void check(int cond, const char *what)
{
    g_total++;
    if (cond) { g_pass++; printf("PASS  %s\n", what); }
    else { g_fail++; fflush(stdout); printf("FAIL  [%s] %s\n", g_case, what); }
}

static void check_eq_int(long long got, long long want, const char *what)
{
    g_total++;
    if (got == want) { g_pass++; printf("PASS  %s\n", what); }
    else { g_fail++; printf("FAIL  [%s] %s：期望 %lld，实得 %lld\n", g_case, what, want, got); }
}

static const char *S(db_status st) { return db_status_str(st); }

#ifdef _WIN32
#  include <windows.h>
static int ru8(const char *u8)
{
    WCHAR w[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, u8, -1, w, 1024) > 0) return _wremove(w);
    return remove(u8);
}
#else
#  define ru8 remove
#endif


static db_conn *must_open(const char *f, const char *m)
{
    db_status st = DB_E_INTERNAL;
    char err[512];
    db_conn *c = db_open(f, m, &st, err, sizeof err);
    if (!c) { printf("SETUP-FAIL 打开 %s(%s) 失败：%s [%s]\n", f, m ? m : "-", err, S(st)); exit(2); }
    return c;
}

/* 收尾走契约：close → release → free。
   db_conn_free 的入门条件是 refs==0（refs 由 db_conn_release 递减），
   直接 close + free 会安静地不释放本体；openconnections 的口径是「还持有
   已打开句柄的连接数」，在 close 里递减，与本体是否释放无关。
   这条助手把两件事锁成一次调用。 */
static void must_close(db_conn *c)
{
    if (!c) return;
    db_close(c);
    if (db_conn_release(c)) db_conn_free(c);
}

static void xdo(db_conn *c, const char *sql)
{
    db_result r;
    int64_t ch = 0;
    db_status st = db_execute(c, sql, NULL, 0, &ch, NULL, &r);
    if (st != DB_OK) { printf("SETUP-FAIL 执行 %s 失败：%s\n", sql, r.errmsg); exit(2); }
    db_result_clear(&r);
}

static db_status q(db_conn *c, const char *sql, db_result *r)
{
    return db_query(c, sql, NULL, 0, 0, r);
}

static db_conn *fixture(db_conn **out)
{
    db_conn *c = must_open(":memory:", NULL);
    *out = c;
    return c;
}


static void t_conn_lifecycle(void)
{
    db_conn *c;
    db_status st;
    char err[512];
    begin("T01 连接生命周期与重复关闭");
    c = db_open(":memory:", NULL, &st, err, sizeof err);
    check(c != NULL, "内存库应能打开");
    check(st == DB_OK, "状态应为 DB_OK");
    check(db_isopen(c), "刚打开应为已连接");
    check(db_close(c) == DB_OK, "第一次关闭应成功");
    check(!db_isopen(c), "关闭后 isopen 应为假");
    check(db_close(c) == DB_E_CLOSED, "重复关闭必须报 DB_E_CLOSED");
    must_close(c);
    check(db_open_count() == 0, "全部释放后存活连接数应为 0");
}

static void t_open_errors(void)
{
    db_conn *c;
    db_status st;
    char err[512];
    begin("T02 打开异常输入");
    c = db_open("", "readonly", &st, err, sizeof err);
    check(c == NULL && st == DB_E_BADARG, "空路径必须被拦截");
    must_close(c);

    c = db_open("Z:/definitely/not/exist/dir/xx.db", "readonly", &st, err, sizeof err);
    check(c == NULL && st == DB_E_PATH, "目录不存在必须报 DB_E_PATH");
    check(strstr(err, "目录") != NULL || strstr(err, "路径") != NULL, "错误信息要说明原因");
    must_close(c);

    c = db_open("Z:/no/such/dir/xx.db", "readwrite", &st, err, sizeof err);
    check(c == NULL && st == DB_E_PATH, "写模式下目录不存在也必须报 PATH");
    must_close(c);

    c = db_open("no_such_file_at_all_9988.db", "readonly", &st, err, sizeof err);
    check(c == NULL && st == DB_E_NOTFOUND, "readonly 下文件不存在必须报 NOTFOUND");
    check(strstr(err, "不存在") != NULL, "错误信息应包含「不存在」");
    must_close(c);

    c = db_open(":memory:", "frobnicate", &st, err, sizeof err);
    check(c == NULL && st == DB_E_BADARG, "未知 mode 必须被拦截");
    check(strstr(err, "readonly") != NULL, "错误信息应列出可用 mode");
    must_close(c);

    c = db_open("a\t\1b.db", "create", &st, err, sizeof err);
    check(c == NULL && st == DB_E_BADARG, "含控制字符的路径必须被拦截");
    must_close(c);
}

static void t_new_mode_and_exists(void)
{
    db_conn *c;
    db_status st;
    char err[512];
    const char *f = "t03_probe_existing.db";
    begin("T03 mode=create 与 mode=new");
    remove(f);
    c = db_open(f, "create", &st, err, sizeof err);
    check(c != NULL, "create 应能新建文件库");
    if (c) { xdo(c, "CREATE TABLE a(x INTEGER)"); must_close(c); }
    c = db_open(f, "new", &st, err, sizeof err);
    check(c == NULL && st == DB_E_EXISTS, "new 在文件已存在时必须拒绝");
    must_close(c);
    c = db_open(f, "readonly", &st, err, sizeof err);
    check(c != NULL && db_is_readonly(c), "readonly 打开应带只读标记");
    must_close(c);
    remove(f);
}

static void t_readonly_write(void)
{
    db_conn *c;
    db_result r;
    const char *f = "t04_ro.db";
    begin("T04 只读连接拒绝写");
    remove(f);
    c = must_open(f, "create");
    xdo(c, "CREATE TABLE t(i INTEGER)");
    xdo(c, "INSERT INTO t VALUES (1)");
    must_close(c);

    c = must_open(f, "readonly");
    memset(&r, 0, sizeof r);
    check(db_execute(c, "INSERT INTO t VALUES (2)", NULL, 0, NULL, NULL, &r) == DB_E_READONLY,
          "只读连接写操作必须报 DB_E_READONLY");
    check(strstr(r.errmsg, "只读") != NULL, "错误信息要写明只读");
    check(q(c, "SELECT * FROM t", &r) == DB_OK, "只读连接应能查询");
    check(r.nrows == 1, "只读查询结果应为 1 行");
    db_result_clear(&r);
    must_close(c);
    remove(f);
}

static void t_perm_denied(void)
{
    db_conn *c;
    db_status st = DB_OK;
    char err[512], omsg[512];
    const char *f = "t04b_perm.db";
    int refused_at_open, write_refused = 0;
    begin("T04b 文件系统权限不足必须拒绝并给原因");
    remove(f);
    c = must_open(f, "create");
    xdo(c, "CREATE TABLE t(i INTEGER)");
    must_close(c);
    memset(err, 0, sizeof err);
    memset(omsg, 0, sizeof omsg);
    check(chmod(f, 0444) == 0, "夹具必须真的把测试库置成不可写");
    c = db_open(f, "readwrite", &st, err, sizeof err);
    refused_at_open = (c == NULL);
    if (!refused_at_open) {
        db_result r2;
        memset(&r2, 0, sizeof r2);
        write_refused = (db_execute(c, "INSERT INTO t VALUES (2)", NULL, 0, NULL, NULL, &r2) != DB_OK);
        snprintf(omsg, sizeof omsg, "%s", r2.errmsg);
        db_result_clear(&r2);
        must_close(c);
    }
    printf("MEASURE perm refused_at_open=%d st=%d write_refused=%d msg=%s\n",
           refused_at_open, (int)st, write_refused, refused_at_open ? err : omsg);
    check(refused_at_open && st == DB_E_PERM, "权限不足必须在开库时就被拒并报 DB_E_PERM（实测 st=4；不是等首次写才发现）");
    check(strstr(err, "权限不足") != NULL && strlen(err) > 0, "错误信息要带官方点名的「权限不足」字样");
    check(chmod(f, 0644) == 0, "收尾必须恢复写权限");
    check(remove(f) == 0, "测试库必须能被清掉（不然是构建中间物）");
}

static void t_types_and_nulls(void)
{
    db_conn *c = NULL;
    db_result r;
    db_status st;
    begin("T05 类型映射与空值");
    fixture(&c);
    xdo(c, "CREATE TABLE s(i INTEGER, r REAL, t TEXT, b BLOB, n NUMERIC, bo BOOLEAN)");
    xdo(c, "INSERT INTO s VALUES (1, 1.5, '甲', X'00FF10', 2, 1)");
    xdo(c, "INSERT INTO s VALUES (NULL, NULL, NULL, NULL, NULL, NULL)");
    xdo(c, "INSERT INTO s VALUES (3, 4, '乙', X'1122', 5.5, 0)");
    st = q(c, "SELECT * FROM s", &r);
    check(st == DB_OK, "查询应成功");
    check(r.ncols == 6 && r.nrows == 3, "形状应为 6 列 3 行");
    check(r.cols[0].kind == DB_COL_INT64, "INTEGER 列应为 int64");
    check(r.cols[0].nnull == 1, "INTEGER 列应有 1 个空值");
    check(r.cols[0].isnull[1] == 1, "第 2 行应为空");
    check(r.cols[0].i64[0] == 1 && r.cols[0].i64[2] == 3, "非空整数取值正确");
    check(r.cols[1].kind == DB_COL_DOUBLE, "REAL 列应为 double");
    check(isnan(r.cols[1].f64[1]), "double 列的空值应为 NaN");
    check(r.cols[2].kind == DB_COL_TEXT, "TEXT 列应为 string");
    check(strcmp((char *)r.cols[2].obj[0], "甲") == 0, "中文文本应原样往返");
    check(r.cols[2].obj[1] == NULL, "文本空值应存成 NULL 指针");
    check(r.cols[3].kind == DB_COL_BLOB, "BLOB 列应为 blob");
    {
        const unsigned char *bp = (const unsigned char *)r.cols[3].obj[0];
        check(r.cols[3].olen[0] == 3 && bp[0] == 0x00 && bp[1] == 0xFF && bp[2] == 0x10,
              "blob 字节应逐位相同");
    }
    check(r.cols[4].kind == DB_COL_DOUBLE, "NUMERIC 声明列应为 double");
    check(r.cols[5].kind == DB_COL_LOGICAL, "BOOLEAN 声明列应为 logical");
    db_result_clear(&r);
    must_close(c);
}

static void t_promotion_and_bigint(void)
{
    db_conn *c = NULL;
    db_result r;
    begin("T06 动态类型提升与大整数");
    fixture(&c);
    xdo(c, "CREATE TABLE m(v)");
    xdo(c, "INSERT INTO m VALUES (1)");
    xdo(c, "INSERT INTO m VALUES ('文本')");
    xdo(c, "INSERT INTO m VALUES (2.5)");
    check(q(c, "SELECT v FROM m", &r) == DB_OK, "查询混合列应成功");
    check(r.cols[0].kind == DB_COL_TEXT, "整数混入文本必须提升为 string（不丢数据）");
    check(strcmp((char *)r.cols[0].obj[0], "1") == 0, "提升后原整数值应可表示");
    check(strcmp((char *)r.cols[0].obj[1], "文本") == 0, "文本保持");
    db_result_clear(&r);

    xdo(c, "CREATE TABLE big(v INTEGER)");
    xdo(c, "INSERT INTO big VALUES (9007199254740993)");
    xdo(c, "INSERT INTO big VALUES (-9007199254740993)");
    check(q(c, "SELECT v FROM big", &r) == DB_OK, "大整数查询应成功");
    check(r.cols[0].kind == DB_COL_INT64, "超出 2^53 的整数列必须保持 int64");
    check(r.cols[0].i64[0] == 9007199254740993LL, "大整数必须逐位精确");
    check(r.cols[0].int_min == -9007199254740993LL && r.cols[0].int_max == 9007199254740993LL,
          "取值范围统计应正确");
    puts("M1 clear");
    db_result_clear(&r);
    puts("M2 create d");
    xdo(c, "CREATE TABLE d(v)");
    puts("M3 insert 2.5");
    xdo(c, "INSERT INTO d VALUES (2.5)");
    puts("M4 insert 7");
    xdo(c, "INSERT INTO d VALUES (7)");
    puts("M5 select d");
    check(q(c, "SELECT v FROM d", &r) == DB_OK, "混入实数的整数列查询成功");
    puts("M6 已取回结果");
    check(r.cols[0].kind == DB_COL_DOUBLE, "出现非整数后整列应提升为 double");
    check(r.cols[0].f64[1] == 7.0, "提升为 double 后整数值不变");
    db_result_clear(&r);
    must_close(c);
}

static void t_bind_and_injection(void)
{
    db_conn *c = NULL;
    db_result r;
    db_value p[3];
    int64_t ch = -1;
    begin("T07 参数绑定与注入防护");
    fixture(&c);
    xdo(c, "CREATE TABLE p(id INTEGER, name TEXT, pic BLOB)");
    db_value_set_int(&p[0], 7);
    db_value_set_text(&p[1], "Robert'); DROP TABLE p;--");
    db_value_set_blob(&p[2], "\0\1\2", 3);
    p[1].kind = DB_COL_TEXT;
    check(db_execute(c, "INSERT INTO p VALUES (?1, ?2, ?3)", p, 3, &ch, NULL, &r) == DB_OK,
          "带参插入应成功");
    check(ch == 1, "改动行数应为 1");
    db_result_clear(&r);
    check(q(c, "SELECT name FROM p", &r) == DB_OK, "回读应成功");
    check(strcmp((char *)r.cols[0].obj[0], "Robert'); DROP TABLE p;--") == 0,
          "恶意文本必须作为数据入库，不得改变语句结构");
    db_result_clear(&r);
    check(db_table_exists(c, "p"), "表 p 不应被注入删除");

    check(db_execute(c, "INSERT INTO p VALUES (?1, ?2, ?3)", p, 2, NULL, NULL, &r) == DB_E_BADARG,
          "参数不足必须报错");
    check(strstr(r.errmsg, "参数不足") != NULL, "错误信息应说明参数不足");
    db_result_clear(&r);
    {
        db_value one[1];
        db_value_set_int(one, 1);
        check(db_execute(c, "INSERT INTO p VALUES (?1)", one, 1, NULL, NULL, &r) == DB_E_SQL,
              "列数与占位符数不匹配必须由 SQLite 报错（而不是静默写入）");
        db_result_clear(&r);
    }
    {
        const char *evil = "t\" ; DROP TABLE p; --";
        check(!db_table_exists(c, evil), "注入型表名不应被判为存在");
        check(db_read_table(c, evil, NULL, 0, NULL, 0, 0, &r) == DB_E_NOTABLE,
              "不存在的表必须报 NOTABLE 而不是执行注入");
        db_result_clear(&r);
        check(db_table_exists(c, "p"), "p 表仍然存在（未被注入波及）");
    }
    must_close(c);
}

static void t_write_table(void)
{
    db_conn *c = NULL;
    db_result r;
    int64_t written = 0;
    db_icolumn cols[3];
    db_table data;
    int64_t iv[3] = {1, 2, 3};
    double fv[3] = {1.25, 2.5, 3.75};
    const char *tv[3] = {"a", "b", NULL};
    uint8_t nl[3] = {0, 0, 1};
    begin("T08 表写入策略");
    fixture(&c);
    memset(cols, 0, sizeof cols);
    cols[0].name = "id"; cols[0].kind = DB_COL_INT64; cols[0].n = 3; cols[0].i64 = iv;
    cols[1].name = "val"; cols[1].kind = DB_COL_DOUBLE; cols[1].n = 3; cols[1].f64 = fv;
    cols[2].name = "nm"; cols[2].kind = DB_COL_TEXT; cols[2].n = 3;
    cols[2].obj = (const void *const *)tv; cols[2].isnull = nl;
    data.cols = cols; data.ncols = 3; data.nrows = 3;

    check(db_write_table(c, "w1", &data, DB_IF_APPEND, 0, &written, &r) == DB_OK, "自动建表写入应成功");
    check(written == 3, "应写入 3 行");
    db_result_clear(&r);
    check(q(c, "SELECT * FROM w1", &r) == DB_OK, "回读应成功");
    check(r.nrows == 3 && r.ncols == 3, "形状 3x3");
    check(r.cols[2].isnull[2] == 1, "文本列的 NULL 应入库为 SQL NULL");
    db_result_clear(&r);

    check(db_write_table(c, "w1", &data, DB_IF_APPEND, 0, &written, &r) == DB_OK, "追加应成功");
    check(written == 3, "追加行数 3");
    db_result_clear(&r);
    check(q(c, "SELECT COUNT(*) FROM w1", &r) == DB_OK, "计数查询成功");
    check(r.cols[0].i64[0] == 6, "追加后应共 6 行");
    db_result_clear(&r);

    check(db_write_table(c, "w1", &data, DB_IF_ERROR, 0, &written, &r) == DB_E_SCHEMA,
          "IfExists='error' 在表已存在时必须报错");
    db_result_clear(&r);
    check(db_write_table(c, "w1", &data, DB_IF_REPLACE, 0, &written, &r) == DB_OK, "replace 应成功");
    db_result_clear(&r);
    check(q(c, "SELECT COUNT(*) FROM w1", &r) == DB_OK, "replace 后计数成功");
    check(r.cols[0].i64[0] == 3, "replace 应把表重建为 3 行");
    db_result_clear(&r);

    check(db_write_table(c, "w1", &data, DB_IF_APPEND, 1, &written, &r) == DB_OK, "Truncate 写入应成功");
    db_result_clear(&r);
    check(q(c, "SELECT COUNT(*) FROM w1", &r) == DB_OK, "计数成功");
    check(r.cols[0].i64[0] == 3, "Truncate 后仍是 3 行");
    db_result_clear(&r);

    {
        db_icolumn bad[2];
        db_table bt;
        memcpy(bad, cols, sizeof bad);
        bad[1].n = 2;
        bt.cols = bad; bt.ncols = 2; bt.nrows = 3;
        check(db_write_table(c, "w2", &bt, DB_IF_APPEND, 0, &written, &r) == DB_E_SCHEMA,
              "列行数不一致必须报 SCHEMA");
        check(strstr(r.errmsg, "不一致") != NULL, "错误信息应指出不一致");
        db_result_clear(&r);
    }
    check(db_write_table(c, "", &data, DB_IF_APPEND, 0, &written, &r) == DB_E_BADARG,
          "空表名必须被拦截");
    must_close(c);
}

static void t_txn_nesting(void)
{
    db_conn *c = NULL;
    db_result r;
    begin("T09 事务与嵌套回滚");
    fixture(&c);
    xdo(c, "CREATE TABLE t(i INTEGER)");
    check(db_begin(c, NULL) == DB_OK, "外层 begin");
    check(db_txn_depth(c) == 1, "深度应为 1");
    xdo(c, "INSERT INTO t VALUES (1)");
    check(db_begin(c, NULL) == DB_OK, "内层 begin（savepoint）");
    check(db_txn_depth(c) == 2, "深度应为 2");
    xdo(c, "INSERT INTO t VALUES (2)");
    check(db_rollback(c) == DB_OK, "内层 rollback");
    check(db_txn_depth(c) == 1, "回滚到保存点后深度应回到 1");
    xdo(c, "INSERT INTO t VALUES (3)");
    check(db_commit(c) == DB_OK, "内层再开一层前的外层 commit");
    check(db_txn_depth(c) == 0, "提交后深度应为 0");
    check(q(c, "SELECT i FROM t ORDER BY i", &r) == DB_OK, "查询成功");
    check(r.nrows == 2, "只剩 1 和 3 两行");
    check(r.cols[0].i64[0] == 1 && r.cols[0].i64[1] == 3, "内层回滚只撤销保存点之后的写入");
    db_result_clear(&r);
    check(db_commit(c) == DB_E_SQL, "无事务时 commit 必须报错");
    check(db_rollback(c) == DB_E_SQL, "无事务时 rollback 必须报错");

    check(db_begin(c, NULL) == DB_OK, "L1 begin");
    xdo(c, "INSERT INTO t VALUES (10)");
    check(db_begin(c, NULL) == DB_OK, "L2 begin");
    xdo(c, "INSERT INTO t VALUES (20)");
    check(db_begin(c, NULL) == DB_OK, "L3 begin");
    xdo(c, "INSERT INTO t VALUES (30)");
    check(db_rollback(c) == DB_OK, "L3 rollback");
    check(db_commit(c) == DB_OK, "L2 commit");
    check(db_commit(c) == DB_OK, "L1 commit");
    check(q(c, "SELECT COUNT(*) FROM t", &r) == DB_OK, "计数成功");
    check(r.cols[0].i64[0] == 4, "应为 1,3,10,20 共 4 行");
    db_result_clear(&r);
    must_close(c);
}

static void t_query_errors_and_limits(void)
{
    db_conn *c = NULL;
    db_result r;
    db_status st;
    begin("T10 SQL 错误、非查询语句与行数上限");
    fixture(&c);
    xdo(c, "CREATE TABLE e(i INTEGER)");
    xdo(c, "INSERT INTO e VALUES (1),(2),(3),(4),(5)");
    check(q(c, "SELECT * FROM e", &r) == DB_OK, "正常查询");
    check(r.nrows == 5 && !r.truncated, "未截断");
    db_result_clear(&r);
    check(db_query(c, "SELECT * FROM e", NULL, 0, 2, &r) == DB_OK, "带上限查询");
    check(r.nrows == 2 && r.truncated, "应被截断到 2 行");
    db_result_clear(&r);
    check(q(c, "SELEKT * FORM e", &r) == DB_E_SQL, "语法错误必须报 DB_E_SQL");
    check(strlen(r.errmsg) > 0, "语法错误要有信息");
    db_result_clear(&r);
    check(db_query(c, "INSERT INTO e VALUES (9)", NULL, 0, 0, &r) == DB_E_BADARG,
          "fetch 遇到不返回结果集的语句要给出明确提示");
    check(strstr(r.errmsg, "execute") != NULL, "提示应指向 execute");
    db_result_clear(&r);
    check(db_query(c, "SELECT 1; SELECT 2", NULL, 0, 0, &r) == DB_E_BADARG, "多条语句不得静默只跑第一条");
    db_result_clear(&r);
    check(q(c, "", &r) == DB_E_BADARG, "空 SQL 必须报错");
    db_result_clear(&r);
    check(db_query(c, "SELECT * FROM e WHERE i>?1", NULL, 0, 0, &r) == DB_E_BADARG,
          "有占位符却不给参数必须报错");
    db_result_clear(&r);
    check(q(c, "SELECT * FROM e WHERE i<0", &r) == DB_OK, "空结果集应成功");
    check(r.nrows == 0 && r.ncols == 1, "空结果集要保留列信息");
    db_result_clear(&r);
    st = q(c, "SELECT i AS \"有 空 格\", i*2 AS \"引号\"\"号\" FROM e WHERE 0", &r);
    check(st == DB_OK, "含空格/引号的列别名应能建出");
    if (st == DB_OK && r.ncols == 2) {
        check(strstr(r.cols[0].name, " ") != NULL, "列名空格应保留");
        check(strcmp(r.cols[1].name, "引号\"号") == 0, "列名里的双引号应还原成一个");
        db_result_clear(&r);
    } else {
        check(0, "别名结果形状不对（列数不是 2）");
    }
    must_close(c);
}

static void mk_opts_table(db_conn *c)
{
    xdo(c, "CREATE TABLE emp(id INTEGER PRIMARY KEY, name TEXT, dept TEXT, salary REAL)");
    xdo(c, "INSERT INTO emp VALUES (1,'张三','研发',100.5)");
    xdo(c, "INSERT INTO emp VALUES (2,'李四','研发',100.5)");
    xdo(c, "INSERT INTO emp VALUES (3,'王五','市场',80.0)");
    xdo(c, "INSERT INTO emp VALUES (4,'赵六',NULL,NULL)");
}

static void t_options(void)
{
    db_conn *c = NULL;
    db_options o;
    db_result r;
    const char *sel[2];
    char *wt[4];
    begin("T11 databaseImportOptions");
    fixture(&c);
    mk_opts_table(c);

    check(db_options_probe(c, "emp", &o) == DB_OK, "表名探测应成功");
    check(!o.is_query, "表名探测 is_query=0");
    check(o.ncol == 4, "应探测到 4 列");
    check(strcmp(o.var_names[1], "name") == 0, "列名数组正确");
    check(strcmp(o.var_types[0], "logical") == 0 || strcmp(o.var_types[0], "int64") == 0,
          "id 列类型建议应为整数族");
    db_options_clear(&o);

    check(db_options_probe(c, "SELECT id, dept AS 部门 FROM emp", &o) == DB_OK, "SQL 探测应成功");
    check(o.is_query, "SQL 探测 is_query=1");
    check(o.ncol == 2, "SQL 应探测到 2 列");
    db_options_clear(&o);

    check(db_options_probe(c, "nosuchtable", &o) == DB_E_NOTABLE, "不存在的 source 必须报错");

    {
        char longq[DB_SOURCE_MAX + 64];
        size_t k, n1, n2;
        const char *head = "SELECT id FROM emp WHERE 1=1 AND name <> '";
        strcpy(longq, head);
        for (k = strlen(longq); k < 600; k++) longq[k] = 'x';
        strcpy(longq + k, "'");
        n1 = strlen(longq);
        check(db_options_probe(c, longq, &o) == DB_OK,
              "600 字节量级的 SELECT 应被接受（不再按表名上限拒）");
        check(o.is_query && strlen(o.source) == n1,
              "DataSource 必须原样保住整条长语句（既不截断也不换行）");
        db_options_clear(&o);
        check(db_options_probe(c, "SELECT id,\n       name\nFROM emp", &o) == DB_OK,
              "写成多行的 SELECT 应被接受（换行是排版不是控制字符）");
        db_options_clear(&o);
        for (k = strlen(head); k < (size_t)DB_SOURCE_MAX + 8; k++) longq[k] = 'y';
        strcpy(longq + DB_SOURCE_MAX + 8, "'");
        n2 = strlen(longq);
        check(n2 > (size_t)(sizeof o.stmt - 1),
              "超长那一档的夹具本身必须真的超出语句缓冲（否则它没在测这一档）");
        check(db_options_probe(c, longq, &o) == DB_E_BADARG,
              "超出语句缓冲上限的 SELECT 必须明确拒绝而不是截断后执行");
        check(strstr(db_last_error(c), "超过上限") != NULL,
              "拒绝理由要点名长度上限（报成类型不对会把人引去改错地方）");
        db_options_clear(&o);
    }

    check(db_options_probe(c, "emp", &o) == DB_OK, "重新探测");
    sel[0] = "name"; sel[1] = "salary";
    o.selected = (char **)sel; o.nsel = 2;
    check(db_read_with_options(c, &o, &r) == DB_OK, "按选择列读取应成功");
    check(r.ncols == 2 && strcmp(r.cols[0].name, "name") == 0, "只保留选中的 2 列且顺序一致");
    db_result_clear(&r);
    o.selected = NULL; o.nsel = 0;
    db_options_clear(&o);

    check(db_options_probe(c, "emp", &o) == DB_OK, "探测");
    o.exclude_duplicates = 1;
    check(db_read_with_options(c, &o, &r) == DB_OK, "去重读取成功");
    check(r.nrows == 4, "全列去重后仍是 4 行（各行互不相同）");
    db_result_clear(&r);
    db_options_clear(&o);

    check(db_options_probe(c, "SELECT dept FROM emp", &o) == DB_OK, "探测单列");
    o.exclude_duplicates = 1;
    check(db_read_with_options(c, &o, &r) == DB_OK, "单列去重成功");
    check(r.nrows == 3, "dept 去重后应为 3 行（研发/市场/NULL）");
    db_result_clear(&r);
    db_options_clear(&o);

    check(db_options_probe(c, "emp", &o) == DB_OK, "探测");
    db_value_set_double(&o.fills[3], -1.0);
    check(db_read_with_options(c, &o, &r) == DB_OK, "填充读取成功");
    check(r.cols[3].f64[3] == -1.0 && !r.cols[3].isnull[3], "salary 的 NULL 应被填成 -1");
    db_result_clear(&r);
    db_options_clear(&o);

    check(db_options_probe(c, "emp", &o) == DB_OK, "探测");
    wt[0] = "string"; wt[1] = "string"; wt[2] = "string"; wt[3] = "string";
    o.want_types = wt;
    check(db_read_with_options(c, &o, &r) == DB_OK, "全部转字符串应成功");
    check(r.cols[0].kind == DB_COL_TEXT && strcmp((char *)r.cols[0].obj[0], "1") == 0,
          "id 转字符串后应为 \"1\"");
    db_result_clear(&r);
    o.want_types = NULL;
    db_options_clear(&o);

    check(db_options_probe(c, "SELECT 1 AS \"1st\", 2 AS \"a b\", 3 AS \"\", 4 AS \"@@\"", &o) == DB_OK,
          "探测怪异列名");
    o.naming_rule = DB_NAME_MODIFY;
    check(db_read_with_options(c, &o, &r) == DB_OK, "modify 规则读取成功");
    check(r.cols[0].name[0] == '_', "数字开头要加下划线前缀");
    check(strchr(r.cols[1].name, '_') != NULL, "空格要变成下划线");
    db_result_clear(&r);
    o.naming_rule = DB_NAME_FILTER;
    check(db_read_with_options(c, &o, &r) == DB_OK, "filter 规则读取成功");
    check(strcmp(r.cols[1].name, "ab") == 0, "filter 应删掉非法字符");
    check(r.cols[2].name[0] != '\0' && !strchr(r.cols[2].name, '?'),
          "全非法列名要有可用兜底名且不含非法字符");
    db_result_clear(&r);
    db_options_clear(&o);

    check(db_options_probe(c, "emp", &o) == DB_OK, "探测");
    o.max_rows = 2;
    check(db_read_with_options(c, &o, &r) == DB_OK, "限行读取成功");
    check(r.nrows == 2 && r.truncated, "应截断为 2 行");
    db_result_clear(&r);
    db_options_clear(&o);
    must_close(c);
}

static void t_introspection_and_config(void)
{
    db_conn *c = NULL;
    db_result r;
    db_value v, g;
    char err[512];
    begin("T12 元数据与连接配置");
    fixture(&c);
    mk_opts_table(c);
    check(db_list_tables(c, &r) == DB_OK, "列表应成功");
    check(r.nrows == 1 && strcmp((char *)r.cols[0].obj[0], "emp") == 0, "只有一张表 emp");
    db_result_clear(&r);
    check(db_list_columns(c, "emp", &r) == DB_OK, "列信息应成功");
    check(r.nrows == 4, "emp 有 4 列");
    db_result_clear(&r);
    check(db_list_columns(c, "nope", &r) == DB_E_NOTABLE, "不存在的表要报错");
    db_result_clear(&r);

    check(db_set_option(c, "frobnicate", NULL, err, sizeof err) == DB_E_NOTSUP,
          "未知配置项必须报 NOTSUP 并列出可用项");
    check(strstr(err, "BusyTimeout") != NULL, "错误信息应列出可用配置项");
    db_value_set_int(&v, 1234);
    check(db_set_option(c, "BusyTimeout", &v, err, sizeof err) == DB_OK, "设置 BusyTimeout");
    check(db_get_option(c, "busytimeout", &g, err, sizeof err) == DB_OK, "读取 BusyTimeout");
    check(g.kind == DB_COL_INT64 && g.i64 == 1234, "回读值应为 1234");
    check(db_get_option(c, "journalmode", &g, err, sizeof err) == DB_OK, "读 journal_mode");
    check(g.kind == DB_COL_TEXT && strcmp(g.text, "memory") == 0, "内存库 journal 应为 memory");
    db_value_set_text(&v, "wal");
    check(db_set_option(c, "JournalMode", &v, err, sizeof err) == DB_E_SQL ||
          db_set_option(c, "JournalMode", &v, err, sizeof err) == DB_OK,
          "内存库设 wal 要么明确失败要么成功，不得崩溃");
    check(db_set_option(c, "CaseSensitiveLike", &(db_value){0}, err, sizeof err) == DB_OK,
          "CaseSensitiveLike 关闭应成功");
    must_close(c);
}

static void t_utf8_and_file_db(void)
{
    db_conn *c;
    db_result r;
    db_status st;
    char err[512];
    const char *f = "中文数据库名_测试.db";
    begin("T13 中文文件名与中文标识符");
    ru8(f);
    c = db_open(f, "create", &st, err, sizeof err);
    check(c != NULL, "中文文件名应能创建");
    if (!c) return;
    xdo(c, "CREATE TABLE 温度表(时间点 TEXT, 数值 REAL)");
    xdo(c, "INSERT INTO 温度表 VALUES ('t1', 23.5), ('t2', 24.0)");
    check(q(c, "SELECT * FROM 温度表 ORDER BY 时间点", &r) == DB_OK, "中文表名列名查询应成功");
    check(r.nrows == 2 && r.cols[1].f64[0] == 23.5, "取值正确");
    db_result_clear(&r);
    check(db_close(c) == DB_OK, "关闭");
    must_close(c);
    c = db_open(f, "readonly", &st, err, sizeof err);
    check(c != NULL, "中文文件名应能重新打开");
    if (c) { must_close(c); }
    ru8(f);
    ru8("中文数据库名_测试.db-wal");
    ru8("中文数据库名_测试.db-shm");
}

static void t_leak(void)
{
    int i;
    begin("T14 连接资源不泄露");
    for (i = 0; i < 25; i++) {
        db_conn *c = must_open(":memory:", NULL);
        xdo(c, "CREATE TABLE t(x)");
        xdo(c, "INSERT INTO t VALUES (1)");
        {
            db_result r;
            q(c, "SELECT * FROM t", &r);
            db_result_clear(&r);
        }
        must_close(c);
    }
    check(db_open_count() == 0, "25 轮开关之后存活连接数应为 0");
    for (i = 0; i < 5; i++) {
        db_conn *c = must_open(":memory:", NULL);
        must_close(c);
    }
    check(db_open_count() == 0, "只 free 未 close 时也要释放句柄");
}

static double ms_since(clock_t t0)
{
    return (double)(clock() - t0) * 1000.0 / (double)CLOCKS_PER_SEC;
}

static void t_bulk_perf(void)
{
    db_conn *c = NULL;
    db_result r;
    double w_ms, r_ms, auto_ms, txn_ms;
    clock_t tk;
    int i;
    begin("T15 批量读写（报告型用例，不做机器相关断言）");
    fixture(&c);
    xdo(c, "CREATE TABLE bulk(i INTEGER, t TEXT, v REAL)");
    tk = clock();
    check(db_begin(c, NULL) == DB_OK, "批量插入开事务");
    {
        db_value p[3];
        for (i = 0; i < 20000; i++) {
            char nm[32];
            snprintf(nm, sizeof nm, "行%d", i);
            db_value_set_int(&p[0], i);
            db_value_set_text(&p[1], nm);
            db_value_set_double(&p[2], i * 0.5);
            if (db_execute(c, "INSERT INTO bulk VALUES (?1,?2,?3)", p, 3, NULL, NULL, &r) != DB_OK)
                break;
            db_result_clear(&r);
        }
    }
    check(db_commit(c) == DB_OK, "提交批量插入");
    w_ms = ms_since(tk);
    check(q(c, "SELECT COUNT(*) AS n FROM bulk", &r) == DB_OK, "计数");
    check(r.cols[0].i64[0] == 20000, "应有 20000 行");
    db_result_clear(&r);
    tk = clock();
    check(q(c, "SELECT * FROM bulk", &r) == DB_OK, "全表读取");
    r_ms = ms_since(tk);
    check(r.nrows == 20000, "结果集行数一致");
    check(r.cols[2].kind == DB_COL_DOUBLE && r.cols[2].f64[19999] == 9999.5, "末行取值正确");
    db_result_clear(&r);

    auto_ms = txn_ms = -1.0;
    {
        db_conn *f = must_open("core_perf_txn.db", "create");
        xdo(f, "CREATE TABLE arm(i INTEGER)");
        tk = clock();
        for (i = 0; i < 200; i++) {
            db_value p[1];
            db_value_set_int(&p[0], i);
            if (db_execute(f, "INSERT INTO arm VALUES (?1)", p, 1, NULL, NULL, &r) != DB_OK) break;
            db_result_clear(&r);
        }
        auto_ms = ms_since(tk);
        tk = clock();
        if (db_begin(f, NULL) == DB_OK) {
            for (i = 200; i < 400; i++) {
                db_value p[1];
                db_value_set_int(&p[0], i);
                if (db_execute(f, "INSERT INTO arm VALUES (?1)", p, 1, NULL, NULL, &r) != DB_OK) break;
                db_result_clear(&r);
            }
            db_commit(f);
        }
        txn_ms = ms_since(tk);
        db_result_clear(&r);
        must_close(f);
        remove("core_perf_txn.db");
        remove("core_perf_txn.db-wal");
        remove("core_perf_txn.db-journal");
    }

    if (!(w_ms > 0.0 && r_ms > 0.0 && auto_ms > 0.0)) {
        printf("SETUP-FAIL 计时读数出现 0：写 %.4f ms、读 %.4f ms、逐条 %.4f ms"
               " —— 报告字段不可信，先修计时再出日志\n", w_ms, r_ms, auto_ms);
        fflush(stdout);
        exit(2);
    }
    printf("INFO  [%s] 内存库 2 万行：写入 %.0f ms、全表读取 %.0f ms（仅报告，不断言，依赖机器）\n",
           g_case, w_ms, r_ms);
    if (txn_ms > 0.0)
        printf("INFO  [%s] 文件库事务对照：各 200 行，逐条自动提交 %.0f ms vs 单事务批量 %.0f ms"
               "（前者是后者的 %.1f 倍；只报告，磁盘与杀软会改变倍率）\n",
               g_case, auto_ms, txn_ms, auto_ms / txn_ms);
    else
        printf("INFO  [%s] 文件库事务对照：逐条自动提交 %.0f ms，批量侧低于本机计时精度（%.4f ms），"
               "故不印倍率\n", g_case, auto_ms, txn_ms);
    must_close(c);
}


#ifdef _WIN32
#  include <process.h>
#  include <windows.h>
   typedef uintptr_t db_thread_t;
#  define THREAD_CALL unsigned __stdcall
   static int th_start(db_thread_t *t, THREAD_CALL (*fn)(void *), void *arg)
   {
       *t = _beginthreadex(NULL, 0, (unsigned (__stdcall *)(void *))fn, arg, 0, NULL);
       return *t != 0 ? 0 : 1;
   }
   static void th_join(db_thread_t t) { WaitForSingleObject((HANDLE)t, INFINITE); CloseHandle((HANDLE)t); }
#else
#  include <pthread.h>
   typedef pthread_t db_thread_t;
#  define THREAD_CALL void *
   static int th_start(db_thread_t *t, THREAD_CALL (*fn)(void *), void *arg)
   {
       return pthread_create(t, NULL, (void *(*)(void *))fn, arg);
   }
   static void th_join(db_thread_t t) { pthread_join(t, NULL); }
#endif

#define NTHREAD 8
#define NROWS   200

typedef struct {
    int      id;
    int      ok;
    db_conn *shared;
    long long total;
} thread_arg;

static THREAD_CALL worker_own(void *a)
{
    thread_arg *t = (thread_arg *)a;
    db_conn *c = NULL;
    db_result r;
    int i;
    char sql[64];
    t->ok = 0;
    c = db_open(":memory:", NULL, NULL, NULL, 0);
    if (!c) return (0);
    snprintf(sql, sizeof sql, "CREATE TABLE w%d(x INTEGER)", t->id);
    if (db_execute(c, sql, NULL, 0, NULL, NULL, &r) != DB_OK) { db_result_clear(&r); must_close(c); return (0); }
    db_result_clear(&r);
    db_begin(c, NULL);
    for (i = 0; i < NROWS; i++) {
        db_value v;
        db_value_set_int(&v, i);
        snprintf(sql, sizeof sql, "INSERT INTO w%d VALUES (?1)", t->id);
        if (db_execute(c, sql, &v, 1, NULL, NULL, &r) != DB_OK) { db_result_clear(&r); db_rollback(c); must_close(c); return (0); }
        db_result_clear(&r);
    }
    db_commit(c);
    snprintf(sql, sizeof sql, "SELECT COUNT(*) FROM w%d", t->id);
    if (db_query(c, sql, NULL, 0, 0, &r) == DB_OK && r.nrows == 1 && r.cols[0].i64[0] == NROWS) t->ok = 1;
    db_result_clear(&r);
    must_close(c);
    return (0);
}

static THREAD_CALL worker_shared(void *a)
{
    thread_arg *t = (thread_arg *)a;
    db_result r;
    int i, done = 0;
    t->ok = 0;
    t->total = 0;
    for (i = 0; i < NROWS; i++) {
        db_value v[2];
        db_status st;
        int tries = 0;
        db_value_set_int(&v[0], t->id);
        db_value_set_int(&v[1], i);
        for (;;) {
            st = db_execute(t->shared, "INSERT INTO 并发 VALUES (?1, ?2)", v, 2, NULL, NULL, &r);
            db_result_clear(&r);
            if (st == DB_OK) { done++; break; }
            if (st != DB_E_SQL) {
                printf("INFO  并发臂遇到非争用错误（不重试）：st=%s %s\n",
                       db_status_str(st), db_last_error(t->shared));
                return 0;
            }
            {
                const char *why = db_last_error(t->shared);
                if (!(strstr(why, "locked") || strstr(why, "busy") ||
                      strstr(why, "BUSY") || strstr(why, "database is"))) {
                    printf("INFO  并发臂遇到不含 locked/busy 字样的 SQL 错误（判确定性，不重试）：%s\n", why);
                    return 0;
                }
            }
            if (++tries >= 50) {
                printf("FAIL  并发臂重试 %d 次仍未成功，最后一因：%s\n",
                       tries, db_last_error(t->shared));
                return 0;
            }
        }
    }
    t->total = done;
    t->ok = (done == NROWS);
    return 0;
}

static void t_threads(void)
{
    db_thread_t th[NTHREAD];
    thread_arg arg[NTHREAD];
    int i, all_ok = 1;
    size_t base;
    begin("T16 多线程：各自开连接与并发写共享连接");
    base = db_open_count();
    for (i = 0; i < NTHREAD; i++) { arg[i].id = i; arg[i].ok = 0; arg[i].shared = NULL; arg[i].total = 0; }
    for (i = 0; i < NTHREAD; i++) check(th_start(&th[i], worker_own, &arg[i]) == 0, "线程应能启动");
    for (i = 0; i < NTHREAD; i++) th_join(th[i]);
    for (i = 0; i < NTHREAD; i++) if (!arg[i].ok) all_ok = 0;
    check(all_ok, "8 线程各自建表写入 200 行并读回一致");
    check(db_open_count() == base, "并发结束后存活连接数回到基线（计数无竞态）");

    {
        db_conn *c = db_open(":memory:", NULL, NULL, NULL, 0);
        db_result r;
        long long got = -1;
        check(c != NULL, "共享连接应能打开");
        if (!c) return;
        db_execute(c, "CREATE TABLE 并发(tid INTEGER, v INTEGER)", NULL, 0, NULL, NULL, &r);
        db_result_clear(&r);
        for (i = 0; i < NTHREAD; i++) { arg[i].id = i; arg[i].ok = 0; arg[i].shared = c; arg[i].total = 0; }
        for (i = 0; i < NTHREAD; i++) check(th_start(&th[i], worker_shared, &arg[i]) == 0, "并发写线程应能启动");
        for (i = 0; i < NTHREAD; i++) th_join(th[i]);
        if (db_query(c, "SELECT COUNT(*) FROM 并发", NULL, 0, 0, &r) == DB_OK && r.nrows == 1)
            got = (long long)r.cols[0].i64[0];
        db_result_clear(&r);
        check(got == (long long)NTHREAD * NROWS, "8 线程共用一个连接并发插入，总行数必须精确无丢失");
        printf("INFO  并发实测：线程 %d，每线程 %d 行，落库 %lld 行\n", NTHREAD, NROWS, got);
        must_close(c);
        check(db_open_count() == base, "全部释放后存活连接数归位");
    }
}

static void t_datetime_shape(void)
{
    char c[64];
    const char *good_date[] = { "2026-03-04", "2024-02-29", "1970-01-01", "9999-12-31" };
    const char *good_dt[]   = { "2026-03-04 08:09:10", "1969-12-31 23:59:59",
                                "2024-02-29 00:00:00", "0001-01-01 00:00:00" };
    const char *good_slash_date[] = { "2026/03/04", "2024/02/29", "2026/12/31" };
    const char *good_slash_dt[]   = { "2026/03/04 08:09:10", "2024/02/29 23:59:59" };
    const char *good_time[]   = { "08:09:10", "00:00:00", "23:59:59" };
    const char *bad[]       = { "", " ",
                                "2026-3-4", "2026-03-04 08:09", "2026-03-04 08:09:10.500",
                                "not a date", "2026-13-01", "2026-00-10", "2026-02-30",
                                "2026-02-29", "2026-04-31", "2026-03-04 24:00:00",
                                "2026-03-04 08:60:00", "2026-03-04 08:09:60", "0000-01-01",
                                "2026-03/04", "2026/03-04", "2026/3/4", "2026/03/4",
                                "24:00:00", "08:60:00", "08:09:60", "8:09:10",
                                "08:9:10", "2026/13/01 08:09:10", "2026/02/30" };
    size_t i;

    begin("datetime 形状判定（内核日期落地的第一道闸）");

    for (i = 0; i < sizeof good_date / sizeof *good_date; i++) {
        char want[32];
        memset(c, 0, sizeof c);
        check_eq_int(db_datetime_canonical(good_date[i], c, sizeof c), DB_DT_DATE,
                     "纯日期应判成 DB_DT_DATE");
        snprintf(want, sizeof want, "%.10s 00:00:00", good_date[i]);
        check(strcmp(c, want) == 0, "纯日期规范化必须是原 10 字符补 00:00:00");
    }
    memset(c, 0, sizeof c);
    db_datetime_canonical("2026-03-04", c, sizeof c);
    check(strcmp(c, "2026-03-04 00:00:00") == 0, "规范化串必须逐字符等于补零后的时刻");
    memset(c, 0, sizeof c);
    check_eq_int(db_datetime_canonical("2026-03-04 08:09:10", c, sizeof c), DB_DT_DATETIME,
                 "日期+时分秒应判成 DB_DT_DATETIME");
    check(strcmp(c, "2026-03-04 08:09:10") == 0, "该形状规范化应原样往返（逐字符相等）");
    for (i = 0; i < sizeof good_dt / sizeof *good_dt; i++) {
        memset(c, 0, sizeof c);
        check_eq_int(db_datetime_canonical(good_dt[i], c, sizeof c), DB_DT_DATETIME,
                     "带时分秒的合法串应判成 DB_DT_DATETIME");
        check(strcmp(c, good_dt[i]) == 0, "带时分秒的合法串规范化结果必须与源串逐字相等");
    }

    for (i = 0; i < sizeof good_slash_date / sizeof *good_slash_date; i++) {
        char want[32];
        size_t k;
        memset(c, 0, sizeof c);
        check_eq_int(db_datetime_canonical(good_slash_date[i], c, sizeof c), DB_DT_DATE,
                     "斜杠写法的纯日期应判成 DB_DT_DATE");
        snprintf(want, sizeof want, "%.10s 00:00:00", good_slash_date[i]);
        for (k = 0; k < 10; k++) if (want[k] == '/') want[k] = '-';
        check(strcmp(c, want) == 0, "斜杠写法规范化后必须与连字符写法逐字符相同（只归一分隔符，不改字段）");
    }
    for (i = 0; i < sizeof good_slash_dt / sizeof *good_slash_dt; i++) {
        char want[32];
        size_t k;
        memset(c, 0, sizeof c);
        check_eq_int(db_datetime_canonical(good_slash_dt[i], c, sizeof c), DB_DT_DATETIME,
                     "斜杠写法的日期+时分秒应判成 DB_DT_DATETIME");
        snprintf(want, sizeof want, "%s", good_slash_dt[i]);
        for (k = 0; k < 10; k++) if (want[k] == '/') want[k] = '-';
        check(strcmp(c, want) == 0, "斜杠写法带时刻时同样只归一分隔符，时刻部分逐字保留");
    }
    for (i = 0; i < sizeof good_time / sizeof *good_time; i++) {
        char want[32];
        memset(c, 0, sizeof c);
        check_eq_int(db_datetime_canonical(good_time[i], c, sizeof c), DB_DT_TIME,
                     "纯 HH:MM:SS 写法应判成 DB_DT_TIME（新增形状）");
        snprintf(want, sizeof want, "0000-01-01 %s", good_time[i]);
        check(strcmp(c, want) == 0, "纯时刻必须锚到 0000-01-01 并保持时分秒逐字不变");
    }
    {
        memset(c, 0xAA, sizeof c);
        check_eq_int(db_datetime_canonical("2026/03/04", c, sizeof c), DB_DT_DATE,
                     "斜杠形状的正对照（配合下面的 0xAA 断言）");
        memset(c, 0xAA, sizeof c);
        db_datetime_canonical("2026/03/4", c, sizeof c);
        check((unsigned char)c[0] == 0xAAu, "斜杠写法的位数不合同样一个字节都不许写");
    }

    for (i = 0; i < sizeof bad / sizeof *bad; i++) {
        memset(c, 0xAA, sizeof c);
        check_eq_int(db_datetime_canonical(bad[i], c, sizeof c), DB_DT_NONE,
                     "不合形状或越界的日期串必须判成不可转换");
    }
    memset(c, 0xAA, sizeof c);
    db_datetime_canonical("2026-13-01", c, sizeof c);
    check((unsigned char)c[0] == 0xAAu, "判为不可转换时一个字节都不许写进输出缓冲");
    memset(c, 0, sizeof c);
    db_datetime_canonical("2024-02-29", c, sizeof c);
    check_eq_int(db_datetime_canonical(c, c, sizeof c), DB_DT_DATETIME,
                 "补时后的规范化串自身应再判为日期+时分秒形状（可再入内核）");

    {
        int fr = -1;
        db_dt_shape sh;

        memset(c, 0, sizeof c);
        sh = db_datetime_canonical_ms("2026-03-04T08:09:10", c, sizeof c, &fr);
        check(sh == DB_DT_DATETIME && strcmp(c, "2026-03-04 08:09:10") == 0 && fr == 0,
              "'T' 分隔必须与空格分隔规范化成同一条 19 字符串且不带毫秒");

        fr = -1; memset(c, 0, sizeof c);
        sh = db_datetime_canonical_ms("2026-03-04 08:09:10.5", c, sizeof c, &fr);
        check(sh == DB_DT_DATETIME && strcmp(c, "2026-03-04 08:09:10") == 0 && fr == 500,
              "一位小数 .5 必须补成 500 ms 而不是当成 5 ms");

        fr = -1; memset(c, 0, sizeof c);
        sh = db_datetime_canonical_ms("2026-03-04 08:09:10.05", c, sizeof c, &fr);
        check(sh == DB_DT_DATETIME && fr == 50, "两位小数 .05 = 50 ms");

        fr = -1; memset(c, 0, sizeof c);
        sh = db_datetime_canonical_ms("2026-03-04 08:09:10.123456", c, sizeof c, &fr);
        check(sh == DB_DT_DATETIME && fr == 123, "超三位的小数按毫秒向下截断");

        fr = -1; memset(c, 0, sizeof c);
        sh = db_datetime_canonical_ms("2026-03-04 08:09:10.9999", c, sizeof c, &fr);
        check(sh == DB_DT_DATETIME && fr == 999
              && strcmp(c, "2026-03-04 08:09:10") == 0,
              "'.9999' 截成 999 ms 而绝不进位成下一秒（整秒串原样）");

        fr = -1; memset(c, 0, sizeof c);
        sh = db_datetime_canonical_ms("2026/03/04T08:09:10.25", c, sizeof c, &fr);
        check(sh == DB_DT_DATETIME && strcmp(c, "2026-03-04 08:09:10") == 0 && fr == 250,
              "斜杠 + 'T' + 小数秒三形必须正交叠加");

        memset(c, 0xAA, sizeof c);
        check_eq_int(db_datetime_canonical("2026-03-04 08:09:10.500", c, sizeof c), DB_DT_NONE,
                     "不带毫秒出参的旧入口遇到小数秒必须判不可转换，而不是解析后丢掉小数");

        {
            const char *nofrac[] = { "2026-03-04 08:09:10Z", "2026-03-04T08:09:10Z",
                                     "2026-03-04 08:09:10.", "2026-03-04 08:09:10.1234567890",
                                     "2026-03-04t08:09:10", "2026-03-04  08:09:10",
                                     "2026-03-04T08:09:1", "2026-03-04T24:00:00",
                                     "2026-03-04T08:09:10.5Z", "2026-03-04 08:09:10+08:00" };
            size_t j;
            for (j = 0; j < sizeof nofrac / sizeof *nofrac; j++) {
                int f2 = 0;
                memset(c, 0xAA, sizeof c);
                check_eq_int(db_datetime_canonical_ms(nofrac[j], c, sizeof c, &f2), DB_DT_NONE,
                             "时区标记/只有点/位数超限/小写 t 一律判不可转换");
            }
        }
    }

    check(db_datetime_format(DB_DT_DATETIME) != NULL
          && strcmp(db_datetime_format(DB_DT_DATETIME), "yyyy-MM-dd HH:mm:ss") == 0,
          "日期+时分秒的格式串必须带秒（实测短格式会静默丢时分秒）");
    check(db_datetime_format(DB_DT_DATE) != NULL
          && strcmp(db_datetime_format(DB_DT_DATE), db_datetime_format(DB_DT_DATETIME)) == 0,
          "两种形状必须返回同一个格式串（内核解析格式全进程粘滞，插件层以此为前提）");
    check(db_datetime_format(DB_DT_NONE) == NULL, "NONE 不该给出格式串");

    memset(c, 0, sizeof c);
    check_eq_int(db_datetime_canonical(NULL, c, sizeof c), DB_DT_NONE, "NULL 输入不许崩");
    check_eq_int(db_datetime_canonical("2026-03-04", NULL, 64), DB_DT_NONE, "NULL 输出缓冲不许崩");
    check_eq_int(db_datetime_canonical("2026-03-04", c, 19), DB_DT_NONE,
                 "缓冲不足 20 字节时不许写半截串，直接判不可转换");
    check_eq_int(db_datetime_canonical("2026-03-04 08:09:10", c, 19), DB_DT_NONE,
                 "缓冲刚好装不下规范化串时同样判不可转换");
}

static void t_hardening_r7(void)
{
    db_conn *c = NULL;
    db_result r;
    db_status st;
    char name255[DB_NAME_MAX];
    char name256[DB_NAME_MAX + 2];
    const char *cols16[16];
    char *cpool = NULL;
    int i, ok = 1;

    begin("T20 加固回归：标识符边界 / 越界转换 / 注入防护 / 事务账本 / 错误信息");
    fixture(&c);

    memset(name255, 'a', DB_NAME_MAX - 1); name255[DB_NAME_MAX - 1] = '\0';
    memset(name256, 'b', DB_NAME_MAX);     name256[DB_NAME_MAX] = '\0';
    xdo(c, "CREATE TABLE i(x INTEGER)");
    xdo(c, "INSERT INTO i VALUES (7)");
    st = db_read_table(c, name255, NULL, 0, NULL, 0, 0, &r);
    check(st == DB_E_NOTABLE, "255 字符表名要走到「表不存在」，说明长度这一关是放行的");
    db_result_clear(&r);
    st = db_read_table(c, name256, NULL, 0, NULL, 0, 0, &r);
    check(st == DB_E_BADARG, "256 字符表名必须按文档承诺判非法（原先只查非空与控制字符）");
    check(r.cols == NULL && r.ncols == 0 && r.nrows == 0,
          "提前失败路径也要把 out 清零（否则调用方对未初始化的 db_result 调 clear 就踩垃圾指针）");
    db_result_clear(&r);

    cpool = (char *)calloc(16, DB_NAME_MAX);
    check(cpool != NULL, "本组用例的列名池分配成功");
    if (cpool) {
        db_table wt;
        db_icolumn ic[16];
        int64_t vals[16];
        for (i = 0; i < 16; i++) {
            memset(cpool + (size_t)i * DB_NAME_MAX, 'c', DB_NAME_MAX - 1);
            cpool[(size_t)i * DB_NAME_MAX + DB_NAME_MAX - 1] = '\0';
            cpool[(size_t)i * DB_NAME_MAX] = (char)('a' + i);
            cols16[i] = cpool + (size_t)i * DB_NAME_MAX;
            vals[i] = i;
            memset(&ic[i], 0, sizeof ic[i]);
            ic[i].name = cols16[i]; ic[i].kind = DB_COL_INT64;
            ic[i].n = 1; ic[i].i64 = &vals[i];
        }
        memset(&wt, 0, sizeof wt);
        wt.cols = ic; wt.ncols = 16; wt.nrows = 1;
        st = db_write_table(c, "wide16", &wt, DB_IF_ERROR, 0, NULL, &r);
        check(st == DB_OK, "16 个满长列名建表写入必须成功（CREATE 段没越界）");
        db_result_clear(&r);
        st = db_read_table(c, "wide16", cols16, 16, NULL, 0, 0, &r);
        check(st == DB_E_BADARG,
              "16 个满长列名的 SELECT 列表超出拼装上限，必须显式报错而不是把栈写穿");
        check(strstr(r.errmsg, "上限") != NULL, "报错要指名是哪一关挡下的");
        db_result_clear(&r);
        st = db_read_table(c, "wide16", NULL, 0, NULL, 0, 0, &r);
        check(st == DB_OK && r.ncols == 16 && r.nrows == 1,
              "同表用 SELECT *（不逐个列名）必须照常可读，挡上限不挡正常路径");
        db_result_clear(&r);
    }
    free(cpool);

    ok = 1; (void)db_d2i(9223372036854775808.0, &ok);
    check(ok == 0, "x 恰为 2^63 时必须判越界（原先的字面量被舍成 2^63 而判据用 > 放行了）");
    ok = 1; (void)db_d2i(INFINITY, &ok);
    check(ok == 0, "+Inf 必须判不可转换");
    ok = 1; (void)db_d2i(-INFINITY, &ok);
    check(ok == 0, "-Inf 必须判不可转换");
    ok = 0; (void)db_d2i(12345.0, &ok);
    check(ok == 1, "正常整数仍然放行（收紧不许误杀）");

    {
        db_value v;
        char err[512];
        db_value_set_text(&v, "NORMAL; DROP TABLE i; --");
        st = db_set_option(c, "Synchronous", &v, err, sizeof err);
        check(st == DB_E_BADARG, "synchronous 必须走白名单，注入串要被拒（原先直进 sqlite3_exec）");
        check(db_table_exists(c, "i") == 1, "被拒的那条注入没有把表删掉");
        db_value_set_text(&v, "full");
        st = db_set_option(c, "Synchronous", &v, err, sizeof err);
        check(st == DB_OK, "合法取值 synchronous='full' 必须仍然放行");
        {
            db_value g;
            db_value_set_null(&g);
            st = db_get_option(c, "Synchronous", &g, err, sizeof err);
            check(st == DB_OK, "synchronous 能读回（选项只能写不能读也是能力缺口）");
        }
    }
    {
        db_value v;
        char err[512];
        db_value_set_double(&v, NAN);
        st = db_set_option(c, "BusyTimeout", &v, err, sizeof err);
        check(st == DB_E_BADARG, "BusyTimeout 收到 NaN 必须明确拒绝（原先回落成缺省 5000）");
    }

    xdo(c, "CREATE TABLE uq(i INTEGER UNIQUE)");
    xdo(c, "INSERT INTO uq VALUES (1)");
    {
        db_table t;
        db_icolumn col;
        int64_t one = 1;
        memset(&col, 0, sizeof col);
        col.name = "i"; col.kind = DB_COL_INT64; col.n = 1; col.i64 = &one;
        memset(&t, 0, sizeof t);
        t.cols = &col; t.ncols = 1; t.nrows = 1;
        memset(&r, 0, sizeof r);
        st = db_write_table(c, "uq", &t, DB_IF_APPEND, 0, NULL, &r);
        check(st != DB_OK, "唯一约束冲突的写入必须失败");
        check(strstr(r.errmsg, "UNIQUE") != NULL || strstr(r.errmsg, "unique") != NULL,
              "错误信息里要保留 SQLite 给的约束原因（原先在 finalize/ROLLBACK 之后才取，只剩 not an error）");
        db_result_clear(&r);
        st = db_write_table(c, "uq", &t, DB_IF_APPEND, 0, NULL, NULL);
        check(st != DB_OK, "out 传 NULL 时同样报失败，不得解引用空指针");
        check(db_table_exists(c, "uq") == 1, "失败的写入没有把表弄丢");
    }

    xdo(c, "CREATE TABLE tx(i INTEGER)");
    (void)db_execute(c, "BEGIN", NULL, 0, NULL, NULL, NULL);
    check(db_begin(c, NULL) == DB_OK, "外部事务之上还能叠一层 savepoint");
    check_eq_int(db_txn_depth(c), 1, "本层叠加层数记为 1（不再把外部 BEGIN 强算成自己开的）");
    xdo(c, "INSERT INTO tx VALUES (1)");
    check(db_commit(c) == DB_OK, "内层 commit 只 RELEASE 保存点");
    check_eq_int(db_txn_depth(c), 0, "释放之后叠加层数归 0");
    check(q(c, "SELECT COUNT(*) FROM tx", &r) == DB_OK && r.cols[0].i64[0] == 1,
          "内层 commit 之后那一行仍在外部事务里（本层的 commit 没有替外部提交）");
    db_result_clear(&r);
    check(db_rollback(c) == DB_OK, "本层无记账时 rollback 代收用户用裸 SQL 开的事务");
    check(q(c, "SELECT COUNT(*) FROM tx", &r) == DB_OK && r.cols[0].i64[0] == 0,
          "代收的回滚撤销了外部事务里那一行 ⇒ 反证它此前从未被提交");
    db_result_clear(&r);
    check(db_rollback(c) == DB_E_SQL, "两条事务都没有时才报错");

    check(db_begin(c, NULL) == DB_OK, "L1 begin");
    check(db_begin(c, NULL) == DB_OK, "L2 begin");
    check(db_begin(c, NULL) == DB_OK, "L3 begin");
    check(db_begin(c, NULL) == DB_OK, "L4 begin");
    check_eq_int(db_txn_depth(c), 4, "四层叠加后深度为 4");
    xdo(c, "INSERT INTO tx VALUES (9)");
    check(db_rollback(c) == DB_OK, "L4 rollback");
    check_eq_int(db_txn_depth(c), 3, "回滚最内层后深度为 3");
    check(db_commit(c) == DB_OK, "L3 commit");
    check(db_commit(c) == DB_OK, "L2 commit");
    check(db_commit(c) == DB_OK, "L1 commit（真正 COMMIT）");
    check_eq_int(db_txn_depth(c), 0, "全部退出后深度为 0");
    check(q(c, "SELECT COUNT(*) FROM tx", &r) == DB_OK && r.cols[0].i64[0] == 0,
          "被 L4 回滚掉的那行没有留下（三层 release 不撤销它，但 L4 撤销了）");
    db_result_clear(&r);

    xdo(c, "CREATE TABLE big(i INTEGER)");
    xdo(c, "INSERT INTO big VALUES (1),(2),(3),(4),(5)");
    check(db_query(c, "SELECT * FROM big ORDER BY i", NULL, 0, 2, &r) == DB_OK, "限两行查询成功");
    check(r.nrows == 2 && r.truncated == 1, "被 MaxRows 截断时 truncated 必须置 1");
    db_result_clear(&r);
    check(db_query(c, "SELECT * FROM big ORDER BY i", NULL, 0, 0, &r) == DB_OK, "不限行数查询成功");
    check(r.nrows == 5 && r.truncated == 0, "未截断时 truncated 必须为 0（不许恒真）");
    db_result_clear(&r);

    check(db_table_exists(c, "i") == 1, "前置：表 i 仍在");
    must_close(c);
}


static void t_hardening_r8(void)
{
    db_conn *c = NULL, *w = NULL, *ro = NULL;
    db_result r;
    db_status st;
    char la[DB_NAME_MAX], lb[DB_NAME_MAX], lc[DB_NAME_MAX];
    char err[DB_ERRMSG_MAX];
    const char *colsA[1], *colsB[1], *colsC[1];
    db_table wt;
    db_icolumn ic[2];
    int64_t v0 = 11, v1 = 22;

    begin("T21 定向回归：满长前缀相同的列名查重 / 只读闸门的报错归类 / file: URI 预探测");
    fixture(&c);

    memset(la, 'q', 63); la[63] = 'a'; la[64] = '\0';
    memset(lb, 'q', 63); lb[63] = 'b'; lb[64] = '\0';
    memset(lc, 'q', 63); lc[63] = 'c'; lc[64] = '\0';
    colsA[0] = la; colsB[0] = lb; colsC[0] = lc;
    memset(ic, 0, sizeof ic);
    ic[0].name = la; ic[0].kind = DB_COL_INT64; ic[0].n = 1; ic[0].i64 = &v0;
    ic[1].name = lb; ic[1].kind = DB_COL_INT64; ic[1].n = 1; ic[1].i64 = &v1;
    memset(&wt, 0, sizeof wt); wt.cols = ic; wt.ncols = 2; wt.nrows = 1;
    st = db_write_table(c, "longnames", &wt, DB_IF_ERROR, 0, NULL, &r);
    check(st == DB_OK, "两个前 63 字节相同的长列名建表写入成功");
    db_result_clear(&r);

    st = db_read_table(c, "longnames", colsA, 1, NULL, 0, 0, &r);
    check(st == DB_OK && r.ncols == 1 && r.cols && r.cols[0].n == 1 && r.cols[0].i64[0] == 11,
          "按第一个长列名取回的是它自己的值 11（没串到第二列）");
    db_result_clear(&r);
    st = db_read_table(c, "longnames", colsB, 1, NULL, 0, 0, &r);
    check(st == DB_OK && r.cols && r.cols[0].i64[0] == 22,
          "按第二个长列名取回 22（两个名字各自可达，未被并成一列）");
    db_result_clear(&r);
    st = db_read_table(c, "longnames", colsC, 1, NULL, 0, 0, &r);
    check(st == DB_E_BADARG && r.cols == NULL,
          "表里没有的第三个同前缀名字必须判「没有这一列」——旧实现截到 64 字节后与第一列判等，会给出一个常量假列");
    db_result_clear(&r);

    remove("core_test_r8.db");
    w = db_open("core_test_r8.db", "create", &st, err, sizeof err);
    check(w != NULL && st == DB_OK, "先建一个盘上库用于只读臂");
    if (w) {
        xdo(w, "CREATE TABLE t(i INTEGER)");
        xdo(w, "INSERT INTO t VALUES (1)");
        must_close(w);
    }
    ro = db_open("file:core_test_r8.db?mode=ro", "readwrite", &st, err, sizeof err);
    check(ro != NULL && st == DB_OK, "URI 里带 mode=ro 的连接要能开起来（预探测不许按字面 URI 去 stat）");
    if (ro) {
        check(db_is_readonly(ro) == 1, "只读性必须由引擎回填：URI 的 mode=ro 生效");
        st = db_execute(ro, "INSERT INTO t VALUES (2)", NULL, 0, NULL, NULL, &r);
        check(st == DB_E_READONLY,
              "只读连接上的写语句必须报 DB_E_READONLY，而不是被 prepare 的报错归类成 DB_E_SQL");
        check(strstr(r.errmsg, "语法") == NULL, "错误信息里不许留着「语法」二字误导调用方");
        db_result_clear(&r);
        st = db_execute(ro, "CREATE TABLE z(i INTEGER)", NULL, 0, NULL, NULL, &r);
        check(st == DB_E_READONLY,
              "只读连接上的 DDL 也必须报 DB_E_READONLY（本机实测这一挡发生在 step 之前的语句只读性判定，不是 prepare 报错归类）");
        check(strstr(r.errmsg, "语法") == NULL,
              "DDL 被只读挡下时，错误信息里同样不许留着「语法」二字");
        db_result_clear(&r);
        st = db_query(ro, "SELECT i FROM t", NULL, 0, 0, &r);
        check(st == DB_OK && r.ncols == 1 && r.cols[0].i64[0] == 1,
              "只读连接上的读语句照常可用（闸门不挡正常路径）");
        db_result_clear(&r);
        must_close(ro);
    }
    ro = db_open("file:./core_test_r8.db?mode=ro", "readonly", &st, err, sizeof err);
    check(ro != NULL && st == DB_OK,
          "『readonly 模式 + file: URI』必须能打开（旧实现先在 URI 字面串上 stat，判成文件不存在）");
    if (ro) { must_close(ro); }
    remove("core_test_r8.db");
    remove("core_test_r8.db-wal");
    remove("core_test_r8.db-shm");

    must_close(c);
}


static void t_stmt_cache(void)
{
    db_conn *c = NULL;
    db_result r;
    db_value v, p;
    db_status st;
    char err[DB_ERRMSG_MAX], q[160];
    size_t h0 = 1, m0 = 0, d0 = 0, h1 = 9, m1 = 0, d1 = 0;
    int en = -1, en2 = -1;
    int i, reps = 4000;
    long long sum_off = -1, sum_on = -2;
    double t_off = -1.0, t_on = -2.0;
    const char *sql_hit = "SELECT i FROM sc WHERE i >= 5 ORDER BY i";

    begin("T22 只读语句预编译缓存：默认关 / 开关进方程 / 模式变更不留旧结果");
    fixture(&c);
    xdo(c, "CREATE TABLE sc(i INTEGER, s TEXT)");
    for (i = 0; i < 50; i++) {
        snprintf(q, sizeof q, "INSERT INTO sc VALUES (%d,'v%d')", i, i);
        xdo(c, q);
    }

    db_stmt_cache_stats(c, &h0, &m0, &d0, &en);
    check(en == 0 && h0 == 0, "默认 StmtCache 是关的（上限 0、命中 0）");

    db_value_set_int(&v, 8);
    check(db_set_option(c, "StmtCache", &v, err, sizeof err) == DB_OK, "设置 StmtCache=8 被接受");
    memset(&v, 0, sizeof v);
    check(db_get_option(c, "StmtCache", &v, err, sizeof err) == DB_OK && v.i64 == 8,
          "选项能读回来（写进去就查得到，不是只写不读）");
    db_stmt_cache_stats(c, &h0, &m0, &d0, &en2);
    check(en2 == 8, "上限读回等于设置值");

    db_value_set_int(&v, 1000000000LL);
    check(db_set_option(c, "StmtCache", &v, err, sizeof err) == DB_OK, "超大上限不报错（夹住而不是拒绝）");
    db_stmt_cache_stats(c, &h0, &m0, &d0, &en);
    check(en > 0 && en <= 16, "超大上限被夹进实现允许的范围（1..16）");
    db_value_set_int(&v, 8);
    check(db_set_option(c, "StmtCache", &v, err, sizeof err) == DB_OK, "重新设回 8");

    st = db_query(c, sql_hit, NULL, 0, 0, &r);
    check(st == DB_OK && r.nrows == 45, "第一次查询结果正确（45 行）");
    db_result_clear(&r);
    db_stmt_cache_stats(c, &h0, &m0, &d0, &en);
    check(h0 == 0 && m0 >= 1, "第一次问必然未命中，且命中数还是 0");
    st = db_query(c, sql_hit, NULL, 0, 0, &r);
    check(st == DB_OK && r.nrows == 45, "第二次问同一条 SQL 结果不变（缓存不许改结果）");
    db_result_clear(&r);
    db_stmt_cache_stats(c, &h1, &m1, &d1, &en);
    check(h1 == h0 + 1, "第二次问必须命中一次（命中数 +1，而不是只印不判）");

    {
        const char *ins = "INSERT INTO sc2 VALUES (1)";
        size_t hb = 0, mb = 0, db_ = 0, h_after = 0;
        int eb = 0;
        long long cnt1 = -1;
        xdo(c, "CREATE TABLE sc2(i INTEGER)");
        db_stmt_cache_stats(c, &hb, &mb, &db_, &eb);
        st = db_execute(c, ins, NULL, 0, NULL, NULL, &r);
        check(st == DB_OK, "第一次执行同一条 INSERT 成功");
        db_result_clear(&r);
        st = db_execute(c, ins, NULL, 0, NULL, NULL, &r);
        check(st == DB_OK, "第二次执行同一条 INSERT 仍成功（写语句走不带缓存的那条路）");
        db_result_clear(&r);
        db_stmt_cache_stats(c, &h_after, &mb, &db_, &eb);
        check(h_after == hb, "两次同样文本的执行没有抬升命中数（写语句绝不进缓存）");
        st = db_query(c, "SELECT count(*) FROM sc2", NULL, 0, 0, &r);
        if (st == DB_OK && r.cols && r.cols[0].n >= 1) cnt1 = r.cols[0].i64[0];
        db_result_clear(&r);
        check(cnt1 == 2, "两次 INSERT 都真的落了库（这一族改动没吞掉写入）");
        xdo(c, "DROP TABLE sc2");
    }

    memset(&p, 0, sizeof p);
    db_value_set_int(&p, 5);
    st = db_query(c, "SELECT i FROM sc WHERE i >= ? ORDER BY i", &p, 1, 0, &r);
    check(st == DB_OK, "带占位符的第一次问成功");
    {
        long long n5 = (long long)r.nrows, n10, exp10;
        db_result_clear(&r);
        db_value_set_int(&p, 10);
        st = db_query(c, "SELECT i FROM sc WHERE i >= ? ORDER BY i", &p, 1, 0, &r);
        check(st == DB_OK, "同一条 SQL 换参数第二次问成功");
        n10 = (long long)r.nrows;
        db_result_clear(&r);
        st = db_query(c, "SELECT count(*) FROM sc WHERE i >= 10", NULL, 0, 0, &r);
        exp10 = (st == DB_OK && r.cols && r.cols[0].n >= 1) ? r.cols[0].i64[0] : -1;
        db_result_clear(&r);
        check(n10 == exp10 && n10 < n5,
              "换参数后的行数与独立 count 查询逐值一致（缓存命中后确实清了绑定）");
    }

    st = db_query(c, "SELECT * FROM sc ORDER BY i", NULL, 0, 1, &r);
    check(st == DB_OK && r.ncols == 2, "ALTER 之前 SELECT * 是 2 列");
    db_result_clear(&r);
    xdo(c, "ALTER TABLE sc ADD COLUMN extra INTEGER");
    st = db_query(c, "SELECT * FROM sc ORDER BY i", NULL, 0, 1, &r);
    check(st == DB_OK && r.ncols == 3,
          "ALTER 之后同一条 SQL 必须给出 3 列（缓存不许把旧 schema 的结果形状留下）");
    db_result_clear(&r);

    db_value_set_int(&v, 0);
    check(db_set_option(c, "StmtCache", &v, err, sizeof err) == DB_OK, "关掉缓存");
    db_stmt_cache_stats(c, &h0, &m0, &d0, &en);
    check(en == 0, "关掉之后上限读回必须是 0（关这个动作真的落了）");
    {
        clock_t t0 = clock();
        long long s = 0;
        for (i = 0; i < reps; i++) {
            if (db_query(c, sql_hit, NULL, 0, 0, &r) == DB_OK) s += (long long)r.nrows;
            db_result_clear(&r);
        }
        t_off = (double)(clock() - t0) / (double)CLOCKS_PER_SEC * 1000.0;
        sum_off = s;
    }
    db_value_set_int(&v, 8);
    check(db_set_option(c, "StmtCache", &v, err, sizeof err) == DB_OK, "打开缓存到 8 槽");
    {
        clock_t t1 = clock();
        long long s = 0;
        size_t hbefore = 0;
        db_stmt_cache_stats(c, &hbefore, &m0, &d0, &en);
        for (i = 0; i < reps; i++) {
            if (db_query(c, sql_hit, NULL, 0, 0, &r) == DB_OK) s += (long long)r.nrows;
            db_result_clear(&r);
        }
        t_on = (double)(clock() - t1) / (double)CLOCKS_PER_SEC * 1000.0;
        sum_on = s;
        db_stmt_cache_stats(c, &h1, &m1, &d1, &en);
        check(h1 - hbefore >= (size_t)reps - 1,
              "开态这一轮几乎每次都命中（否则说明缓存根本没进这条路径）");
    }
    check(sum_off == sum_on, "两臂结果逐值相同（缓存不许改答案）");
    check(t_off > 0.0 && t_on > 0.0, "两臂耗时都取到了非零读数（读数为 0 就是计时器没动，不许当结论）");
    printf("STMT_CACHE arm=off ms=%.1f reps=%d sum=%lld\n", t_off, reps, sum_off);
    printf("STMT_CACHE arm=on  ms=%.1f reps=%d sum=%lld hits=%llu\n", t_on, reps, sum_on,
           (unsigned long long)h1);
    printf("STMT_CACHE faster=%s delta_pct=%.2f\n",
           t_on < t_off ? "on" : (t_on > t_off ? "off" : "tie"),
           t_off > 0.0 ? (t_off - t_on) / t_off * 100.0 : 0.0);
    check(t_off > 0.0, "方向句的除数非零（自证：分母不许由被比的那次读数导出）");

    must_close(c);
}

static size_t mk_deep_path(char *out, size_t cap, const char *base, size_t want)
{
    size_t n = strlen(base);
    if (n == 0 || n + 2 >= cap) { out[0] = '\0'; return 0; }
    memcpy(out, base, n);
    while (n + 2 < cap - 1 && n < want) { out[n++] = '/'; out[n++] = '.'; }
    out[n] = '\0';
    return n;
}

static void t_hardening_r9(void)
{
    db_conn *c = NULL;
    db_options o;
    db_result r;
    char base[4096], deep[4096], res[4096];
    int rc, rc_short, rc_long;
    double nan_v;

    begin("T23 长路径 / 填充值不兼容 / 借用形状 clear");
    fixture(&c);
    mk_opts_table(c);
    check(c != NULL, "T23 前置：连接与 emp 表已备好");

    rc = db_abs_path(".", base, sizeof base);
    check(rc == 0, "取当前目录的绝对路径（长路径用例的底）");
    (void)mk_deep_path(deep, sizeof deep, base, 900);
    res[0] = '\0';
    rc_short = db_abs_path(deep, res, sizeof res);
    check(rc_short == 0 || strcmp(res, deep) == 0, "短臂失败时必须原样回抄（失败要看得见）");
    (void)mk_deep_path(deep, sizeof deep, base, 1300);
    check(strlen(deep) > 1240, "长臂的字节长度确实跨过旧版那道 1024 宽字符的线（否则这条用例什么都没测）");
    res[0] = '\0';
    rc_long = db_abs_path(deep, res, sizeof res);
    check(rc_short == rc_long, "跨过 1024 那道线不许换判定规则：两臂必须同判（旧实现在这里一成一败）");
    check(rc_long == 0, "长臂必须成功——旧实现在这一臂整条放弃、退回窄字符版");
    check(rc_long != 0 || strcmp(res, deep) != 0, "长臂成功时给回的必须是规范化结果而不是原样回抄");
    printf("NOTE  T23 长路径两臂 rc=%d/%d（900 与 1300 字节臂各自同判即通过）\n", rc_short, rc_long);

    memset(&o, 0, sizeof o);
    memset(&r, 0, sizeof r);
    check(db_options_probe(c, "emp", &o) == DB_OK, "探测 emp（填充值用例的前置）");
    nan_v = 0.0;
    nan_v = nan_v / 0.0;
    db_value_set_double(&o.fills[0], nan_v);
    rc = db_read_with_options(c, &o, &r);
    check(rc != DB_OK, "NaN 填给整型列必须整次读取失败，而不是悄悄不填");
    check(rc == DB_E_BADARG, "失败原因必须落在「参数类型/取值非法」这一档");
    check(strstr(r.errmsg, "填充值") != NULL, "报错要说出是填充值的问题");
    db_value_set_null(&o.fills[0]);
    check(db_read_with_options(c, &o, &r) == DB_OK, "撤掉那条填充值之后同一路径必须仍然读得通");
    db_result_clear(&r);
    db_options_clear(&o);

    memset(&o, 0, sizeof o);
    o.ncol = 3;
    db_options_clear(&o);
    check(o.ncol == 0 && o.var_names == NULL, "clear 在借用形状下只清零、不踩空");
    db_options_clear(&o);
    check(o.fills == NULL && o.var_types == NULL, "重复 clear 不产生第二次释放");

    must_close(c);
}

static void t_hardening_r10(void)
{
    db_conn *c = NULL;
    db_result r;
    db_value v;
    db_status st;
    char err[512];
    begin("T24 R10 加固回归");
    fixture(&c);
    xdo(c, "CREATE TABLE t10(i INTEGER)");

    check(db_begin(c, "bogus") == DB_E_BADARG, "未知事务模式必须报 BADARG");
    check(db_begin(c, "deferred") == DB_OK, "内存库上 deferred begin 应成功");
    check(db_txn_depth(c) == 1, "deferred 开启后深度为 1");
    xdo(c, "INSERT INTO t10 VALUES (1)");
    check(db_commit(c) == DB_OK, "deferred 事务可以提交");
    {
        db_options o10;
        char src[1024];
        size_t p;
        strcpy(src, "SELECT i FROM t10 WHERE i IN (1");
        for (p = strlen(src); p < 800; )
            p += (size_t)snprintf(src + p, sizeof src - p, ",%d", (int)(p % 97));
        snprintf(src + p, sizeof src - p, ")");
        check(db_options_probe(c, src, &o10) == DB_OK, "800 字节的 SELECT 作为 source 应可探测（引擎 2048 档）");
        check(o10.is_query == 1, "长 SELECT 应识别为查询");
        db_options_clear(&o10);
    }

    {
        const char *f = "r10_lock.db";
        db_conn *ro, *w2;
        remove(f);
        w2 = db_open(f, "create", &st, err, sizeof err);
        if (!w2) { printf("SETUP-FAIL R10 锁臂建库失败：%s\n", err); g_fail++; return; }
        xdo(w2, "CREATE TABLE ro(x INTEGER)");
        xdo(w2, "INSERT INTO ro VALUES (1)");
        must_close(w2);

        ro = db_open(f, "readonly", &st, err, sizeof err);
        if (!ro) { printf("SETUP-FAIL R10 只读连接打开失败：%s\n", err); g_fail++; remove(f); return; }
        check(db_begin(ro, "deferred") == DB_OK, "只读连接可开 deferred 读事务");
        check(q(ro, "SELECT x FROM ro", &r) == DB_OK, "deferred 事务内可查询");
        db_result_clear(&r);
        check(db_rollback(ro) == DB_OK, "只读事务回滚");

        w2 = db_open(f, "readwrite", &st, err, sizeof err);
        db_value_set_int(&v, 0);
        check(db_set_option(w2, "BusyTimeout", &v, err, sizeof err) == DB_OK, "对照臂 BusyTimeout=0");
        {
            int64_t ch = 0;
            check(db_execute(w2, "INSERT INTO ro VALUES (2)", NULL, 0, &ch, NULL, NULL) == DB_OK,
                  "deferred begin 不立即取写锁：另一连接可即时写入");
        }
        must_close(w2);
        must_close(ro);

        ro = db_open(f, "readwrite", &st, err, sizeof err);
        w2 = db_open(f, "readwrite", &st, err, sizeof err);
        db_value_set_int(&v, 0);
        (void)db_set_option(w2, "BusyTimeout", &v, err, sizeof err);
        check(db_begin(ro, NULL) == DB_OK, "immediate begin 成功");
        {
            int64_t ch = 0;
            check(db_execute(w2, "INSERT INTO ro VALUES (3)", NULL, 0, &ch, NULL, NULL) != DB_OK,
                  "immediate 事务持有写锁期间，另一连接写入必须失败");
        }
        db_rollback(ro);
        must_close(w2);
        must_close(ro);
        remove(f);
    }

    {
        db_conn *c2;
        db_value v2;
        fixture(&c2);
        db_value_set_int(&v2, 2);
        check(db_set_option(c2, "StmtCache", &v2, err, sizeof err) == DB_OK, "开启 StmtCache=2");
        check(db_query(c2, "SELECT 1; SELECT 2", NULL, 0, 0, &r) == DB_E_BADARG,
              "多语句喂查询第一次必须报错");
        db_result_clear(&r);
        check(db_query(c2, "SELECT 1; SELECT 2", NULL, 0, 0, &r) == DB_E_BADARG,
              "同文本第二次仍必须报错（缓存不得绕过多语句检测）");
        db_result_clear(&r);
        must_close(c2);
    }

    {
        const char *sel[1] = { "id" };
        check(q(c, "SELECT 1 AS Id, 2 AS Val", &r) == DB_OK, "造两列结果");
        check(db_result_select_columns(&r, sel, 1) == DB_OK, "SelectedVariableNames 应大小写不敏感");
        check(r.ncols == 1 && strcmp(r.cols[0].name, "Id") == 0, "裁剪后保留原列名");
        db_result_clear(&r);
    }

    {
        db_icolumn cols[2];
        db_table data;
        int64_t iv[2] = {7, 8};
        const char *tv[2] = {"x", "y"};
        xdo(c, "CREATE TABLE kv(k INTEGER, v TEXT)");
        memset(cols, 0, sizeof cols);
        cols[0].name = "a"; cols[0].kind = DB_COL_INT64; cols[0].n = 2; cols[0].i64 = iv;
        cols[1].name = "b"; cols[1].kind = DB_COL_TEXT;  cols[1].n = 2;
        cols[1].obj = (const void *const *)tv;
        data.cols = cols; data.ncols = 2; data.nrows = 2; data.positional_ok = 0;
        check(db_write_table(c, "kv", &data, DB_IF_APPEND, 0, NULL, &r) == DB_E_SCHEMA,
              "用户命名列与表全不匹配时必须报错（不再按位置写入）");
        db_result_clear(&r);
        data.positional_ok = 1;
        check(db_write_table(c, "kv", &data, DB_IF_APPEND, 0, NULL, &r) == DB_OK,
              "自动列名输入在列数一致时允许按位置写入");
        db_result_clear(&r);
        check(q(c, "SELECT k, v FROM kv", &r) == DB_OK, "回读成功");
        check(r.nrows == 2 && r.cols[0].i64[0] == 7 && strcmp((char *)r.cols[1].obj[0], "x") == 0,
              "按位置写入确实落在 k/v 两列上");
        db_result_clear(&r);
    }
    must_close(c);
}

static void t_hardening_r11(void);
static void t_tx_serial_r12(void);

static void t_hardening_r13(void);
static void t_hardening_r20(void);
static void t_hardening_r21(void);
static void t_datetime_tz(void);
int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("== db_core 引擎层测试 ==\n");
    printf("SQLite 版本：%s\n", db_sqlite_version());
    t_conn_lifecycle();
    t_open_errors();
    t_new_mode_and_exists();
    t_readonly_write();
    t_perm_denied();
    t_types_and_nulls();
    t_promotion_and_bigint();
    t_datetime_shape();
    t_bind_and_injection();
    t_write_table();
    t_txn_nesting();
    t_query_errors_and_limits();
    t_options();
    t_introspection_and_config();
    t_utf8_and_file_db();
    t_leak();
    t_bulk_perf();
    t_threads();
    t_hardening_r7();
    t_hardening_r8();
    t_stmt_cache();
    t_hardening_r9();
    t_hardening_r10();
    t_hardening_r11();
    t_tx_serial_r12();
    t_hardening_r13();
    t_hardening_r20();
    t_hardening_r21();
    t_datetime_tz();
    printf("----\n用例 %d 项，通过 %d，失败 %d\n", g_total, g_pass, g_fail);
    printf("%s\n", g_fail == 0 ? "CORE_TESTS_ALL_PASS" : "CORE_TESTS_FAILED");
    fflush(stdout);
    return g_fail == 0 ? 0 : 1;
}

static void t_hardening_r11(void)
{
    db_conn *c = NULL;
    db_options o;
    db_result r;
    int64_t rc = 0, rid = 0, written = 0;
    begin("T25 缺陷台账第 11 轮：Options 列属性对齐 / 事务账本重同步");
    fixture(&c);
    memset(&o, 0, sizeof o);
    memset(&r, 0, sizeof r);

    check(db_execute(c, "CREATE TABLE t7(a INTEGER, b TEXT)", NULL, 0, &rc, &rid, NULL) == DB_OK, "t7 建表");
    check(db_execute(c, "INSERT INTO t7 VALUES(5, 'hello')", NULL, 0, &rc, &rid, NULL) == DB_OK, "t7 插入文本行");
    {
        char t_int[] = "int64", t_str[] = "string";
        char *wt[2];
        char *sel[1];
        wt[0] = t_int; wt[1] = t_str;
        sel[0] = (char *)"b";
        check(db_options_probe(c, "t7", &o) == DB_OK, "t7 探测应成功");
        check(o.ncol == 2, "t7 应探测到 2 列");
        o.selected = sel; o.nsel = 1;
        o.want_types = wt;
        check(db_read_with_options(c, &o, &r) == DB_OK, "Options 回传读取应成功");
        check(r.ncols == 1, "裁列后应只剩 1 列");
        check(r.cols[0].kind == DB_COL_TEXT, "b 列必须仍是 string（修复前被套成整数族）");
        check(strcmp((char *)r.cols[0].obj[0], "hello") == 0,
              "b 的值必须仍是 'hello'（修复前静默变成 0）");
        db_result_clear(&r);
        db_options_clear(&o);
    }
    {
        char *sel[1];
        sel[0] = (char *)"b";
        check(db_execute(c, "INSERT INTO t7 VALUES(NULL, NULL)", NULL, 0, &rc, &rid, NULL) == DB_OK, "t7 插入空值行");
        check(db_options_probe(c, "t7", &o) == DB_OK, "t7 二次探测应成功");
        db_value_set_text(&o.fills[1], "FILLED");
        o.selected = sel; o.nsel = 1;
        check(db_read_with_options(c, &o, &r) == DB_OK, "FillValues 回传读取应成功");
        check(r.cols[0].kind == DB_COL_TEXT, "填充后 b 列仍是 string");
        check(strcmp((char *)r.cols[0].obj[1], "FILLED") == 0,
              "b 列的 NULL 必须被源列序的那格填充值填上（修复前填错列 = 不填）");
        db_result_clear(&r);
        db_options_clear(&o);
    }
    {
        char t_int[] = "int64";
        char *wt1[1];
        wt1[0] = t_int;
        check(db_options_probe(c, "t7", &o) == DB_OK, "t7 三次探测应成功");
        o.want_types = wt1; o.ncol = 1;
        check(db_read_with_options(c, &o, &r) == DB_E_BADARG,
              "VariableTypes 个数与结果列数不符必须报错（修复前静默按错位套用）");
        db_result_clear(&r);
        db_options_clear(&o);
    }

    check(db_begin(c, NULL) == DB_OK, "开事务应成功");
    check(db_txn_depth(c) == 1, "开事务后深度应为 1");
    check(db_execute(c, "COMMIT", NULL, 0, &rc, &rid, NULL) == DB_OK, "裸 SQL COMMIT 本身应成功");
    check(db_txn_depth(c) == 0,
          "公开调用末尾必须重同步账本（修复前这里仍是 1，而 SQLite 已经不在事务里）");
    check(db_commit(c) != DB_OK, "对已经没有事务的连接再 commit 必须报错");

    check(db_execute(c, "CREATE TABLE t5u(u TEXT UNIQUE)", NULL, 0, &rc, &rid, NULL) == DB_OK, "t5u 建表");
    check(db_execute(c, "INSERT INTO t5u VALUES('seed')", NULL, 0, &rc, &rid, NULL) == DB_OK, "t5u 播种子行");
    {
        const char *tv[2] = {"new", "seed"};
        db_icolumn cols[1];
        db_table data;
        memset(cols, 0, sizeof cols);
        cols[0].name = "u"; cols[0].kind = DB_COL_TEXT; cols[0].n = 2;
        cols[0].obj = (const void *const *)tv;
        data.cols = cols; data.ncols = 1; data.nrows = 2;
        check(db_write_table(c, "t5u", &data, DB_IF_APPEND, 0, &written, &r) != DB_OK,
              "撞 UNIQUE 的批量写入应失败");
        db_result_clear(&r);
        check(q(c, "SELECT count(*) FROM t5u", &r) == DB_OK && r.cols[0].i64[0] == 1,
              "干净账本：失败写入必须整批回滚（表内仍 1 行）");
        db_result_clear(&r);
        check(db_begin(c, NULL) == DB_OK, "再开事务");
        check(db_execute(c, "COMMIT", NULL, 0, &rc, &rid, NULL) == DB_OK, "裸 SQL COMMIT");
        check(db_write_table(c, "t5u", &data, DB_IF_APPEND, 0, &written, &r) != DB_OK,
              "脏账本下同一批写入同样应失败");
        db_result_clear(&r);
        check(q(c, "SELECT count(*) FROM t5u", &r) == DB_OK && r.cols[0].i64[0] == 1,
              "脏账本：修复后仍须整批回滚（修复前这里剩 2 行 = 半截数据落库）");
        db_result_clear(&r);
    }

    {
        db_icolumn cols[1];
        db_table data;
        int64_t iv[1] = {42};
        check(db_execute(c, "CREATE TABLE npk(v INTEGER)", NULL, 0, &rc, &rid, NULL) == DB_OK, "npk 建无主键表");
        memset(cols, 0, sizeof cols);
        cols[0].name = "v"; cols[0].kind = DB_COL_INT64; cols[0].n = 1; cols[0].i64 = iv;
        data.cols = cols; data.ncols = 1; data.nrows = 1;
        check(db_write_table(c, "npk", &data, DB_IF_UPDATE, 0, NULL, &r) == DB_E_BADARG,
              "无主键表上 IfExists='update' 必须报错（修复前静默追加）");
        db_result_clear(&r);
        check(q(c, "SELECT count(*) FROM npk", &r) == DB_OK && r.cols[0].i64[0] == 0,
              "被拒的 update 写入不许在表里留下任何一行");
        db_result_clear(&r);
        check(db_write_table(c, "npk", &data, DB_IF_APPEND, 0, &written, &r) == DB_OK && written == 1,
              "同一份数据用 'append' 必须仍可写（守卫不许把合法路径一起堵死）");
        db_result_clear(&r);
        check(db_execute(c, "CREATE TABLE wpk(id INTEGER PRIMARY KEY, v INTEGER)", NULL, 0, &rc, &rid, NULL) == DB_OK,
              "wpk 建主键表");
        {
            db_icolumn c2[2];
            db_table d2;
            int64_t idv[1] = {42};
            int64_t v1[1] = {7};
            memset(c2, 0, sizeof c2);
            c2[0].name = "id"; c2[0].kind = DB_COL_INT64; c2[0].n = 1; c2[0].i64 = idv;
            c2[1].name = "v";  c2[1].kind = DB_COL_INT64; c2[1].n = 1; c2[1].i64 = v1;
            d2.cols = c2; d2.ncols = 2; d2.nrows = 1;
            check(db_write_table(c, "wpk", &d2, DB_IF_UPDATE, 0, NULL, &r) == DB_OK,
                  "有主键表上 'update' 必须放行");
            db_result_clear(&r);
            v1[0] = 99;
            check(db_write_table(c, "wpk", &d2, DB_IF_UPDATE, 0, NULL, &r) == DB_OK, "同键再 update 一次");
            db_result_clear(&r);
            check(q(c, "SELECT count(*), max(v) FROM wpk", &r) == DB_OK
                  && r.cols[0].i64[0] == 1 && r.cols[1].i64[0] == 99,
                  "'update' 必须覆盖同一主键行而不是追加第二行（1 行、v=99）");
            db_result_clear(&r);
        }
    }

    {
        static const db_kind allk[] = { DB_COL_EMPTY, DB_COL_INT64, DB_COL_DOUBLE,
                                        DB_COL_TEXT, DB_COL_BLOB, DB_COL_LOGICAL,
                                        DB_COL_DATETIME };
        size_t ki;
        for (ki = 0; ki < sizeof allk / sizeof allk[0]; ki++) {
            const char *nm = db_kind_str(allk[ki]);
            db_kind back = DB_COL_EMPTY;
            char what[128];
            int ok = (db_kind_from_name(nm, &back) == 0 && back == allk[ki]);
            snprintf(what, sizeof what, "类型名往返：%s -> %s -> 同一 kind", nm, nm);
            check(ok, what);
        }
    }
    must_close(c);
}

typedef struct {
    int       id;
    db_conn  *c;
    db_status st_begin;
    db_status st_ins[3];
    db_status st_commit;
} tx_thread_arg;

static THREAD_CALL worker_tx_serial(void *a)
{
    tx_thread_arg *t = (tx_thread_arg *)a;
    db_result r;
    int i;
    t->st_begin = db_begin(t->c, NULL);
    for (i = 0; i < 3; i++) {
        char sql[64];
        snprintf(sql, sizeof sql, "INSERT INTO tx_serial VALUES (%d, %d)", t->id, i);
        t->st_ins[i] = db_execute(t->c, sql, NULL, 0, NULL, NULL, &r);
        db_result_clear(&r);
    }
    t->st_commit = db_commit(t->c);
    return (0);
}

static void t_tx_serial_r12(void)
{
    db_conn *c = NULL;
    db_result r;
    db_thread_t th[2];
    tx_thread_arg arg[2];
    db_status st;
    long long n_all = -1, n0 = -1, n1 = -1;
    int i, k;

    begin("T17 同一连接上两条事务：契约第 2 条要能被断言");
    c = db_open(":memory:", NULL, NULL, NULL, 0);
    check(c != NULL, "共享连接应能打开");
    if (!c) return;
    st = db_execute(c, "CREATE TABLE tx_serial(who INTEGER, seq INTEGER)",
                    NULL, 0, NULL, NULL, &r);
    db_result_clear(&r);
    check(st == DB_OK, "建表应成功");

    for (i = 0; i < 2; i++) {
        arg[i].id = i;
        arg[i].c = c;
        arg[i].st_begin = DB_E_SQL;
        arg[i].st_commit = DB_E_SQL;
        for (k = 0; k < 3; k++) arg[i].st_ins[k] = DB_E_SQL;
        check(th_start(&th[i], worker_tx_serial, &arg[i]) == 0, "事务线程应能起来");
    }
    for (i = 0; i < 2; i++) th_join(th[i]);

    for (i = 0; i < 2; i++) {
        char what[64];
        int all_ok = 1;
        for (k = 0; k < 3; k++) if (arg[i].st_ins[k] != DB_OK) all_ok = 0;
        snprintf(what, sizeof what, "线程 %d 的 begin 与 commit 都应是 DB_OK", i);
        check(arg[i].st_begin == DB_OK && arg[i].st_commit == DB_OK, what);
        snprintf(what, sizeof what, "线程 %d 的三条写入都该成功（不丢写）", i);
        check(all_ok, what);
    }

    st = db_query(c, "SELECT COUNT(*) FROM tx_serial", NULL, 0, 0, &r);
    if (st == DB_OK && r.nrows == 1) n_all = r.cols[0].i64[0];
    db_result_clear(&r);
    check_eq_int(n_all, 6, "两条事务合起来是 6 行，不是半个事务");

    st = db_query(c, "SELECT COUNT(*) FROM tx_serial WHERE who=0", NULL, 0, 0, &r);
    if (st == DB_OK && r.nrows == 1) n0 = r.cols[0].i64[0];
    db_result_clear(&r);
    st = db_query(c, "SELECT COUNT(*) FROM tx_serial WHERE who=1", NULL, 0, 0, &r);
    if (st == DB_OK && r.nrows == 1) n1 = r.cols[0].i64[0];
    db_result_clear(&r);
    check_eq_int(n0, 3, "线程 0 的三行都在");
    check_eq_int(n1, 3, "线程 1 的三行都在");
    check_eq_int(db_txn_depth(c), 0, "两次提交之后账本必须归零");

    {
        db_result q;
        char order[64];
        order[0] = 0;
        if (db_query(c, "SELECT who FROM tx_serial ORDER BY rowid", NULL, 0, 0, &q) == DB_OK) {
            for (k = 0; k < (int)q.nrows && k < 6; k++) {
                char piece[8];
                snprintf(piece, sizeof piece, "%lld,", (long long)q.cols[0].i64[k]);
                strncat(order, piece, sizeof order - strlen(order) - 1);
            }
            db_result_clear(&q);
        }
        printf("INFO  同连接两事务的 rowid 观察序：%s（观察，不作断言）\n", order);
    }

    must_close(c);
}

static void t_hardening_r13(void)
{
    db_conn *c = NULL;
    db_result r;
    db_value v, g;
    char err[512];
    int i, hits = 0;
    long long nstmt_got;
    db_status st;

    begin("T24 缺陷回归 R13：注释挂起 / 选项文本档 / BLOB 文本化 / 掩码重名 / 别名表自洽 / 原子上快照");
    fixture(&c);

    {
        db_result e;
        int64_t ch = 0, rid = 0;
        memset(&e, 0, sizeof e);
        st = db_execute(c, "-- 只有注释", NULL, 0, &ch, &rid, &e);
        nstmt_got = e.nstmt;
        db_result_clear(&e);
        check(st == DB_OK && nstmt_got == 0,
              "纯注释 SQL 必须返回并报告 0 条：原先 tail=cur 把游标拽回注释开头，此处永不返回");
        xdo(c, "CREATE TABLE cmt(i INTEGER)");
        memset(&e, 0, sizeof e);
        st = db_execute(c, "INSERT INTO cmt VALUES (1); -- 尾注释", NULL, 0, &ch, &rid, &e);
        nstmt_got = e.nstmt;
        db_result_clear(&e);
        check(st == DB_OK && nstmt_got == 1, "真语句 + 尾注释：执行 1 条");
        memset(&e, 0, sizeof e);
        st = db_execute(c, "INSERT INTO cmt VALUES (2); /* 块注释 */\nINSERT INTO cmt VALUES (3);",
                        NULL, 0, &ch, &rid, &e);
        nstmt_got = e.nstmt;
        db_result_clear(&e);
        check(st == DB_OK && nstmt_got == 2, "两条语句之间夹块注释：执行 2 条");
        memset(&r, 0, sizeof r);
        check(q(c, "SELECT count(*) AS n FROM cmt", &r) == DB_OK, "数一下写入条数");
        {
            long long got = -1;
            if (db_result_set_kind(&r, 0, DB_COL_INT64) == DB_OK && r.nrows == 1) got = r.cols[0].i64[0];
            db_result_clear(&r);
            check_eq_int(got, 3, "注释没有吃掉任何一条写入（三行都在）");
        }
    }

    {
        static const char *const yesv[] = { "on", "ON", "True", "yes", "1" };
        static const char *const nov[] = { "off", "FALSE", "no", "0" };
        size_t k;
        for (k = 0; k < sizeof yesv / sizeof yesv[0]; k++) {
            long long got = -1;
            db_value_set_text(&v, yesv[k]);
            st = db_set_option(c, "ForeignKeys", &v, err, sizeof err);
            if (st == DB_OK) {
                memset(&r, 0, sizeof r);
                if (q(c, "PRAGMA foreign_keys", &r) == DB_OK && r.nrows == 1
                    && db_result_set_kind(&r, 0, DB_COL_INT64) == DB_OK) got = r.cols[0].i64[0];
                db_result_clear(&r);
            }
            check(got == 1, "ForeignKeys 的每个真值文本都要让 PRAGMA 读回 1（写返回 OK 不算生效）");
        }
        for (k = 0; k < sizeof nov / sizeof nov[0]; k++) {
            long long got = -1;
            db_value_set_text(&v, nov[k]);
            st = db_set_option(c, "ForeignKeys", &v, err, sizeof err);
            if (st == DB_OK) {
                memset(&r, 0, sizeof r);
                if (q(c, "PRAGMA foreign_keys", &r) == DB_OK && r.nrows == 1
                    && db_result_set_kind(&r, 0, DB_COL_INT64) == DB_OK) got = r.cols[0].i64[0];
                db_result_clear(&r);
            }
            check(got == 0, "ForeignKeys 的每个假值文本都要让 PRAGMA 读回 0");
        }
        db_value_set_text(&v, "maybe");
        check(db_set_option(c, "ForeignKeys", &v, err, sizeof err) == DB_E_BADARG,
              "白名单外的文本取值必须明确拒绝，不许静默读成 0");
        memset(&g, 0, sizeof g);
        db_value_set_text(&v, "1");
        check(db_set_option(c, "ForeignKeys", &v, err, sizeof err) == DB_OK, "数值档仍然放行");
        check(db_get_option(c, "foreignkeys", &g, err, sizeof err) == DB_OK, "ForeignKeys 可读回");
    }

    {
        long long got_on = -1, got_off = -1;
        xdo(c, "CREATE TABLE csl(s TEXT)");
        xdo(c, "INSERT INTO csl VALUES ('ABC')");
        db_value_set_text(&v, "on");
        check(db_set_option(c, "CaseSensitiveLike", &v, err, sizeof err) == DB_OK,
              "CaseSensitiveLike='on' 接受文本档");
        memset(&r, 0, sizeof r);
        if (q(c, "SELECT count(*) AS n FROM csl WHERE s LIKE 'abc'", &r) == DB_OK) {
            if (db_result_set_kind(&r, 0, DB_COL_INT64) == DB_OK && r.nrows == 1) got_on = r.cols[0].i64[0];
        }
        db_result_clear(&r);
        memset(&r, 0, sizeof r);
        if (q(c, "SELECT count(*) AS n FROM csl WHERE s = 'ABC'", &r) == DB_OK) {
            if (db_result_set_kind(&r, 0, DB_COL_INT64) == DB_OK && r.nrows == 1)
                check_eq_int(r.cols[0].i64[0], 1, "对照臂：等值查询看得到那一行（排除空表假绿）");
        }
        db_result_clear(&r);
        check_eq_int(got_on, 0, "大小写敏感打开之后 LIKE 'abc' 不得匹配 'ABC'");
        db_value_set_text(&v, "off");
        check(db_set_option(c, "CaseSensitiveLike", &v, err, sizeof err) == DB_OK, "文本 'off' 接受");
        memset(&r, 0, sizeof r);
        if (q(c, "SELECT count(*) AS n FROM csl WHERE s LIKE 'abc'", &r) == DB_OK) {
            if (db_result_set_kind(&r, 0, DB_COL_INT64) == DB_OK && r.nrows == 1) got_off = r.cols[0].i64[0];
        }
        db_result_clear(&r);
        check_eq_int(got_off, 1, "关掉之后同一条 LIKE 必须匹配（方向与上一格相反，两格互相不可替代）");
    }

    {
        db_value_set_double(&v, NAN);
        check(db_set_option(c, "BusyTimeout", &v, err, sizeof err) == DB_E_BADARG,
              "BusyTimeout=NaN 必须拒（上一版静默回落成 5000，用户以为设上了）");
        check(db_set_option(c, "CacheSize", &v, err, sizeof err) == DB_E_BADARG, "CacheSize=NaN 必须拒");
        db_value_set_double(&v, 1e300);
        check(db_set_option(c, "CacheSize", &v, err, sizeof err) == DB_E_BADARG,
              "CacheSize=1e300 必须拒：原先 (int) 转换是 C 标准 UB（UBSan 实测 float-cast-overflow abort）");
        check(db_set_option(c, "StmtCache", &v, err, sizeof err) == DB_E_BADARG,
              "StmtCache=1e300 同样走范围判定而不是回绕");
        db_value_set_text(&v, "3000");
        check(db_set_option(c, "BusyTimeout", &v, err, sizeof err) == DB_OK, "文本 '3000' 必须被解析");
        memset(&g, 0, sizeof g);
        st = db_get_option(c, "busytimeout", &g, err, sizeof err);
        {
            long long got = -1;
            if (st == DB_OK) got = (g.kind == DB_COL_INT64) ? g.i64
                                  : (g.kind == DB_COL_DOUBLE) ? (long long)g.f64 : -1;
            check_eq_int(got, 3000, "读回值必须是 3000 而不是 0（原先文本落到 v->i64 恒 0）");
        }
        db_value_set_text(&v, "abc");
        check(db_set_option(c, "CacheSize", &v, err, sizeof err) == DB_E_BADARG, "文本非数字必须拒");
        db_value_set_double(&v, 2000.0);
        check(db_set_option(c, "CacheSize", &v, err, sizeof err) == DB_OK, "合法数值仍然放行");
    }

    {
        const char *s;
        xdo(c, "CREATE TABLE bb(b BLOB)");
        xdo(c, "INSERT INTO bb VALUES (X'4142434445464748494A4B4C4D4E4F50')");
        memset(&r, 0, sizeof r);
        check(q(c, "SELECT b FROM bb", &r) == DB_OK, "读回 16 字节 BLOB 列");
        check(db_result_set_kind(&r, 0, DB_COL_TEXT) == DB_OK, "BLOB→string 转换放行");
        s = (const char *)r.cols[0].obj[0];
        check(s != NULL, "转换后该格非空");
        if (s) {
            check_eq_int((long long)strlen(s), 2 + 32 + 1,
                         "长度由字节数导出：X' 两字符 + 32 个 hex + 收尾一个引号（原先 strlen 会读过缓冲末尾，本地 PoC 实测 64 字节块读出 65）");
            check(s[0] == 'X' && s[1] == '\'' && s[2] == '4' && s[3] == '1' && s[34] == '\'' && s[35] == '\0',
                  "文本形态是 X'4142…'，与 SQLite 自己的二进制字面量同形 ⇒ 可逆");
        }
        db_result_clear(&r);
    }

    {
        xdo(c, "CREATE TABLE mix(b BLOB)");
        xdo(c, "INSERT INTO mix VALUES (X'010203')");
        xdo(c, "INSERT INTO mix VALUES (5)");
        xdo(c, "INSERT INTO mix VALUES (2.5)");
        memset(&r, 0, sizeof r);
        check(q(c, "SELECT b FROM mix", &r) == DB_OK, "读混型列");
        check(r.cols[0].kind == DB_COL_TEXT, "整列按类型纪律提升为文本");
        check(r.cols[0].obj[0] && strcmp((const char *)r.cols[0].obj[0], "X'010203'") == 0,
              "第一格二进制块无损落成文本（原先被 free 换 NULL，掩码还说非空）");
        check(r.cols[0].isnull[0] == 0, "掩码与内容自洽：这一格确实有值");
        check(r.cols[0].obj[1] && strcmp((const char *)r.cols[0].obj[1], "5") == 0, "整数格文本化");
        check(r.cols[0].obj[2] && strcmp((const char *)r.cols[0].obj[2], "2.5") == 0, "实数格文本化");
        db_result_clear(&r);
    }

    {
        memset(&r, 0, sizeof r);
        check(q(c, "SELECT 1 AS n", &r) == DB_OK, "取一列做转换对象");
        check(db_result_set_kind(&r, 0, DB_COL_DATETIME) == DB_E_NOTSUP,
              "引擎层对 datetime 一律 NOTSUP：原先返回 DB_OK 而什么都不做 ⇒ Options 路径静默吞掉");
        db_result_clear(&r);
        memset(&r, 0, sizeof r);
        xdo(c, "CREATE TABLE dt(t TEXT)");
        xdo(c, "INSERT INTO dt VALUES ('2026-01-02 03:04:05')");
        check(q(c, "SELECT t FROM dt", &r) == DB_OK, "读一个文本列");
        check(db_result_set_kind(&r, 0, DB_COL_INT64) == DB_E_RANGE
              || db_result_set_kind(&r, 0, DB_COL_INT64) == DB_OK,
              "文本→整数要么转换要么报范围错，两档都合法（这条是形状探针，不锁死具体码）");
        db_result_clear(&r);
    }

    {
        const char *seen[2];
        char base[DB_NAME_MAX];
        char nm[DB_NAME_MAX];
        snprintf(base, sizeof base, "a_isnull");
        seen[0] = "a";
        seen[1] = base;
        snprintf(nm, sizeof nm, "a_isnull");
        db_name_make_unique(nm, sizeof nm, seen, 2);
        check(strcmp(nm, "a_isnull_2") == 0, "与已有真实列同名的掩码列必须改名（table 不接受重名列）");
        snprintf(nm, sizeof nm, "b_isnull");
        db_name_make_unique(nm, sizeof nm, seen, 2);
        check(strcmp(nm, "b_isnull") == 0, "不冲突的名字一字不改（判据不许逢词就咬）");
    }

    {
        char buf[512];
        size_t n;
        db_kind k;
        n = db_kind_alias_list(buf, sizeof buf, 0);
        check(n > 0, "别名表非空（提示语由它现生成）");
        for (i = 0; buf[i]; i++) if (buf[i] == '|') hits++;
        check_eq_int(hits + 1, (long long)n, "返回条数与串里以 | 分隔的段数一致（round-trip）");
        {
            char *p = buf;
            int okall = 1;
            while (p && *p) {
                char *s2 = strchr(p, '|');
                size_t len = s2 ? (size_t)(s2 - p) : strlen(p);
                char one[64];
                if (len >= sizeof one) { okall = 0; break; }
                memcpy(one, p, len);
                one[len] = '\0';
                if (db_kind_from_name(one, &k) != 0 || k == DB_COL_DATETIME) okall = 0;
                p = s2 ? s2 + 1 : NULL;
            }
            check(okall, "提示里每个名字都真能被解析、且 datetime 一族确实不在里面");
        }
        {
            char buf2[512];
            check(db_kind_alias_list(buf2, sizeof buf2, 1) > n,
                  "include_datetime=1 那一档条目更多（两个方向都量，而不是只量一个）");
        }
    }

    {
        db_conninfo ci, z;
        db_value_set_text(&v, "maybe");
        (void)db_set_option(c, "ForeignKeys", &v, err, sizeof err);
        db_conn_snapshot(c, &ci);
        check(ci.last_code == DB_E_BADARG, "快照里的错误码就是刚才那次失败的码");
        check(ci.last_err[0] != '\0', "快照里的错误信息非空");
        check(ci.is_open == 1, "快照能看出连接还活着");
        check_eq_int(ci.txn_depth, db_txn_depth(c), "快照的 txn_depth 与即时读一致");
        check(strcmp(ci.database, db_get_file(c)) == 0, "快照的 database 与即时读逐字一致");
        memset(&z, 99, sizeof z);
        db_conn_snapshot(NULL, &z);
        check(z.is_open == 0 && z.last_err[0] == '\0' && z.last_code == DB_OK,
              "NULL 连接的快照是全零形状而不是崩（先清零再判空）");
    }

    {
        db_options o;
        for (i = 0; i < 200; i++) {
            memset(&o, 0, sizeof o);
            (void)db_options_probe(c, "SELEKT broken(sql", &o);
        }
        memset(&o, 0, sizeof o);
        st = db_options_probe(c, "SELEKT broken(sql", &o);
        check(st != DB_OK, "坏 SQL 的探测必须失败而不是返回半成品");
        check(o.var_names == NULL && o.var_types == NULL && o.ncol == 0,
              "失败之后不得留下未清理的数组句柄（200 次重复是给 LSan 的输入形状）");
        memset(&o, 0, sizeof o);
        check(db_options_probe(c, "SELECT 1 AS one, 'x' AS two", &o) == DB_OK && o.ncol == 2,
              "正常 SQL 的探测仍然给出两列（负向臂不许把正向臂一起打死）");
        db_options_clear(&o);
    }

    must_close(c);
}

static void t_hardening_r20(void)
{
    db_conn *c = NULL;
    db_result r;
    int64_t written = 0;
    int64_t rc;
    int64_t rid;
    int64_t iv[1] = {99};
    const char *tv[1] = {"p"};
    db_icolumn cols[2];
    db_table data;
    begin("T25 R20 缺陷回归（K1 失败路径回滚 / K4 提交错误保真）");
    fixture(&c);

    xdo(c, "CREATE TABLE k1(a INTEGER, b TEXT)");
    xdo(c, "INSERT INTO k1 VALUES (7, 'keep')");
    memset(cols, 0, sizeof cols);
    cols[0].name = "x"; cols[0].kind = DB_COL_INT64; cols[0].n = 1; cols[0].i64 = iv;
    cols[1].name = "y"; cols[1].kind = DB_COL_TEXT; cols[1].n = 1;
    cols[1].obj = (const void *const *)tv;
    data.cols = cols; data.ncols = 2; data.nrows = 1; data.positional_ok = 0;
    check(db_write_table(c, "k1", &data, DB_IF_APPEND, 1, &written, &r) == DB_E_SCHEMA,
          "K1：列数一致但列名全部不匹配且非自动列名 ⇒ 报 SCHEMA（不做按位置写入）");
    db_result_clear(&r);
    check(q(c, "SELECT count(*) AS n FROM k1", &r) == DB_OK && r.cols[0].i64[0] == 1,
          "K1：失败后 Truncate 的 DELETE 必须被回滚（表内仍是那 1 行；修复前剩 0 行）");
    db_result_clear(&r);
    check(db_txn_depth(c) == 0, "K1：失败路径回滚后事务账本为 0（修复前 BEGIN IMMEDIATE 被留在打开态）");
    check(db_commit(c) != DB_OK, "K1：随后 commit 必须报「没有活跃事务」（没有任何副作用可提交）");
    check(q(c, "SELECT a, b FROM k1", &r) == DB_OK &&
          r.cols[0].i64[0] == 7 && strcmp((char *)r.cols[1].obj[0], "keep") == 0,
          "K1：原行数据逐格完好");
    db_result_clear(&r);
    {
        int64_t iv2[1] = {8};
        const char *tv2[1] = {"ok"};
        db_icolumn good[2];
        db_table g;
        memset(good, 0, sizeof good);
        good[0].name = "a"; good[0].kind = DB_COL_INT64; good[0].n = 1; good[0].i64 = iv2;
        good[1].name = "b"; good[1].kind = DB_COL_TEXT; good[1].n = 1;
        good[1].obj = (const void *const *)tv2;
        g.cols = good; g.ncols = 2; g.nrows = 1; g.positional_ok = 0;
        check(db_write_table(c, "k1", &g, DB_IF_APPEND, 0, &written, &r) == DB_OK && written == 1,
              "K1：同表随后一次合法写入照常成功（失败路径不许留下半开事务）");
        db_result_clear(&r);
    }

    xdo(c, "CREATE TABLE k4p(id INTEGER PRIMARY KEY)");
    xdo(c, "CREATE TABLE k4c(id INTEGER REFERENCES k4p(id) DEFERRABLE INITIALLY DEFERRED)");
    xdo(c, "PRAGMA foreign_keys=ON");
    memset(cols, 0, sizeof cols);
    cols[0].name = "id"; cols[0].kind = DB_COL_INT64; cols[0].n = 1; cols[0].i64 = iv;
    data.cols = cols; data.ncols = 1; data.nrows = 1; data.positional_ok = 0;
    check(db_write_table(c, "k4c", &data, DB_IF_APPEND, 0, &written, &r) == DB_E_SQL,
          "K4：延迟外键冲突使 COMMIT 失败 ⇒ 写入以 SQL 错误收场");
    check(strstr(r.errmsg, "FOREIGN KEY") != NULL || strstr(r.errmsg, "foreign key") != NULL,
          "K4：错误信息包含真实约束原因（修复前被第二次 ROLLBACK 覆盖成 cannot rollback）");
    db_result_clear(&r);
    check(q(c, "SELECT count(*) AS n FROM k4c", &r) == DB_OK && r.cols[0].i64[0] == 0,
          "K4：提交失败后整批已回滚（k4c 没有半截数据）");
    db_result_clear(&r);
    check(db_execute(c, "INSERT INTO k4p VALUES (1)", NULL, 0, &rc, &rid, NULL) == DB_OK,
          "K4：连接在提交失败回滚后仍然健康");
    must_close(c);
}

static void t_hardening_r21(void)
{
    db_conn *c = NULL;
    db_result r;
    int i, all_ok;

    begin("T26 R21 保存点深度上限 / mode 别名表同源");
    fixture(&c);

    all_ok = 1;
    for (i = 0; i < DB_TXN_MAX_DEPTH; i++)
        if (db_begin(c, NULL) != DB_OK) all_ok = 0;
    check(all_ok, "嵌套 begin 到上限（32 层）之内每层都成功");
    check(db_txn_depth(c) == DB_TXN_MAX_DEPTH, "账本深度 = 32");
    check(db_begin(c, NULL) == DB_E_NOTSUP, "第 33 层 begin 被点名拒绝（NOTSUP）");
    check(strstr(db_last_error(c), "上限") != NULL, "拒绝理由说出「上限」与处置建议");
    check(db_txn_depth(c) == DB_TXN_MAX_DEPTH, "被拒那一层不计入账本");
    all_ok = 1;
    for (i = 0; i < DB_TXN_MAX_DEPTH; i++)
        if (db_rollback(c) != DB_OK) all_ok = 0;
    check(all_ok && db_txn_depth(c) == 0, "逐层 rollback 32 次后深度归零");
    check(db_query(c, "SELECT 1 AS n", NULL, 0, 0, &r) == DB_OK,
          "顶到上限再全部回滚之后连接照常可用");
    db_result_clear(&r);
    must_close(c);

    {
        static const char *modes[] = { "ro", "read_only", "read-only", "rw", "read_write",
                                       "read-write", "append", "newcreate", "exclusive",
                                       "create_only", "mem", "temp" };
        db_conn *m;
        db_status st;
        char em[256];
        all_ok = 1;
        for (i = 0; i < (int)(sizeof modes / sizeof modes[0]); i++) {
            em[0] = '\0';
            m = db_open(":memory:", modes[i], &st, em, sizeof em);
            if (!m) all_ok = 0;
            else must_close(m);
        }
        check(all_ok, "别名表的 12 个历史拼法逐一仍然可用");
        m = db_open(":memory:", "banana", &st, em, sizeof em);
        check(m == NULL && st == DB_E_BADARG, "未知 mode 仍拒绝");
        check(strstr(em, "banana") != NULL && strstr(em, "readonly") != NULL
              && strstr(em, "memory") != NULL,
              "拒绝提示列出语义组主词（与解析同表现算）");
    }
}

static void t_datetime_tz(void)
{
    char canon[64];
    int frac = 0, tz = 0;

    begin("T27 时区归一化（UTC，跨日界与年界）");
    check(db_datetime_canonical_ms("2026-03-04 08:09:10", canon, sizeof canon, NULL) == DB_DT_DATETIME
          && strcmp(canon, "2026-03-04 08:09:10") == 0,
          "主入口对 naive 串行为不变");
    check(db_datetime_canonical_ms("2026-03-04 08:09:10Z", canon, sizeof canon, NULL) == DB_DT_NONE,
          "主入口仍拒绝时区标记（契约不放宽）");

    tz = 9;
    check(db_datetime_canonical_ms_tz("2026-03-04 08:09:10+08:00", canon, sizeof canon, &frac, &tz)
          == DB_DT_DATETIME && tz == 1 && strcmp(canon, "2026-03-04 00:09:10") == 0,
          "+08:00 归一化成 UTC");
    check(db_datetime_canonical_ms_tz("2026-03-04T08:09:10Z", canon, sizeof canon, &frac, &tz)
          == DB_DT_DATETIME && tz == 1 && strcmp(canon, "2026-03-04 08:09:10") == 0,
          "Z 即 UTC，'T' 分隔照收");
    check(db_datetime_canonical_ms_tz("2026-03-04 08:09:10+0800", canon, sizeof canon, &frac, &tz)
          == DB_DT_DATETIME && strcmp(canon, "2026-03-04 00:09:10") == 0,
          "+HHMM 紧凑形同样接受");
    check(db_datetime_canonical_ms_tz("2026-03-04 08:09:10.5+05:30", canon, sizeof canon, &frac, &tz)
          == DB_DT_DATETIME && strcmp(canon, "2026-03-04 02:39:10") == 0 && frac == 500,
          "+05:30 非整小时偏移 + 小数秒毫秒保真");
    check(db_datetime_canonical_ms_tz("2026-03-04 23:30:00-05:00", canon, sizeof canon, &frac, &tz)
          == DB_DT_DATETIME && strcmp(canon, "2026-03-05 04:30:00") == 0,
          "负偏移向后跨日界");
    check(db_datetime_canonical_ms_tz("2026-01-01 00:30:00+01:00", canon, sizeof canon, &frac, &tz)
          == DB_DT_DATETIME && strcmp(canon, "2025-12-31 23:30:00") == 0,
          "正偏移向前跨年界");
    check(db_datetime_canonical_ms_tz("0001-01-01 00:00:00+01:00", canon, sizeof canon, &frac, &tz)
          == DB_DT_NONE,
          "归一化后越出年域（year 0）判不可转换");
    check(db_datetime_canonical_ms_tz("2026-03-04 08:09:10+24:00", canon, sizeof canon, &frac, &tz)
          == DB_DT_NONE,
          "偏移小时数越界拒绝");
    check(db_datetime_canonical_ms_tz("2026-03-04", canon, sizeof canon, &frac, &tz)
          == DB_DT_DATE && tz == 0,
          "纯日期仍走主路径（offset_kind = naive）");
}


