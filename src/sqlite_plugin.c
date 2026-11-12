/* sqlite_plugin.c —— 北太天元 SQLite 插件的接口层（与主程序对接的唯一文件） */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#  ifndef _DEFAULT_SOURCE
#    define _DEFAULT_SOURCE 1
#  endif
#endif

#include "bex/bex.h"

#include "db_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define PLUGIN_NAME     "sqlite"
#define PLUGIN_VERSION  "1.0.0"
#define CONN_CLASS      "SQLiteConnection"

#define UNUSED(x) ((void)(x))

static int bxIsTableArr(const bxArray *a) { return a != NULL && bxGetClassID(a) == bxTABLE_CLASS; }
static int bxIsVoidArr(const bxArray *a)  { return a != NULL && bxGetClassID(a) == bxVOID_CLASS; }
static void str_lower_pub(const char *in, char *out, size_t cap);

#ifndef BSQL_TABLE_COPIES
#define BSQL_TABLE_COPIES 1
#endif

static void fail_oom(void);
static void report_badarg(const char *msg);

static void struct_type_err(const char *who, const char *name, const char *why);
static int bx_num_at(const bxArray *a, size_t j, double *out)
{
    if (!a) return -1;
    if (bxIsDouble(a))  { const double  *p = bxGetDoublesRO(a);  if (!p) return -1; *out = p[j]; return 0; }
    if (bxIsSingle(a))  { const float   *p = bxGetSinglesRO(a);  if (!p) return -1; *out = (double)p[j]; return 0; }
    if (bxIsInt64(a))   { const int64_t *p = bxGetInt64sRO(a);   if (!p) return -1; *out = (double)p[j]; return 0; }
    if (bxIsInt32(a))   { const int32_t *p = bxGetInt32sRO(a);   if (!p) return -1; *out = (double)p[j]; return 0; }
    if (bxIsInt16(a))   { const int16_t *p = bxGetInt16sRO(a);   if (!p) return -1; *out = (double)p[j]; return 0; }
    if (bxIsInt8(a))    { const int8_t  *p = bxGetInt8sRO(a);    if (!p) return -1; *out = (double)p[j]; return 0; }
    if (bxIsUInt64(a))  { const uint64_t *p = bxGetUInt64sRO(a); if (!p) return -1; *out = (double)p[j]; return 0; }
    if (bxIsUInt32(a))  { const uint32_t *p = bxGetUInt32sRO(a); if (!p) return -1; *out = (double)p[j]; return 0; }
    if (bxIsUInt16(a))  { const uint16_t *p = bxGetUInt16sRO(a); if (!p) return -1; *out = (double)p[j]; return 0; }
    if (bxIsUInt8(a))   { const uint8_t *p = bxGetUInt8sRO(a);   if (!p) return -1; *out = (double)p[j]; return 0; }
    return -1;
}
static int bx_int_at(const bxArray *a, size_t j, int64_t *out, const char *who, const char *name)
{
    if (!a) return -1;
    if (bxIsInt64(a))  { const int64_t  *p = bxGetInt64sRO(a);  if (!p) return -1; *out = p[j]; return 0; }
    if (bxIsInt32(a))  { const int32_t  *p = bxGetInt32sRO(a);  if (!p) return -1; *out = (int64_t)p[j]; return 0; }
    if (bxIsInt16(a))  { const int16_t  *p = bxGetInt16sRO(a);  if (!p) return -1; *out = (int64_t)p[j]; return 0; }
    if (bxIsInt8(a))   { const int8_t   *p = bxGetInt8sRO(a);   if (!p) return -1; *out = (int64_t)p[j]; return 0; }
    if (bxIsUInt64(a)) { const uint64_t *p = bxGetUInt64sRO(a); if (!p) return -1;
                        if (p[j] > (uint64_t)INT64_MAX) { struct_type_err(who, name, "超过 int64 上界的 uint64"); return -1; }
                        *out = (int64_t)p[j]; return 0; }
    if (bxIsUInt32(a)) { const uint32_t *p = bxGetUInt32sRO(a); if (!p) return -1; *out = (int64_t)p[j]; return 0; }
    if (bxIsUInt16(a)) { const uint16_t *p = bxGetUInt16sRO(a); if (!p) return -1; *out = (int64_t)p[j]; return 0; }
    if (bxIsUInt8(a))  { const uint8_t  *p = bxGetUInt8sRO(a);  if (!p) return -1; *out = (int64_t)p[j]; return 0; }
    {   double d;
        int ok = 0;
        if (bx_num_at(a, j, &d) != 0) return -1;
        *out = db_d2i(d, &ok);
        if (!ok) { struct_type_err(who, name, "需要整数而该格是 NaN/Inf/带小数/超出 int64"); return -1; }
        return 0;
    }
}

static void struct_type_err(const char *who, const char *name, const char *why)
{
    char msg[300];
    snprintf(msg, sizeof msg, "%s：结构体字段 '%s' 取数失败（%s）。"
                 "同一字段的各元素请保持可共同存放的数值类型。", who ? who : "?",
             name ? name : "?", why ? why : "类型不符");
    report_badarg(msg);
}


typedef struct {
    db_conn  *db;
} ConnBox;

static _Thread_local const ConnBox *g_call_conn;

static void report_badarg(const char *msg)
{
    const ConnBox *b = g_call_conn;
    if (b && b->db) db_note_error(b->db, DB_E_BADARG, msg);
    bxErrMsgTxt(msg);
}

static int g_conn_sid = 0;

static void *conn_dup(const void *p)
{
    const ConnBox *src = (const ConnBox *)p;
    ConnBox *dst = (ConnBox *)malloc(sizeof(ConnBox));
    if (!dst) return NULL;
    dst->db = db_conn_acquire(src->db);
    return dst;
}

static void conn_delete(void *p)
{
    ConnBox *b = (ConnBox *)p;
    if (!b) return;
    if (db_conn_release(b->db)) db_conn_free(b->db);
    free(b);
}

static char *conn_to_string(const void *p)
{
    const ConnBox *b = (const ConnBox *)p;
    char *s = (char *)malloc(1024);
    if (!s) return NULL;
    if (!b || !b->db) { snprintf(s, 1024, "  无效的 SQLite 连接对象\n"); return s; }
    snprintf(s, 1024,
        "  SQLite 数据库连接\n"
        "          Database   : %s\n"
        "          IsOpen     : %s\n"
        "          IsReadOnly : %s\n"
        "          Mode       : '%s'\n"
        "          TxnDepth   : %d\n"
        "          SqliteVer  : %s\n",
        db_get_file(b->db),
        db_isopen(b->db) ? "true" : "false",
        db_is_readonly(b->db) ? "true" : "false",
        db_get_mode(b->db),
        db_txn_depth(b->db),
        db_sqlite_version());
    return s;
}

static void conn_string_delete(char *s) { free(s); }

static void f_dotref(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b;
    char f[DB_FIELDREF_MAX];
    if (nlhs > 1 || nrhs != 2) {
        bxErrMsgTxt("运算符 dotref 的调用参数个数不符合预期。");
        return;
    }
    if (!prhs[0] || !bxIsExtern(prhs[0]) || !bxIsExternID(prhs[0], g_conn_sid)) {
        bxErrMsgTxt("点索引的左侧必须是 sqlite() 返回的连接对象。");
        return;
    }
    b = (const ConnBox *)bxGetCStruct(g_conn_sid, prhs[0]);
    if (!b) { bxErrMsgTxt("点索引的左侧必须是 sqlite() 返回的连接对象。"); return; }
    if (bxAsCStr(prhs[1], f, sizeof f) != 0) {
        bxErrMsgTxt("字段名必须为字符向量或字符串标量。");
        return;
    }
    if (nlhs < 1) { bxErrMsgTxt("点索引需要至少一个输出参数。"); return; }
    {
        db_conninfo ci;
        bxArray *v = NULL;
        db_conn_snapshot(b->db, &ci);
        if (!strcmp(f, "Database"))        v = bxCreateStringScalar(ci.database);
        else if (!strcmp(f, "IsOpen"))     v = bxCreateLogicalScalar(ci.is_open ? true : false);
        else if (!strcmp(f, "IsReadOnly")) v = bxCreateLogicalScalar(ci.readonly ? true : false);
        else if (!strcmp(f, "Mode"))       v = bxCreateStringScalar(ci.mode);
        else if (!strcmp(f, "TxnDepth"))   v = bxCreateDoubleScalar((double)ci.txn_depth);
        else if (!strcmp(f, "LastError"))  v = bxCreateStringScalar(ci.last_err);
        else if (!strcmp(f, "Version"))    v = bxCreateStringScalar(db_sqlite_version());
        else {
            bxErrMsgTxt("不支持的字段。可访问：Database、IsOpen、IsReadOnly、Mode、TxnDepth、LastError、Version。");
            return;
        }
        if (!v) { fail_oom(); return; }
        plhs[0] = v;
    }
}



static const ConnBox *need_conn(const bxArray *a, const char *who)
{
    const ConnBox *b;
    if (!a || !bxIsExtern(a) || !bxIsExternID(a, g_conn_sid)) {
        char msg[256];
        snprintf(msg, sizeof msg, "%s：第 1 个参数必须是 sqlite() 返回的 %s 对象。", who, CONN_CLASS);
        report_badarg(msg);
        return NULL;
    }
    b = (const ConnBox *)bxGetCStruct(g_conn_sid, a);
    if (!b || !b->db) { report_badarg("连接对象内部数据无效（不应发生，请反馈）。"); return NULL; }
    g_call_conn = b;
    return b;
}

static int arg_cstr(const bxArray *a, char *buf, size_t cap, const char *who, const char *what)
{
    if (!a) { snprintf(buf, cap, "%s", ""); return 1; }
    if (bxAsCStr(a, buf, (baSize)cap) != 0) {
        char msg[300];
        snprintf(msg, sizeof msg, "%s：%s 必须为字符向量或字符串标量。", who, what);
        report_badarg(msg);
        return 1;
    }
    return 0;
}

static double arg_num(const bxArray *a, const char *who, const char *what, int *bad)
{
    if (bad) *bad = 0;
    if (!a || !bxIsNumeric(a) || bxGetNumberOfElements(a) != 1) {
        char msg[300];
        snprintf(msg, sizeof msg, "%s：%s 必须是标量数值。", who, what);
        report_badarg(msg);
        if (bad) *bad = 1;
        return 0;
    }
    return bxGetScalar(a);
}

static int arg_logical(const bxArray *a, const char *who, const char *what, int *bad)
{
    if (bad) *bad = 0;
    if (!a) { if (bad) *bad = 1; return 0; }
    if (bxIsLogical(a)) {
        if (bxGetNumberOfElements(a) != 1) {
            char msg[300];
            snprintf(msg, sizeof msg, "%s：%s 必须是标量逻辑值。", who, what);
            report_badarg(msg);
            *bad = 1; return 0;
        }
        {   const bool *lp = bxGetLogicalsRO(a);
            return (lp && lp[0]) ? 1 : 0;
        }
    }
    if (bxIsNumeric(a) && bxGetNumberOfElements(a) == 1) return bxGetScalar(a) != 0;
    {
        char msg[300];
        snprintf(msg, sizeof msg, "%s：%s 必须是逻辑值 true/false。", who, what);
        report_badarg(msg);
        *bad = 1; return 0;
    }
}

static int check_name_value(int base, int nrhs, const bxArray *prhs[],
                            const char *who, const char *const *allowed, size_t nallowed)
{
    int i;
    size_t k;
    char seen[24][DB_KEY_MAX];
    int seen_at[24];
    int nseen = 0;
    if (nrhs < base) return 0;
    if (((nrhs - base) & 1) != 0) {
        char msg[300];
        snprintf(msg, sizeof msg,
                 "%s：name-value 参数必须成对出现（检测到奇数个尾部参数）。正确形式：%s(..., 'MaxRows', 10)。",
                 who, who);
        report_badarg(msg);
        return 1;
    }
    for (i = base; i < nrhs; i += 2) {
        char nm[DB_KEY_MAX], low[DB_KEY_MAX];
        size_t q;
        int found = 0;
        if (arg_cstr(prhs[i], nm, sizeof nm, who, "选项名")) return 1;
        str_lower_pub(nm, low, sizeof low);
        for (q = 0; q < nallowed; q++) {
            char w[DB_KEY_MAX];
            str_lower_pub(allowed[q], w, sizeof w);
            if (!strcmp(w, low)) { found = 1; break; }
        }
        for (q = 0; q < (size_t)nseen; q++) {
            if (!strcmp(seen[q], low)) {
                char msg[300];
                snprintf(msg, sizeof msg,
                         "%s：选项 '%s' 出现了两次（第 %d 与第 %d 个参数）。同名只留一条，"
                         "本接口不会替你挑哪一个生效。", who, nm, seen_at[q] + 1, i + 1);
                report_badarg(msg);
                return 1;
            }
        }
        if (nseen >= (int)(sizeof seen / sizeof seen[0])) {
            bxErrMsgTxt("选项条数超出本接口一次可核对的上限（24 条），请拆分调用。");
            return 1;
        }
        snprintf(seen[nseen], DB_KEY_MAX, "%s", low);
        seen_at[nseen] = i;
        nseen++;
        if (!found) {
            char msg[600];
            int o = snprintf(msg, sizeof msg, "%s：未知选项 '%s'。可用选项：", who, nm);
            for (k = 0; k < nallowed && o < (int)sizeof msg - 4; k++)
                o += snprintf(msg + o, sizeof msg - o, "%s%s", k ? "、" : "", allowed[k]);
            snprintf(msg + o, sizeof msg - o, "。");
            report_badarg(msg);
            return 1;
        }
    }
    return 0;
}

static void str_lower_pub(const char *in, char *out, size_t cap)
{
    size_t i = 0;
    if (!in || !out || cap == 0) return;
    for (; in[i] && i + 1 < cap; i++) out[i] = (char)((in[i] >= 'A' && in[i] <= 'Z') ? in[i] + 32 : in[i]);
    out[i] = '\0';
}

static int opt_value_is(const char *got, const char *lit)
{
    char low[DB_KEY_MAX];
    str_lower_pub(got, low, sizeof low);
    return !strcmp(low, lit);
}

static int opt_idx(int base, int nrhs, const bxArray *prhs[], const char *name)
{
    int i;
    char want[DB_KEY_MAX], got[DB_KEY_MAX];
    str_lower_pub(name, want, sizeof want);
    for (i = base; i < nrhs; i += 2) {
        if (bxAsCStr(prhs[i], got, sizeof got) != 0) continue;
        str_lower_pub(got, got, sizeof got);
        if (!strcmp(got, want)) return i + 1;
    }
    return -1;
}

static char **arg_strlist(const bxArray *a, size_t *count, const char *who, const char *what)
{
    char **v = NULL;
    size_t n = 0, i;
    *count = 0;
    if (!a) return NULL;
    if (bxIsCell(a)) {
        n = (size_t)bxGetNumberOfElements(a);
        v = (char **)calloc(n ? n : 1, sizeof(char *));
        if (!v) return NULL;
        for (i = 0; i < n; i++) {
            const bxArray *e = bxGetCellRO(a, (baIndex)i);
            char buf[DB_NAME_MAX];
            if (!e || arg_cstr(e, buf, sizeof buf, who, what)) {
                size_t j; for (j = 0; j < i; j++) free(v[j]); free(v); return NULL;
            }
            v[i] = strdup(buf);
            if (!v[i]) { size_t j; for (j = 0; j < i; j++) free(v[j]); free(v); return NULL; }
        }
    } else if (bxIsString(a)) {
        n = (size_t)bxGetNumberOfElements(a);
        v = (char **)calloc(n ? n : 1, sizeof(char *));
        if (!v) return NULL;
        for (i = 0; i < n; i++) {
            const char *s = bxGetString(a, (baIndex)i);
            v[i] = strdup(s ? s : "");
            if (!v[i]) { size_t j; for (j = 0; j < i; j++) free(v[j]); free(v); return NULL; }
        }
    } else if (bxIsChar(a)) {
        char buf[DB_NAME_MAX];
        if (arg_cstr(a, buf, sizeof buf, who, what)) return NULL;
        v = (char **)calloc(1, sizeof(char *));
        if (!v) return NULL;
        v[0] = strdup(buf);
        if (!v[0]) { free(v); return NULL; }
        n = 1;
    } else {
        char msg[300];
        snprintf(msg, sizeof msg, "%s：%s 必须是字符向量、字符串数组或元胞数组。", who, what);
        report_badarg(msg);
        return NULL;
    }
    *count = n;
    return v;
}

static void free_strlist(char **v, size_t n)
{
    size_t i;
    if (!v) return;
    for (i = 0; i < n; i++) free(v[i]);
    free(v);
}


typedef struct {
    const char *null_text;
    char        null_buf[DB_NAME_MAX];
    int         null_mask;
    int         convert_datetime;
    size_t      max_rows;
} conv_opts;

static void fail_oom(void) { bxErrMsgTxt("内存不足，无法完成本次操作。"); }

static void badarg_at(const ConnBox *b, const char *msg)
{
    if (b && b->db) db_note_error(b->db, DB_E_BADARG, msg);
    bxErrMsgTxt(msg);
}

static const char *col_display_name(const db_column *c, size_t idx, char *buf, size_t cap)
{
    if (c->name[0] && strcmp(c->name, "?column?") != 0) {
        snprintf(buf, cap, "%s", c->name);
    } else {
        snprintf(buf, cap, "Var%u", (unsigned)(idx + 1));
    }
    return buf;
}

static bxArray *int_col_to_bx(const db_column *c)
{
    size_t i;
    int needs64 = 0;
    for (i = 0; i < c->n; i++) {
        if (c->isnull[i]) continue;
        if (c->i64[i] > INT64_EXACT_LIMIT || c->i64[i] < -INT64_EXACT_LIMIT) { needs64 = 1; break; }
    }
    if (!needs64) {
        bxArray *a = bxCreateDoubleMatrix((baSize)c->n, 1, bxREAL);
        double *d;
        if (!a) return NULL;
        d = bxGetDoublesRW(a);
        for (i = 0; i < c->n; i++) d[i] = c->isnull[i] ? NAN : (double)c->i64[i];
        return a;
    }
    if (c->nnull > 0) {
        bxArray *a = bxCreateStringMatrix((baSize)c->n, 1);
        if (!a) return NULL;
        for (i = 0; i < c->n; i++) {
            char buf[DB_NUMBUF_MAX];
            if (c->isnull[i]) bxSetString(a, (baIndex)i, "");
            else { snprintf(buf, sizeof buf, "%lld", (long long)c->i64[i]); bxSetString(a, (baIndex)i, buf); }
        }
        return a;
    }
    {
        bxArray *a = bxCreateNumericMatrix((baSize)c->n, 1, bxINT64_CLASS, bxREAL);
        int64_t *p;
        if (!a) return NULL;
        p = bxGetInt64sRW(a);
        for (i = 0; i < c->n; i++) p[i] = c->isnull[i] ? 0 : c->i64[i];
        return a;
    }
}

static bxArray *double_col_to_bx(const db_column *c)
{
    bxArray *a = bxCreateDoubleMatrix((baSize)c->n, 1, bxREAL);
    double *d;
    size_t i;
    if (!a) return NULL;
    d = bxGetDoublesRW(a);
    for (i = 0; i < c->n; i++) d[i] = c->isnull[i] ? NAN : c->f64[i];
    return a;
}

static bxArray *logical_col_to_bx(const db_column *c)
{
    if (c->nnull > 0) {
        bxArray *a = bxCreateDoubleMatrix((baSize)c->n, 1, bxREAL);
        double *d; size_t i;
        if (!a) return NULL;
        d = bxGetDoublesRW(a);
        for (i = 0; i < c->n; i++) d[i] = c->isnull[i] ? NAN : (double)(c->i64[i] != 0);
        return a;
    }
    {
        bxArray *a = bxCreateLogicalMatrix((baSize)c->n, 1);
        bool *p; size_t i;
        if (!a) return NULL;
        p = bxGetLogicalsRW(a);
        for (i = 0; i < c->n; i++) p[i] = c->i64[i] != 0;
        return a;
    }
}

static bxArray *text_col_to_bx(const db_column *c, const conv_opts *co)
{
    bxArray *a = bxCreateStringMatrix((baSize)c->n, 1);
    size_t i;
    if (!a) return NULL;
    for (i = 0; i < c->n; i++) {
        if (c->isnull[i] || !c->obj[i]) bxSetString(a, (baIndex)i, co->null_text ? co->null_text : "");
        else bxSetString(a, (baIndex)i, (const char *)c->obj[i]);
    }
    return a;
}

/* 用内核日期类型落地一列。两道闸，各挡一类失真：
 *  第一道（db_core 的 db_datetime_canonical）：每一行都必须是形状正确且日历
 *      合法的日期串（内核解析器只认 "YYYY-MM-DD HH:MM:SS" 一种形状，且对越界
 *      字段静默规范化，所以这类串在这里挡掉，不许半套落地）。
 *  第二道（函数内的回读比对）：写完把显示串读回来，与规范化串逐字符相等才算
 *      落地——挡住「形状合法但内核历法读法不同」与「解析格式全进程粘滞造成的
 *      时分秒静默丢失」。两种形状一律用同一个带秒格式，短格式永不设置。
 * 序列值按 UTC 毫秒存放，1970 年之前为负数，因此不许用「为正」当判据。 */
static bxArray *datetime_col_to_bx(const db_column *c, int *converted)
{
    char canon[DB_FMT_MAX];
    char disp[DB_FMT_MAX];
    char src[DB_TYPE_MAX];
    const char *fmt;
    bxArray *a;
    const double *dv;
    size_t i, nset = 0;
    int frc, rc;
    int tz_kind = -1;

    if (converted) *converted = 0;
    fmt = db_datetime_format(DB_DT_DATETIME);
    if (!fmt) return NULL;
    if (strcmp(fmt, db_datetime_format(DB_DT_DATE)) != 0
        || strcmp(fmt, db_datetime_format(DB_DT_TIME)) != 0) return NULL;

    for (i = 0; i < c->n; i++) {
        int probe_frac = 0, probe_tz = 0;
        if (c->isnull[i] || !c->obj[i]) continue;
        if (db_datetime_canonical_ms_tz((const char *)c->obj[i], canon, sizeof canon,
                                        &probe_frac, &probe_tz) == DB_DT_NONE)
            return NULL;
        if (nset > 0 && probe_tz != tz_kind) return NULL;
        tz_kind = probe_tz;
        nset++;
    }
    if (nset == 0) return NULL;

    a = bxCreateDatetimeMatrix((baSize)c->n, 1);
    if (!a) return NULL;
    frc = bxSetDatetimeFormat(a, fmt);
    if (frc != 0) { bxDestroyArray(a); return NULL; }
    for (i = 0; i < c->n; i++) {
        double base, after;
        int frac = 0;
        double *rw;

        if (c->isnull[i] || !c->obj[i]) continue;
        snprintf(src, sizeof src, "%s", (const char *)c->obj[i]);
        if (db_datetime_canonical_ms_tz(src, canon, sizeof canon, &frac, NULL) == DB_DT_NONE) {
            bxDestroyArray(a); return NULL;
        }
        rc = bxSetDatetimeByString(a, (baIndex)i, canon);
        if (rc != 0) { bxDestroyArray(a); return NULL; }
        dv = bxGetDatetimesRO(a);
        if (!dv || isnan(dv[i])) { bxDestroyArray(a); return NULL; }
        base = dv[i];
        if (frac > 0) {
            rw = bxGetDatetimesRW(a);
            if (!rw) { bxDestroyArray(a); return NULL; }
            rw[i] = base + (double)frac;
            dv = bxGetDatetimesRO(a);
            if (!dv) { bxDestroyArray(a); return NULL; }
            after = dv[i];
            if (!(after == base + (double)frac)) { bxDestroyArray(a); return NULL; }
        }
        disp[0] = '\0';
        bxGetDatetimeDisplayString(a, (baIndex)i, disp, (baSize)sizeof disp);
        if (strcmp(disp, canon) != 0) { bxDestroyArray(a); return NULL; }
    }
    if (converted) *converted = 1;
    return a;
}

static bxArray *blob_col_to_bx(const db_column *c)
{
    bxArray *cell = bxCreateCellMatrix((baSize)c->n, 1);
    size_t i;
    if (!cell) return NULL;
    for (i = 0; i < c->n; i++) {
        size_t len = (!c->isnull[i] && c->olen) ? c->olen[i] : 0;
        const unsigned char *src = (!c->isnull[i] && c->obj) ? (const unsigned char *)c->obj[i] : NULL;
        bxArray *v = bxCreateNumericMatrix(1, (baSize)len, bxUINT8_CLASS, bxREAL);
        if (!v) {
            bxDestroyArray(cell);
            return NULL;
        }
        {   unsigned char *dst = bxGetUInt8sRW(v);
            if (len && src && dst) memcpy(dst, src, len);
        }
        bxSetCell(cell, (baIndex)i, v);
    }
    return cell;
}

static bxArray *one_col_to_bx(const db_column *c, const conv_opts *co)
{
    switch (c->kind) {
    case DB_COL_INT64:   return int_col_to_bx(c);
    case DB_COL_DOUBLE:  return double_col_to_bx(c);
    case DB_COL_LOGICAL: return logical_col_to_bx(c);
    case DB_COL_BLOB:    return blob_col_to_bx(c);
    case DB_COL_DATETIME:
    case DB_COL_TEXT:
    case DB_COL_EMPTY:
    default:
        if (co->convert_datetime &&
            (strstr(c->decltype, "DATE") || strstr(c->decltype, "TIME"))) {
            int ok = 0;
            bxArray *a = datetime_col_to_bx(c, &ok);
            if (a) return a;
        }
        return text_col_to_bx(c, co);
    }
}

static bxArray *result_to_table(const db_result *r, const conv_opts *co)
{
    size_t i, out_cols = 0, o = 0;
    bxArray *t;
    char *namebuf = NULL;
    const char **names = NULL;
    char *realbuf = NULL;
    const char **realnames = NULL;

    for (i = 0; i < r->ncols; i++) {
        out_cols++;
        if (co->null_mask && r->cols[i].nnull) out_cols++;
    }
    t = bxCreateTable((baSize)r->nrows, (baSize)out_cols);
    if (!t) {
        if (out_cols == 0) bxErrMsgTxt("内部：宿主拒绝了 0 列结果表，请把这条 SQL 反馈给作者。");
        return NULL;
    }
    if (out_cols == 0) return t;

    namebuf = (char *)calloc(out_cols, DB_NAME_MAX);
    names = (const char **)calloc(out_cols, sizeof(char *));
    if (!namebuf || !names) goto memfail;

    realbuf = (char *)calloc(r->ncols ? r->ncols : 1, DB_NAME_MAX);
    realnames = (const char **)calloc(r->ncols ? r->ncols : 1, sizeof(char *));
    if (!realbuf || !realnames) goto memfail;
    for (i = 0; i < r->ncols; i++) {
        col_display_name(&r->cols[i], i, realbuf + i * DB_NAME_MAX, DB_NAME_MAX);
        realnames[i] = realbuf + i * DB_NAME_MAX;
    }

    for (i = 0; i < r->ncols; i++) {
        const db_column *c = &r->cols[i];
        const char *nm = realnames[i];
        bxArray *a;
        a = one_col_to_bx(c, co);
        if (!a) goto memfail;
        snprintf(namebuf + o * DB_NAME_MAX, DB_NAME_MAX, "%s", nm);
        names[o] = namebuf + o * DB_NAME_MAX;
        bxSetTableColumn(t, (baIndex)o, a);
#if BSQL_TABLE_COPIES
        bxDestroyArray(a);
#endif
        o++;
        if (co->null_mask && c->nnull) {
            bxArray *m = bxCreateLogicalMatrix((baSize)c->n, 1);
            bool *p;
            size_t k;
            if (!m) goto memfail;
            p = bxGetLogicalsRW(m);
            for (k = 0; k < c->n; k++) p[k] = c->isnull[k] != 0;
            snprintf(namebuf + o * DB_NAME_MAX, DB_NAME_MAX, "%.*s_isnull", DB_NAME_MAX - 10, nm);
            db_name_make_unique(namebuf + o * DB_NAME_MAX, DB_NAME_MAX, realnames, r->ncols);
            names[o] = namebuf + o * DB_NAME_MAX;
            bxSetTableColumn(t, (baIndex)o, m);
#if BSQL_TABLE_COPIES
            bxDestroyArray(m);
#endif
            o++;
        }
    }
    for (i = 1; i < out_cols; i++) {
        db_name_make_unique((char *)names[i], DB_NAME_MAX, names, i);
    }
    free((void *)realnames);
    free(realbuf);
    realnames = NULL; realbuf = NULL;
    bxSetTableColumnNames(t, names);
    free((void *)names);
    free(namebuf);
    return t;

memfail:
    free((void *)names);
    free(namebuf);
    free((void *)realnames);
    free(realbuf);
    bxDestroyArray(t);
    fail_oom();
    return NULL;
}

static bxArray *make_struct(int nfields, const char **fields)
{
    return bxCreateStructMatrix(1, 1, nfields, fields);
}


typedef struct {
    db_icolumn *cols;
    char       *names;
    void       *keep;
    size_t      ncols, nrows;
    int         positional_ok;
} input_table;

static void *keep_push(void **head, size_t n);

typedef struct keep_node { struct keep_node *next; } keep_node;

static void *keep_push(void **head, size_t n)
{
    keep_node *node = (keep_node *)malloc(n + sizeof(keep_node));
    void *p;
    if (!node) return NULL;
    node->next = (struct keep_node *)*head;
    *head = node;
    p = (void *)(node + 1);
    return p;
}

static void keep_free(void *head)
{
    keep_node *n = (keep_node *)head;
    while (n) { keep_node *nx = n->next; free(n); n = nx; }
}

static char *keep_strdup(void **keep, const char *s)
{
    size_t n;
    char *p;
    if (!s) return NULL;
    n = strlen(s) + 1;
    p = (char *)keep_push(keep, n);
    if (p) memcpy(p, s, n);
    return p;
}

static int fill_from_cell(const bxArray *a, size_t n, db_icolumn *col, const char *name, void **keep, const char *who)
{
        size_t i;
        void **obj = (void **)keep_push(keep, (n ? n : 1) * (sizeof(void *) + sizeof(uint8_t) + sizeof(size_t)));
        char **sp;
        uint8_t *nul;
        size_t *ol;
        int isblob = 1, k;
        if (!obj) return -1;
        sp = (char **)obj;
        nul = (uint8_t *)(sp + n);
        ol = (size_t *)(nul + n);
        memset(nul, 0, n);
        isblob = (n > 0) ? 1 : 0;
        for (k = 0; isblob && (size_t)k < n; k++) {
            const bxArray *e = bxGetCellRO(a, (baIndex)k);
            if (!e || bxIsVoidArr(e) || bxGetNumberOfElements(e) == 0) continue;
            if (!bxIsUInt8(e)) isblob = 0;
        }
        if (isblob) {
            col->kind = DB_COL_BLOB;
            col->obj = (const void *const *)sp;
            col->olen = ol;
            col->isnull = nul;
            for (i = 0; i < n; i++) {
                const bxArray *e = bxGetCellRO(a, (baIndex)i);
                if (!e || bxIsVoidArr(e) || bxGetNumberOfElements(e) == 0) { nul[i] = 1; sp[i] = NULL; ol[i] = 0; continue; }
                if (!bxIsUInt8(e)) { bxErrMsgTxt("元胞里混有非 uint8 元素，无法作为二进制列写入。"); return -1; }
                ol[i] = (size_t)bxGetNumberOfElements(e);
                sp[i] = (void *)bxGetUInt8sRO(e);
            }
            return 0;
        }
        if (n) {
            const bxArray *e0 = bxGetCellRO(a, 0);
            if (e0 && (bxIsString(e0) || bxIsChar(e0))) {
                void **sp2 = (void **)keep_push(keep, n * (sizeof(void *) + sizeof(uint8_t)));
                uint8_t *nul2;
                if (!sp2) return -1;
                nul2 = (uint8_t *)(sp2 + n);
                memset(nul2, 0, n);
                col->kind = DB_COL_TEXT;
                col->obj = (const void *const *)sp2;
                col->isnull = nul2;
                for (i = 0; i < n; i++) {
                    const bxArray *e = bxGetCellRO(a, (baIndex)i);
                    char buf[DB_NAME_MAX];
                    if (!e || bxGetNumberOfElements(e) == 0) { nul2[i] = 1; sp2[i] = NULL; continue; }
                    if (arg_cstr(e, buf, sizeof buf, who, name)) return -1;
                    sp2[i] = keep_strdup(keep, buf);
                    if (!sp2[i]) return -1;
                }
                return 0;
            }
        }
        {
            int all_int = 1;
            for (i = 0; i < n; i++) {
                const bxArray *e = bxGetCellRO(a, (baIndex)i);
                if (!e || bxGetNumberOfElements(e) == 0) continue;
                if (bxIsNumeric(e)) {
                    double d = bxGetScalar(e);
                    if (!isfinite(d) || d != floor(d)) all_int = 0;
                } else if (!bxIsLogical(e)) {
                    bxErrMsgTxt("元胞列只能包含标量数值、逻辑值、字符串或 uint8 向量。");
                    return -1;
                }
            }
            if (all_int) {
                int64_t *iv = (int64_t *)keep_push(keep, n * sizeof(int64_t));
                if (!iv) return -1;
                col->kind = DB_COL_INT64;
                col->i64 = iv;
                col->isnull = nul;
                for (i = 0; i < n; i++) {
                    const bxArray *e = bxGetCellRO(a, (baIndex)i);
                    if (!e || bxGetNumberOfElements(e) == 0) { nul[i] = 1; iv[i] = 0; continue; }
                    if (bxIsNumeric(e)) { iv[i] = (int64_t)bxGetScalar(e); continue; }
                    {   const bool *lp = bxGetLogicalsRO(e);
                        iv[i] = (lp && lp[0]) ? 1 : 0;
                    }
                }
            } else {
                double *dv = (double *)keep_push(keep, n * sizeof(double));
                if (!dv) return -1;
                col->kind = DB_COL_DOUBLE;
                col->f64 = dv;
                col->isnull = nul;
                for (i = 0; i < n; i++) {
                    const bxArray *e = bxGetCellRO(a, (baIndex)i);
                    if (!e || bxGetNumberOfElements(e) == 0) { nul[i] = 1; dv[i] = NAN; continue; }
                    if (bxIsNumeric(e)) { dv[i] = bxGetScalar(e); continue; }
                    {   const bool *lp = bxGetLogicalsRO(e);
                        dv[i] = (lp && lp[0]) ? 1.0 : 0.0;
                    }
                }
            }
        }
        return 0;
}

static int fill_from_string_column(const bxArray *a, size_t n, size_t nrows, db_icolumn *col, const char *name, void **keep, const char *who)
{
        size_t i;
        void **sp = (void **)keep_push(keep, (n ? n : 1) * (sizeof(void *) + sizeof(uint8_t)));
        uint8_t *nul;
        if (!sp) return -1;
        nul = (uint8_t *)(sp + n);
        memset(nul, 0, n);
        col->kind = DB_COL_TEXT;
        col->obj = (const void *const *)sp;
        col->isnull = nul;
        for (i = 0; i < n; i++) {
            const char *s = bxGetString(a, (baIndex)i);
            if (!s) { nul[i] = 1; sp[i] = NULL; }
            else sp[i] = (void *)s;
        }
        if (nrows && n != nrows) {
            char msg[300];
            snprintf(msg, sizeof msg, "%s：列 '%s' 有 %u 个元素，与要写入的 %u 行不一致。",
                     who, name ? name : "?", (unsigned)n, (unsigned)nrows);
            report_badarg(msg);
            return -2;
        }
        return 0;
}

static int fill_from_numeric(const bxArray *a, size_t n, db_icolumn *col, void **keep)
{
        int isint = bxIsInt8(a) || bxIsInt16(a) || bxIsInt32(a) || bxIsInt64(a) ||
                    bxIsUInt8(a) || bxIsUInt16(a) || bxIsUInt32(a) || bxIsUInt64(a);
        size_t i;
        if (isint) {
            int64_t *v = (int64_t *)keep_push(keep, (n ? n : 1) * (sizeof(int64_t) + sizeof(uint8_t)));
            uint8_t *nul;
            if (!v) return -1;
            nul = (uint8_t *)(v + n);
            memset(nul, 0, n);
            col->kind = DB_COL_INT64; col->i64 = v; col->isnull = nul;
            for (i = 0; i < n; i++) {
                if (bxIsInt64(a)) v[i] = bxGetInt64sRO(a)[i];
                else if (bxIsInt32(a)) v[i] = bxGetInt32sRO(a)[i];
                else if (bxIsInt16(a)) v[i] = bxGetInt16sRO(a)[i];
                else if (bxIsInt8(a)) v[i] = bxGetInt8sRO(a)[i];
                else if (bxIsUInt64(a)) {
                    const uint64_t *pu = bxGetUInt64sRO(a);
                    uint64_t uval = pu ? pu[i] : 0;
                    if (uval > (uint64_t)INT64_MAX) {
                        report_badarg("写入被拒绝：某个 uint64 元素超过 int64 上界（直接写入会被回绕）。"
                                      "请改用 int64 范围内的值，或把该列写成 double/文本。");
                        return -1;
                    }
                    v[i] = (int64_t)uval;
                }
                else if (bxIsUInt32(a)) v[i] = bxGetUInt32sRO(a)[i];
                else if (bxIsUInt16(a)) v[i] = bxGetUInt16sRO(a)[i];
                else v[i] = bxGetUInt8sRO(a)[i];
            }
            return 0;
        } else {
            double *v = (double *)keep_push(keep, (n ? n : 1) * (sizeof(double) + sizeof(uint8_t)));
            uint8_t *nul;
            const double *src = bxIsSingle(a) ? NULL : bxGetDoublesRO(a);
            if (!v) return -1;
            nul = (uint8_t *)(v + n);
            col->kind = DB_COL_DOUBLE; col->f64 = v; col->isnull = nul;
            for (i = 0; i < n; i++) {
                double d = src ? src[i] : (double)bxGetSinglesRO(a)[i];
                if (isnan(d)) { nul[i] = 1; v[i] = 0; }
                else { nul[i] = 0; v[i] = d; }
            }
            return 0;
        }
}

static int fill_from_vector(const bxArray *a, size_t nrows, db_icolumn *col,
                            const char *name, void **keep, const char *who)
{
    size_t n = (size_t)bxGetNumberOfElements(a);
    memset(col, 0, sizeof *col);
    col->name = name;
    col->n = n;
    if (bxIsTableArr(a) || bxIsStruct(a)) {
        char msg[300];
        snprintf(msg, sizeof msg, "%s：数据列里不能再嵌套 table/struct，请先展平（每列一个一维元胞或向量）或改用 table 输入。", who);
        report_badarg(msg);
        return -1;
    }
    if (bxIsLogical(a)) {
        const bool *p = bxGetLogicalsRO(a);
        int64_t *v = (int64_t *)keep_push(keep, n * sizeof(int64_t));
        size_t i;
        if (!v) return -1;
        col->kind = DB_COL_LOGICAL;
        col->i64 = v;
        for (i = 0; i < n; i++) v[i] = p[i] ? 1 : 0;
        return 0;
    }
    if (bxIsCell(a)) {
        return fill_from_cell(a, n, col, name, keep, who);
    }
    if (bxIsString(a)) {
        return fill_from_string_column(a, n, nrows, col, name, keep, who);
    }
    if (bxIsChar(a)) {
        size_t rows = (size_t)bxGetM(a);
        size_t i;
        void **sp;
        if (bxGetM(a) == 0) {
            char msg[300];
            snprintf(msg, sizeof msg, "%s：字符矩阵没有行（字段 '%s'）。",
                     who, name ? name : "?");
            report_badarg(msg);
            return -1;
        }
        sp = (void **)keep_push(keep, (rows ? rows : 1) * (sizeof(void *) + sizeof(uint8_t)));
        if (!sp) return -1;
        {
            uint8_t *nul = (uint8_t *)(sp + rows);
            const char *all = bxGetCharsRO(a);
            size_t width = (size_t)bxGetN(a);
            size_t maxlen = 0;
            char *buf;
            memset(nul, 0, rows);
            col->kind = DB_COL_TEXT;
            col->obj = (const void *const *)sp;
            col->isnull = nul;
            col->n = rows;
            if (!all) {
                char msg[300];
                snprintf(msg, sizeof msg, "%s：取不到字符矩阵的内容（字段 '%s'）。", who, name ? name : "?");
                report_badarg(msg);
                return -1;
            }
            for (i = 0; i < rows; i++) {
                size_t len = width;
                while (len && all[i + (len - 1) * rows] == ' ') len--;
                if (len > maxlen) maxlen = len;
            }
            buf = (char *)keep_push(keep, maxlen + 1);
            if (!buf) return -1;
            for (i = 0; i < rows; i++) {
                size_t len = width, j;
                while (len && all[i + (len - 1) * rows] == ' ') len--;
                for (j = 0; j < len; j++) buf[j] = all[i + j * rows];
                buf[len] = '\0';
                sp[i] = keep_strdup(keep, buf);
                if (!sp[i]) return -1;
            }
        }
        return 0;
    }
    if (bxIsNumeric(a)) {
        return fill_from_numeric(a, n, col, keep);
    }
    {
        char msg[300];
        snprintf(msg, sizeof msg, "%s：列 '%s' 的类型（%s）暂不支持写入。", who, name, bxTypeCStr(a));
        report_badarg(msg);
    }
    (void)nrows;
    return -1;
}

static int fill_from_struct_elems(const bxArray *s, size_t ne, int fno, db_icolumn *col,
                                  const char *name, void **keep, const char *who)
{
    const bxArray *v0 = bxGetFieldByNumberRO(s, 0, fno);
    size_t i, off = 0;
    int kindnum = 0, kindstr = 0, kindlog = 0;
    memset(col, 0, sizeof *col);
    col->name = name;
    if (!v0) { bxErrMsgTxt("结构体字段取不到值。"); return -1; }
    if (bxIsLogical(v0)) kindlog = 1;
    else if (bxIsNumeric(v0)) kindnum = 1;
    else if (bxIsString(v0) || bxIsChar(v0)) kindstr = 1;
    else {
        char msg[300];
        snprintf(msg, sizeof msg, "%s：结构体字段 '%s' 的类型（%s）暂不支持写入。",
                 who, name, bxTypeCStr(v0));
        report_badarg(msg);
        return -1;
    }
    for (i = 0; i < ne; i++) {
        const bxArray *v = bxGetFieldByNumberRO(s, (baIndex)i, fno);
        int k = 0;
        if (!v) return -1;
        if (bxIsLogical(v)) k = 1; else if (bxIsNumeric(v)) k = 2;
        else if (bxIsString(v) || bxIsChar(v)) k = 3;
        if ((k == 1 && !kindlog) || (k == 2 && !kindnum) || (k == 3 && !kindstr)) {
            char msg[300];
            snprintf(msg, sizeof msg, "%s：结构体字段 '%s' 在不同元素上的类型不一致。", who, name);
            report_badarg(msg);
            return -1;
        }
        col->n += (size_t)bxGetNumberOfElements(v);
    }
    if (col->n == 0) return 0;
    if (kindnum) {
        int64_t *iv = NULL;
        double *dv = NULL;
        uint8_t *nul;
        int has_float = 0;
        void *p;
        for (i = 0; i < ne; i++) {
            const bxArray *v = bxGetFieldByNumberRO(s, (baIndex)i, fno);
            if (!v) return -1;
            if (bxIsDouble(v) || bxIsSingle(v)) has_float = 1;
        }
        p = keep_push(keep, col->n * (has_float ? sizeof(double) : sizeof(int64_t)) + col->n);
        if (!p) return -1;
        nul = (uint8_t *)((char *)p + col->n * (has_float ? sizeof(double) : sizeof(int64_t)));
        memset(nul, 0, col->n);
        if (has_float) { dv = (double *)p; col->kind = DB_COL_DOUBLE; col->f64 = dv; }
        else { iv = (int64_t *)p; col->kind = DB_COL_INT64; col->i64 = iv; }
        col->isnull = nul;
        for (i = 0; i < ne; i++) {
            const bxArray *v = bxGetFieldByNumberRO(s, (baIndex)i, fno);
            size_t j, m = (size_t)bxGetNumberOfElements(v);
            for (j = 0; j < m; j++, off++) {
                if (iv) {
                    if (bx_int_at(v, j, &iv[off], who, name) != 0) return -1;
                    nul[off] = 0;
                } else {
                    double d;
                    if (bx_num_at(v, j, &d) != 0) {
                        struct_type_err(who, name, "数值");
                        return -1;
                    }
                    if (isnan(d)) { nul[off] = 1; dv[off] = 0; }
                    else { nul[off] = 0; dv[off] = d; }
                }
            }
        }
        return 0;
    }
    if (kindlog) {
        int64_t *iv = (int64_t *)keep_push(keep, col->n * sizeof(int64_t) + col->n);
        uint8_t *nul;
        if (!iv) return -1;
        nul = (uint8_t *)(iv + col->n);
        memset(nul, 0, col->n);
        col->kind = DB_COL_LOGICAL; col->i64 = iv; col->isnull = nul;
        for (i = 0; i < ne; i++) {
            const bxArray *v = bxGetFieldByNumberRO(s, (baIndex)i, fno);
            size_t j, m = (size_t)bxGetNumberOfElements(v);
            const bool *pb = bxGetLogicalsRO(v);
            for (j = 0; j < m; j++, off++) iv[off] = (pb && pb[j]) ? 1 : 0;
        }
        return 0;
    }
    {
        void **sp = (void **)keep_push(keep, col->n * (sizeof(void *) + sizeof(uint8_t)));
        uint8_t *nul;
        if (!sp) return -1;
        nul = (uint8_t *)(sp + col->n);
        memset(nul, 0, col->n);
        col->kind = DB_COL_TEXT; col->obj = (const void *const *)sp; col->isnull = nul;
        for (i = 0; i < ne; i++) {
            const bxArray *v = bxGetFieldByNumberRO(s, (baIndex)i, fno);
            size_t j, m = (size_t)bxGetNumberOfElements(v);
            for (j = 0; j < m; j++, off++) {
                char buf[DB_NAME_MAX];
                if (bxIsString(v)) {
                    const char *t = bxGetString(v, (baIndex)j);
                    sp[off] = keep_strdup(keep,t ? t : "");
                } else if (!arg_cstr(v, buf, sizeof buf, who, name)) {
                    sp[off] = keep_strdup(keep,buf);
                } else sp[off] = NULL;
                if (!sp[off]) return -1;
            }
        }
        return 0;
    }
}

static bxArray *cell_slice_copy(const bxArray *e, const char *who)
{
    bxArray *cp;
    if (!e || bxIsVoidArr(e) || bxGetNumberOfElements(e) == 0)
        return bxCreateDoubleMatrix(0, 0, bxREAL);
    if (bxIsUInt8(e)) {
        size_t len = (size_t)bxGetNumberOfElements(e);
        const unsigned char *src = bxGetUInt8sRO(e);
        cp = bxCreateNumericMatrix(1, (baSize)len, bxUINT8_CLASS, bxREAL);
        if (cp && src) memcpy(bxGetUInt8sRW(cp), src, len);
        return cp;
    }
    if (bxIsChar(e) || bxIsString(e)) {
        char buf[DB_NAME_MAX];
        if (arg_cstr(e, buf, sizeof buf, who, "元胞格")) return NULL;
        cp = bxCreateStringMatrix(1, 1);
        if (!cp) return NULL;
        bxSetString(cp, 0, buf);
        return cp;
    }
    if (bxIsLogical(e)) return bxCreateLogicalScalar(bxGetLogicalsRO(e)[0] ? 1 : 0);
    if (bxIsNumeric(e)) return bxCreateDoubleScalar(bxGetScalar(e));
    bxErrMsgTxt("多列元胞里混有不支持的元素类型（只支持标量数值、逻辑值、字符串与 uint8 向量）。");
    return NULL;
}

static int build_from_table_arr(const bxArray *data, input_table *it, const char *who)
{
    size_t i;
        size_t nc = (size_t)bxGetN(data);
        it->cols = (db_icolumn *)calloc(nc ? nc : 1, sizeof(db_icolumn));
        it->names = (char *)calloc(nc ? nc : 1, DB_NAME_MAX);
        if (!it->cols || !it->names) { return -1; }
        it->nrows = (size_t)bxGetM(data);
        it->ncols = nc;
        for (i = 0; i < nc; i++) {
            const bxArray *col = bxGetTableColumnRO(data, (baIndex)i);
            const char *nm = bxGetTableColumnName(data, (baIndex)i);
            snprintf(it->names + i * DB_NAME_MAX, DB_NAME_MAX, "%s", nm ? nm : "Var");
            if (!col || fill_from_vector(col, it->nrows, &it->cols[i],
                                         it->names + i * DB_NAME_MAX, &it->keep, who) < 0) {
                return -1;
            }
        }
        return 0;
}
static int build_from_struct(const bxArray *data, input_table *it, const char *who)
{
    size_t i;
        size_t nf = (size_t)bxGetNumberOfFields(data);
        size_t ne = (size_t)bxGetNumberOfElements(data);
        it->cols = (db_icolumn *)calloc(nf ? nf : 1, sizeof(db_icolumn));
        it->names = (char *)calloc(nf ? nf : 1, DB_NAME_MAX);
        if (!it->cols || !it->names) { return -1; }
        it->ncols = nf;
        it->nrows = 0;
        for (i = 0; i < nf; i++) {
            const char *nm = bxGetFieldNameByNumber(data, (int)i);
            const bxArray *v = bxGetFieldByNumberRO(data, 0, (int)i);
            snprintf(it->names + i * DB_NAME_MAX, DB_NAME_MAX, "%s", nm ? nm : "f");
            if (!v) { return -1; }
            if (ne > 1 && fill_from_struct_elems(data, ne, (int)i, &it->cols[i],
                                                 it->names + i * DB_NAME_MAX, &it->keep, who) < 0) {
                return -1;
            }
            if (ne == 1 && fill_from_vector(v, 0, &it->cols[i], it->names + i * DB_NAME_MAX, &it->keep, who) < 0) {
                return -1;
            }
        }
        return 0;
}

static int build_input_table(const bxArray *data, input_table *it, const char *who, void **keep)
{
    size_t i;
    memset(it, 0, sizeof *it);
    it->keep = NULL;
    *keep = NULL;

    if (bxIsTableArr(data)) {
        return build_from_table_arr(data, it, who);
    }
    if (bxIsStruct(data)) {
        return build_from_struct(data, it, who);
    }
    {
        size_t nc = (size_t)bxGetN(data) ? (size_t)bxGetN(data) : 1;
        size_t nr = (size_t)bxGetM(data);
        size_t nd = (size_t)bxGetNumberOfDimensions(data);
        if (nd > 2) { bxErrMsgTxt("sqlwrite：暂不支持三维以上数组作为待写数据。"); return -1; }
        if (bxIsCell(data) && nr == 1 && nc > 1) nc = 1;
        if (bxIsChar(data) && nc > 1) nc = 1;
        it->cols = (db_icolumn *)calloc(nc ? nc : 1, sizeof(db_icolumn));
        it->names = (char *)calloc(nc ? nc : 1, DB_NAME_MAX);
        if (!it->cols || !it->names) { return -1; }
        it->ncols = nc;
        it->nrows = nr;
        it->positional_ok = 1;
        if (nc == 1) {
            snprintf(it->names, DB_NAME_MAX, "var1");
            if (fill_from_vector(data, nr, &it->cols[0], it->names, &it->keep, who) < 0) {
                return -1;
            }
            it->nrows = it->cols[0].n;
            return 0;
        }
        for (i = 0; i < nc; i++) {
            bxArray *view;
            snprintf(it->names + i * DB_NAME_MAX, DB_NAME_MAX, "var%u", (unsigned)(i + 1));
            if (bxIsString(data)) {
                size_t j;
                view = bxCreateStringMatrix((baSize)nr, 1);
                if (!view) { return -1; }
                for (j = 0; j < nr; j++) {
                    const char *t = bxGetString(data, (baIndex)(i * nr + j));
                    bxSetString(view, (baIndex)j, t ? t : "");
                }
            } else if (bxIsCell(data)) {
                size_t j;
                view = bxCreateCellMatrix((baSize)nr, 1);
                if (!view) { return -1; }
                for (j = 0; j < nr; j++) {
                    bxArray *cp = cell_slice_copy(bxGetCellRO(data, (baIndex)(i * nr + j)), who);
                    if (!cp) { bxDestroyArray(view); return -1; }
                    bxSetCell(view, (baIndex)j, cp);
                }
            } else {
                const double *src;
                size_t j;
                double *dst;
                view = bxCreateDoubleMatrix((baSize)nr, 1, bxREAL);
                if (!view) { return -1; }
                src = bxIsSingle(data) ? NULL : bxGetDoublesRO(data);
                if (!src) { bxDestroyArray(view);
                            bxErrMsgTxt("sqlwrite：按列展开只支持数值矩阵或字符串数组；"
                                        "元胞数组请写成一行一列（每列一个元胞向量）。");
                            return -1; }
                dst = bxGetDoublesRW(view);
                for (j = 0; j < nr; j++) dst[j] = src[j + i * nr];
            }
            if (fill_from_vector(view, nr, &it->cols[i], it->names + i * DB_NAME_MAX, &it->keep, who) < 0) {
                bxDestroyArray(view); return -1;
            }
            bxDestroyArray(view);
        }
        return 0;
    }
}

static void input_table_release(input_table *it)
{
    if (!it) return;
    keep_free(it->keep);
    free(it->cols);
    free(it->names);
    memset(it, 0, sizeof *it);
}


static void free_params(db_value *v, size_t n);

static db_value *build_params(const bxArray *a, size_t *np, const char *who)
{
    size_t n, i;
    db_value *v;
    *np = 0;
    if (!a) return NULL;
    n = (size_t)bxGetNumberOfElements(a);
    if (n == 0) {
        bxErrMsgTxt("参数列表不能为空。");
        return NULL;
    }
    v = (db_value *)calloc(n, sizeof(db_value));
    if (!v) { fail_oom(); return NULL; }
    if (bxIsCell(a)) {
        for (i = 0; i < n; i++) {
            const bxArray *e = bxGetCellRO(a, (baIndex)i);
            char buf[DB_NAME_MAX];
            if (!e || bxGetNumberOfElements(e) == 0) { db_value_set_null(&v[i]); continue; }
            if (bxIsNumeric(e)) {
                double d = bxGetScalar(e);
                if (bxIsInt64(e) || (d == floor(d) && fabs(d) < (double)INT64_EXACT_LIMIT)) db_value_set_int(&v[i], (int64_t)d);
                else db_value_set_double(&v[i], d);
                continue;
            }
            if (bxIsLogical(e)) { const bool *lp = bxGetLogicalsRO(e);
                db_value_set_int(&v[i], (lp && lp[0]) ? 1 : 0); continue; }
            if (bxIsUInt8(e)) { db_value_set_blob(&v[i], bxGetUInt8sRO(e), (size_t)bxGetNumberOfElements(e)); continue; }
            if (!arg_cstr(e, buf, sizeof buf, who, "参数")) db_value_set_text(&v[i], strdup(buf));
            else { free_params(v, n); return NULL; }
        }
    } else if (bxIsNumeric(a)) {
        const double *d = bxGetDoublesRO(a);
        if (!d && !bxIsInt64(a)) {
            char msg[300];
            free_params(v, n);
            snprintf(msg, sizeof msg,
                     "%s：数值参数当前只支持 double 与 int64 两类，其余数值类型请先转成 double。", who);
            report_badarg(msg);
            return NULL;
        }
        for (i = 0; i < n; i++) {
            double x = d ? d[i] : 0.0;
            if (bxIsInt64(a)) db_value_set_int(&v[i], bxGetInt64sRO(a)[i]);
            else if (x == floor(x) && fabs(x) < (double)INT64_EXACT_LIMIT) db_value_set_int(&v[i], (int64_t)x);
            else db_value_set_double(&v[i], x);
        }
    } else if (bxIsString(a) || bxIsChar(a)) {
        char buf[DB_NAME_MAX];
        if (n != 1) { free_params(v, n); bxErrMsgTxt("字符串参数只能有一个取值，多个请用元胞数组。"); return NULL; }
        if (arg_cstr(a, buf, sizeof buf, who, "参数")) { free_params(v, n); return NULL; }
        db_value_set_text(&v[0], strdup(buf));
        n = 1;
    } else {
        free_params(v, n);
        bxErrMsgTxt("参数只能是数值、字符串、逻辑值或它们的元胞数组。");
        return NULL;
    }
    *np = n;
    return v;
}

static void free_params(db_value *v, size_t n)
{
    size_t i;
    if (!v) return;
    for (i = 0; i < n; i++) if (v[i].kind == DB_COL_TEXT && v[i].text) free((void *)v[i].text);
    free(v);
}


static int apply_common_opts(int base, int nrhs, const bxArray *prhs[], db_result *r,
                             conv_opts *co, const char *who)
{
    int idx, bad = 0;
    idx = opt_idx(base, nrhs, prhs, "MaxRows");
    if (idx > 0) {
        double d = arg_num(prhs[idx], who, "MaxRows", &bad);
        if (bad) return 1;
        if (d < 0 || d != floor(d)) { bxErrMsgTxt("MaxRows 必须是非负整数。"); return 1; }
        co->max_rows = (size_t)d;
    }
    idx = opt_idx(base, nrhs, prhs, "ExcludeDuplicates");
    if (idx > 0) {
        int on = arg_logical(prhs[idx], who, "ExcludeDuplicates", &bad);
        if (bad) return 1;
        if (on) { size_t rem = 0; db_result_dedup(r, &rem); }
    }
    idx = opt_idx(base, nrhs, prhs, "VariableNamingRule");
    if (idx > 0) {
        char v[40];
        if (arg_cstr(prhs[idx], v, sizeof v, who, "VariableNamingRule")) return 1;
        if (opt_value_is(v, "preserve")) { }
        else if (opt_value_is(v, "modify")) db_result_apply_naming(r, DB_NAME_MODIFY);
        else if (opt_value_is(v, "filter")) db_result_apply_naming(r, DB_NAME_FILTER);
        else { bxErrMsgTxt("VariableNamingRule 只能是 'preserve'、'modify'、'filter'。"); return 1; }
    }
    idx = opt_idx(base, nrhs, prhs, "SelectedVariableNames");
    if (idx > 0) {
        size_t cnt = 0;
        char **sel = arg_strlist(prhs[idx], &cnt, who, "SelectedVariableNames");
        db_status st;
        if (!sel) return 1;
        st = db_result_select_columns(r, (const char *const *)sel, cnt);
        free_strlist(sel, cnt);
        if (st != DB_OK) {
            bxErrMsgTxt("SelectedVariableNames 里有列不在查询结果中，请核对列名。");
            return 1;
        }
    }
    idx = opt_idx(base, nrhs, prhs, "VariableTypes");
    if (idx > 0) {
        size_t cnt = 0, i;
        char **ts = arg_strlist(prhs[idx], &cnt, who, "VariableTypes");
        if (!ts) return 1;
        if (cnt != r->ncols) {
            free_strlist(ts, cnt);
            { char msg[300]; snprintf(msg, sizeof msg,
                  "VariableTypes 给了 %u 个类型，但结果有 %u 列，数量必须一致。",
                  (unsigned)cnt, (unsigned)r->ncols); report_badarg(msg); }
            return 1;
        }
        for (i = 0; i < cnt; i++) {
            db_kind k;
            if (db_kind_from_name(ts[i], &k) != 0) {
                char msg[640];
                char avail[256];
                db_kind_alias_list(avail, sizeof avail, 0);
                snprintf(msg, sizeof msg,
                         "不支持的类型名 '%s'。可用（不区分大小写，以 | 分隔）：%s。", ts[i], avail);
                free_strlist(ts, cnt); report_badarg(msg); return 1;
            }
            if (k == DB_COL_DATETIME) {
                free_strlist(ts, cnt);
                bxErrMsgTxt("VariableTypes 不支持 datetime/date/timestamp（引擎层不做日期解析）；"
                            "请改用 'ConvertDatetime', true 让接口层用内核日期类型落地。");
                return 1;
            }
            if (db_result_set_kind(r, i, k) != DB_OK) {
                char msg[300];
                snprintf(msg, sizeof msg, "第 %u 列无法转换为 %s（存在越界或不可解析的值）。",
                         (unsigned)(i + 1), ts[i]);
                free_strlist(ts, cnt); report_badarg(msg); return 1;
            }
        }
        free_strlist(ts, cnt);
    }
    idx = opt_idx(base, nrhs, prhs, "FillValues");
    if (idx > 0) {
        size_t cnt = 0, i;
        const bxArray *fa = prhs[idx];
        if (bxIsCell(fa)) {
            cnt = (size_t)bxGetNumberOfElements(fa);
            if (cnt != r->ncols) { bxErrMsgTxt("FillValues 的元素个数必须与列数一致（或给标量统一填充）。"); return 1; }
            for (i = 0; i < cnt; i++) {
                db_value v;
                const bxArray *e = bxGetCellRO(fa, (baIndex)i);
                char buf[DB_NAME_MAX];
                db_value_set_null(&v);
                if (!e || bxGetNumberOfElements(e) == 0) continue;
                if (bxIsNumeric(e)) { double d = bxGetScalar(e);
                    if (bxIsInt64(e) || (d == floor(d) && fabs(d) < (double)INT64_EXACT_LIMIT)) db_value_set_int(&v, (int64_t)d);
                    else db_value_set_double(&v, d); }
                else if (bxIsLogical(e)) db_value_set_int(&v, bxGetLogicalsRO(e)[0] ? 1 : 0);
                else if (!arg_cstr(e, buf, sizeof buf, who, "FillValues")) db_value_set_text(&v, buf);
                else return 1;
                if (db_result_fill_nulls(r, i, &v) != DB_OK) { bxErrMsgTxt("FillValues 与列类型不兼容。"); return 1; }
            }
        } else {
            db_value v;
            char buf[DB_NAME_MAX];
            db_value_set_null(&v);
            if (bxIsNumeric(fa)) { double d = bxGetScalar(fa);
                if (d == floor(d) && fabs(d) < (double)INT64_EXACT_LIMIT) db_value_set_int(&v, (int64_t)d);
                else db_value_set_double(&v, d); }
            else if (bxIsLogical(fa)) db_value_set_int(&v, bxGetLogicalsRO(fa)[0] ? 1 : 0);
            else if (arg_cstr(fa, buf, sizeof buf, who, "FillValues")) return 1;
            else db_value_set_text(&v, buf);
            {   size_t k;
                for (k = 0; k < r->ncols; k++) {
                    if (db_result_fill_nulls(r, k, &v) != DB_OK) {
                        bxErrMsgTxt("FillValues 与列类型不兼容。");
                        return 1;
                    }
                }
            }
        }
    }
    idx = opt_idx(base, nrhs, prhs, "NullText");
    if (idx > 0) {
        char *nt = co->null_buf;
        if (arg_cstr(prhs[idx], nt, sizeof co->null_buf, who, "NullText")) return 1;
        co->null_text = nt;
    }
    idx = opt_idx(base, nrhs, prhs, "NullMask");
    if (idx > 0) { co->null_mask = arg_logical(prhs[idx], who, "NullMask", &bad); if (bad) return 1; }
    idx = opt_idx(base, nrhs, prhs, "ConvertDatetime");
    if (idx > 0) { co->convert_datetime = arg_logical(prhs[idx], who, "ConvertDatetime", &bad); if (bad) return 1; }
    return 0;
}


#define BASE_NV

static const char *const OPT_SQLITE[] = {
    "BusyTimeout", "Timeout", "JournalMode", "ForeignKeys", "Synchronous",
    "CacheSize", "CaseSensitiveLike", "StmtCache"
};
void f_sqlite(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    char file[DB_NAME_MAX * 2], mode[128], err[DB_ERRMSG_MAX];
    db_status st;
    db_conn *c;
    ConnBox *box;
    int i;

    if (nlhs > 1) { bxErrMsgTxt("sqlite：输出参数过多，只能返回一个连接对象。"); return; }
    if (nrhs < 1) { bxErrMsgTxt("sqlite：至少要给出数据库文件路径，例如 sqlite('test.db','create')。"); return; }
    if (arg_cstr(prhs[0], file, sizeof file, "sqlite", "dbfile")) return;
    if (nrhs >= 2) {
        if (arg_cstr(prhs[1], mode, sizeof mode, "sqlite", "mode")) return;
        if (strlen(mode) > 100) {
            bxErrMsgTxt("sqlite：mode 过长（合法取值如 'readonly'、'readwrite'、'create'、'new'、'memory'）。");
            return;
        }
    }
    else snprintf(mode, sizeof mode, "readwrite");
    if (check_name_value(2, nrhs, prhs, "sqlite", OPT_SQLITE, sizeof OPT_SQLITE / sizeof *OPT_SQLITE)) return;

    c = db_open(file, mode, &st, err, sizeof err);
    if (!c) {
        char msg[DB_NAME_MAX * 2 + DB_ERRMSG_MAX + 128];
        snprintf(msg, sizeof msg, "sqlite：打开 '%s' 失败（%s）。%s", file, db_status_str(st), err);
        report_badarg(msg);
        return;
    }
    for (i = 2; i < nrhs; i += 2) {
        char nm[DB_KEY_MAX], nl[DB_KEY_MAX];
        if (bxAsCStr(prhs[i], nm, sizeof nm) != 0) continue;
        str_lower_pub(nm, nl, sizeof nl);
        {
            char e2[DB_ERRMSG_MAX];
            char buf[64];
            db_value v;
            db_value_set_null(&v);
            if (bxIsNumeric(prhs[i + 1])) {
                double d;
                if (bxGetNumberOfElements(prhs[i + 1]) != 1) {
                    char msg[300];
                    snprintf(msg, sizeof msg,
                             "sqlite：配置 '%s' 的值必须是标量，收到 %u 个元素。",
                             nm, (unsigned)bxGetNumberOfElements(prhs[i + 1]));
                    db_close(c); if (db_conn_release(c)) db_conn_free(c);
                    report_badarg(msg);
                    return;
                }
                d = bxGetScalar(prhs[i + 1]);
                if (d == floor(d) && fabs(d) < (double)INT64_EXACT_LIMIT) db_value_set_int(&v, (int64_t)d);
                else db_value_set_double(&v, d); }
            else if (bxIsLogical(prhs[i + 1])) db_value_set_int(&v, bxGetLogicalsRO(prhs[i + 1])[0] ? 1 : 0);
            else { if (!arg_cstr(prhs[i + 1], buf, sizeof buf, "sqlite", nm)) db_value_set_text(&v, buf); }
            if (db_set_option(c, nm, &v, e2, sizeof e2) != DB_OK) {
                char msg[DB_KEY_MAX + DB_ERRMSG_MAX + 128];
                snprintf(msg, sizeof msg, "sqlite：配置 '%s' 失败。%s", nm, e2);
                db_close(c); if (db_conn_release(c)) db_conn_free(c);
                report_badarg(msg);
                return;
            }
        }
    }
    box = (ConnBox *)malloc(sizeof(ConnBox));
    if (!box) { db_close(c); if (db_conn_release(c)) db_conn_free(c); fail_oom(); return; }
    box->db = c;
    if (nlhs >= 1) {
        plhs[0] = bxCreateCStruct(g_conn_sid, box);
        if (!plhs[0]) {
            db_close(c); if (db_conn_release(c)) db_conn_free(c); free(box);
                {
                    char msg[300];
                    snprintf(msg, sizeof msg,
                             "sqlite：内核未能创建连接对象（%s），数据库句柄已回收。", CONN_CLASS);
                    report_badarg(msg);
                }
            return;
        }
    } else {
        db_close(c); if (db_conn_release(c)) db_conn_free(c); free(box);
    }
}

void f_close(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    db_status st;
    UNUSED(nlhs); UNUSED(plhs);
    if (nrhs != 1) { badarg_at(b, "close：只需要一个参数 close(conn)。"); return; }
    b = need_conn(prhs[0], "close");
    if (!b) return;
    st = db_close(b->db);
    if (st == DB_E_CLOSED) badarg_at(b, "close：该连接已经关闭，不能重复关闭。");
}

void f_isopen(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    UNUSED(nlhs);
    if (nrhs != 1) { badarg_at(b, "isopen：只需要一个参数 isopen(conn)。"); return; }
    b = need_conn(prhs[0], "isopen");
    if (!b) return;
    if (nlhs >= 1) plhs[0] = bxCreateLogicalScalar(db_isopen(b->db) ? true : false);
}


static const char *const OPT_FETCH[] = {
    "Parameters", "MaxRows", "SelectedVariableNames", "VariableTypes", "FillValues",
    "ExcludeDuplicates", "VariableNamingRule", "NullText", "NullMask", "ConvertDatetime",
    "Transaction"
};
static int emit_result_outputs(int nlhs, bxArray *plhs[], db_result *r,
                               const conv_opts *co)
{
    int trunc = r->truncated;
    size_t rows = r->nrows;
    if (nlhs >= 1) {
        plhs[0] = result_to_table(r, co);
        if (!plhs[0]) { fail_oom(); return -1; }
    }
    if (nlhs >= 2) {
        const char *fn[3];
        bxArray *s;
        fn[0] = "Rows"; fn[1] = "Truncated"; fn[2] = "IsEmpty";
        s = make_struct(3, fn);
        if (s) {
            bxSetField(s, 0, "Rows", bxCreateDoubleScalar((double)rows));
            bxSetField(s, 0, "Truncated", bxCreateLogicalScalar(trunc ? true : false));
            bxSetField(s, 0, "IsEmpty", bxCreateLogicalScalar(rows == 0 ? true : false));
            plhs[1] = s;
        } else {
            bxErrMsgTxt("fetch：内存不足，info 结构体构造失败（第二输出不会静默缺席）。");
            return 1;
        }
    }
    return 0;
}

void f_fetch(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    char sql[8192];
    db_result r;
    conv_opts co;
    db_value *params = NULL;
    size_t np = 0;
    db_status st;
    int idx, bad = 0;
    int opened_txn = 0;
    char txn_mode[24];

    if (nlhs > 2) { badarg_at(b, "fetch：输出参数过多（最多 [t, info] 两个）。"); return; }
    if (nrhs < 2) { badarg_at(b, "fetch：用法为 results = fetch(conn, sqlquery)。"); return; }
    b = need_conn(prhs[0], "fetch");
    if (!b) return;
    if ((size_t)bxGetNumberOfElements(prhs[1]) >= sizeof sql) {
        badarg_at(b, "fetch：SQL 文本超过 8191 字符的缓冲上限。"
                     "请缩短语句，或把大字面量换成参数绑定（Parameters）。");
        return;
    }
    if (arg_cstr(prhs[1], sql, sizeof sql, "fetch", "sqlquery")) return;
    if (check_name_value(2, nrhs, prhs, "fetch", OPT_FETCH, sizeof OPT_FETCH / sizeof *OPT_FETCH)) return;

    memset(&co, 0, sizeof co);
    co.null_text = "";
    idx = opt_idx(2, nrhs, prhs, "Parameters");
    if (idx > 0) { params = build_params(prhs[idx], &np, "fetch"); if (!params) return; }

    idx = opt_idx(2, nrhs, prhs, "MaxRows");
    if (idx > 0) {
        double d = arg_num(prhs[idx], "fetch", "MaxRows", &bad);
        if (bad) { free_params(params, np); return; }
        if (d < 0 || d != floor(d)) { free_params(params, np); badarg_at(b, "MaxRows 必须是非负整数。"); return; }
        co.max_rows = (size_t)d;
    }
    idx = opt_idx(2, nrhs, prhs, "NullText");
    if (idx > 0) {
        char *nt = co.null_buf;
        if (!arg_cstr(prhs[idx], nt, sizeof co.null_buf, "fetch", "NullText")) co.null_text = nt;
        else { free_params(params, np); return; }
    }
    idx = opt_idx(2, nrhs, prhs, "NullMask");
    if (idx > 0) { co.null_mask = arg_logical(prhs[idx], "fetch", "NullMask", &bad); if (bad) { free_params(params, np); return; } }
    idx = opt_idx(2, nrhs, prhs, "ConvertDatetime");
    if (idx > 0) { co.convert_datetime = arg_logical(prhs[idx], "fetch", "ConvertDatetime", &bad); if (bad) { free_params(params, np); return; } }
    idx = opt_idx(2, nrhs, prhs, "Transaction");
    if (idx > 0) {
        char t[20], tlow[20];
        if (arg_cstr(prhs[idx], t, sizeof t, "fetch", "Transaction")) { free_params(params, np); return; }
        str_lower_pub(t, tlow, sizeof tlow);
        if (!strcmp(tlow, "deferred") || !strcmp(tlow, "immediate")) {
            if (db_begin(b->db, tlow) != DB_OK) {
                char emsg[DB_ERRMSG_MAX + 40];
                free_params(params, np);
                snprintf(emsg, sizeof emsg, "fetch：开启事务失败（Transaction='%s'）。%s",
                         t, db_last_error(b->db));
                badarg_at(b, emsg);
                return;
            }
            opened_txn = 1;
            snprintf(txn_mode, sizeof txn_mode, "%s", tlow);
        } else if (strcmp(tlow, "none")) {
            free_params(params, np);
            badarg_at(b, "fetch：Transaction 只能是 'none'、'deferred'、'immediate'。");
            return;
        }
    }

    memset(&r, 0, sizeof r);
    st = db_query(b->db, sql, params, np, co.max_rows, &r);
    free_params(params, np);
    if (opened_txn) {
        db_status tst = (st == DB_OK) ? db_commit(b->db) : db_rollback(b->db);
        if (tst != DB_OK) {
            if (st == DB_OK) {
                char emsg[DB_ERRMSG_MAX + 64];
                snprintf(emsg, sizeof emsg,
                         "fetch：查询成功但 Transaction='%s' 的收尾提交失败，连接仍在事务里，"
                         "请立刻 commit 或 rollback。%s", txn_mode, db_last_error(b->db));
                db_note_error(b->db, tst, emsg);
                db_result_clear(&r);
                bxErrMsgTxt(emsg);
                return;
            }
            db_note_error(b->db, tst,
                          "fetch：查询已失败，随后的事务回滚也没成功；连接状态请以 "
                          "isopen/lasterror 为准。");
        }
    }
    if (st != DB_OK) {
        char msg[DB_ERRMSG_MAX + 40];
        snprintf(msg, sizeof msg, "fetch：%s", r.errmsg[0] ? r.errmsg : db_status_str(st));
        db_note_error(b->db, st, msg);
        db_result_clear(&r);
        bxErrMsgTxt(msg);
        return;
    }
    if (apply_common_opts(2, nrhs, prhs, &r, &co, "fetch") != 0) { db_result_clear(&r); return; }
    db_result_unique_names(&r);
    if (emit_result_outputs(nlhs, plhs, &r, &co) != 0) {
        db_result_clear(&r);
        return;
    }
    db_result_clear(&r);
}

static const char *const OPT_EXEC[] = { "Parameters" };
void f_execute(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b;
    char sql[8192];
    db_result r;
    db_value *params = NULL;
    size_t np = 0;
    db_status st;
    int64_t changed = 0, rowid = 0;
    int idx;

    if (nlhs > 2) { bxErrMsgTxt("execute：输出参数过多。"); return; }
    if (nrhs < 2) { bxErrMsgTxt("execute：用法为 execute(conn, sqlquery)。"); return; }
    b = need_conn(prhs[0], "execute");
    if (!b) return;
    if ((size_t)bxGetNumberOfElements(prhs[1]) >= sizeof sql) {
        badarg_at(b, "execute：SQL 文本超过 8191 字符的缓冲上限。"
                     "请缩短语句，或把大字面量换成参数绑定（Parameters）。");
        return;
    }
    if (arg_cstr(prhs[1], sql, sizeof sql, "execute", "sqlquery")) return;
    if (check_name_value(2, nrhs, prhs, "execute", OPT_EXEC, sizeof OPT_EXEC / sizeof *OPT_EXEC)) return;

    idx = opt_idx(2, nrhs, prhs, "Parameters");
    if (idx > 0) { params = build_params(prhs[idx], &np, "execute"); if (!params) return; }

    memset(&r, 0, sizeof r);
    st = db_execute(b->db, sql, params, np, &changed, &rowid, &r);
    free_params(params, np);
    if (st != DB_OK) {
        char msg[DB_ERRMSG_MAX + 40];
        snprintf(msg, sizeof msg, "execute：%s", r.errmsg[0] ? r.errmsg : db_status_str(st));
        db_note_error(b->db, st, msg);
        db_result_clear(&r);
        bxErrMsgTxt(msg);
        return;
    }
    {
        int nstmt = r.nstmt;
        int64_t rows = r.rows_changed;
        db_result_clear(&r);
        if (nlhs >= 1) plhs[0] = bxCreateLogicalScalar(true);
        if (nlhs >= 2) {
            const char *fn[3];
            bxArray *s;
            fn[0] = "RowsChanged"; fn[1] = "LastRowId"; fn[2] = "Statements";
            s = make_struct(3, fn);
            if (s) {
                bxSetField(s, 0, "RowsChanged", bxCreateDoubleScalar((double)rows));
                bxSetField(s, 0, "LastRowId", bxCreateDoubleScalar((double)rowid));
                bxSetField(s, 0, "Statements", bxCreateDoubleScalar((double)nstmt));
                plhs[1] = s;
            } else {
                bxErrMsgTxt("execute：内存不足，info 结构体构造失败（第二输出不会静默缺席）。");
            }
        }
    }
}

static int sqlread_via_import_options(const ConnBox *b, const char *table,
                                      const bxArray *optsarr, conv_opts *co,
                                      db_result *r, db_status *out_st)
{
    size_t i;
    int bad = 0;
    const char *opts_err = NULL;
        db_options o;
        const bxArray *v;
        char *fpool = NULL;
        memset(&o, 0, sizeof o);
        {
            char qq[DB_NAME_MAX * 2 + 8];
            if (db_quote_ident(qq, sizeof qq, table) < 0) {
                bxErrMsgTxt("sqlread：表名过长，无法安全加引号。");
                return -1;
            }
            snprintf(o.stmt, sizeof o.stmt, "SELECT * FROM %s", qq);
        }
        snprintf(o.target, sizeof o.target, "%s", table);
        v = bxGetFieldRO(optsarr, 0, "SelectedVariableNames");
        if (v) { o.selected = arg_strlist(v, &o.nsel, "sqlread", "SelectedVariableNames"); }
        v = bxGetFieldRO(optsarr, 0, "VariableTypes");
        if (v) { o.want_types = arg_strlist(v, &o.ncol, "sqlread", "VariableTypes"); }
        v = bxGetFieldRO(optsarr, 0, "ExcludeDuplicates");
        if (v) o.exclude_duplicates = arg_logical(v, "sqlread", "ExcludeDuplicates", &bad);
        v = bxGetFieldRO(optsarr, 0, "MaxRows");
        if (v && bxIsNumeric(v)) {
            double mr = bxGetScalar(v);
            if (mr < 0 || mr != floor(mr)) opts_err = "sqlread：Options.MaxRows 必须是非负整数。";
            else o.max_rows = (size_t)mr;
        } else if (v) {
            opts_err = "sqlread：Options.MaxRows 必须是数值标量（给了非数值，按错误处理而不是忽略）。";
        }
        v = bxGetFieldRO(optsarr, 0, "VariableNamingRule");
        if (v) {
            char nm[32];
            if (!arg_cstr(v, nm, sizeof nm, "sqlread", "VariableNamingRule")) {
                if (opt_value_is(nm, "preserve")) o.naming_rule = DB_NAME_PRESERVE;
                else if (opt_value_is(nm, "modify")) o.naming_rule = DB_NAME_MODIFY;
                else if (opt_value_is(nm, "filter")) o.naming_rule = DB_NAME_FILTER;
                else opts_err = "sqlread：Options.VariableNamingRule 只能是 'preserve'、'modify'、'filter'。";
            }
        }
        v = bxGetFieldRO(optsarr, 0, "ConvertDatetime");
        if (v) o.convert_datetime = arg_logical(v, "sqlread", "ConvertDatetime", &bad);
        co->convert_datetime = o.convert_datetime;
        v = bxGetFieldRO(optsarr, 0, "FillValues");
        if (v && !bad && bxGetNumberOfElements(v) > 0) {
            size_t fv, nf = bxGetNumberOfElements(v);
            if (!bxIsCell(v)) {
                bxErrMsgTxt("sqlread：Options.FillValues 需为元胞数组（每列一个填充值）。");
            } else if (o.want_types && nf != o.ncol) {
                opts_err = "sqlread：Options 里 VariableTypes 与 FillValues 的个数不一致（两者都按源列逐格对齐）。";
            } else {
                if (!o.want_types) o.ncol = nf;
                o.fills = (db_value *)calloc(o.ncol, sizeof(db_value));
                fpool = (char *)calloc(o.ncol, DB_NAME_MAX);
                if (!o.fills || !fpool) bxErrMsgTxt("sqlread：内存不足（FillValues）。");
                else for (fv = 0; fv < o.ncol; fv++) {
                    const bxArray *e = bxGetCellRO(v, (baIndex)(fv < nf ? fv : 0));
                    db_value *one = &o.fills[fv];
                    db_value_set_null(one);
                    if (!e || bxGetNumberOfElements(e) == 0) continue;
                    if (bxIsNumeric(e)) {
                        double d = bxGetScalar(e);
                        if (d == floor(d) && fabs(d) < (double)INT64_EXACT_LIMIT) db_value_set_int(one, (int64_t)d);
                        else db_value_set_double(one, d);
                    } else if (bxIsLogical(e)) db_value_set_int(one, bxGetLogicalsRO(e)[0] ? 1 : 0);
                    else if (!arg_cstr(e, fpool + fv * DB_NAME_MAX, DB_NAME_MAX, "sqlread", "FillValues"))
                        db_value_set_text(one, fpool + fv * DB_NAME_MAX);
                }
            }
        }
        if (co->max_rows) o.max_rows = co->max_rows;
        if (opts_err) {
            for (i = 0; i < o.nsel; i++) free(o.selected[i]);
            free(o.selected);
            if (o.want_types) for (i = 0; i < o.ncol; i++) free(o.want_types[i]);
            free(o.want_types);
            db_options_clear(&o);
            free(fpool); fpool = NULL;
            bxErrMsgTxt(opts_err);
            return -1;
        }
        *out_st = db_read_with_options(b->db, &o, r);
        for (i = 0; i < o.nsel; i++) free(o.selected[i]);
        free(o.selected);
        if (o.want_types) for (i = 0; i < o.ncol; i++) free(o.want_types[i]);
        free(o.want_types);
        db_options_clear(&o);
        free(fpool); fpool = NULL;
    return 0;
}

static const char *const OPT_READ[] = {
    "Columns", "Parameters", "MaxRows", "Options", "VariableTypes", "FillValues",
    "ExcludeDuplicates", "VariableNamingRule", "NullText", "NullMask", "ConvertDatetime",
    "SelectedVariableNames"
};
void f_sqlread(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    char table[DB_NAME_MAX];
    db_result r;
    conv_opts co;
    db_status st;
    char **cols = NULL;
    size_t ncols = 0;
    db_value *params = NULL;
    size_t np = 0;
    int idx, bad = 0;
    bxArray *optsarr = NULL;

    if (nlhs > 2) { badarg_at(b, "sqlread：输出参数过多（最多 [t, info] 两个）。"); return; }
    if (nrhs < 2) { badarg_at(b, "sqlread：用法为 data = sqlread(conn, tablename)。"); return; }
    b = need_conn(prhs[0], "sqlread");
    if (!b) return;
    if (arg_cstr(prhs[1], table, sizeof table, "sqlread", "tablename")) return;
    if (check_name_value(2, nrhs, prhs, "sqlread", OPT_READ, sizeof OPT_READ / sizeof *OPT_READ)) return;

    memset(&co, 0, sizeof co);
    co.null_text = "";
    idx = opt_idx(2, nrhs, prhs, "Columns");
    if (idx > 0) { cols = arg_strlist(prhs[idx], &ncols, "sqlread", "Columns"); if (!cols) return; }
    idx = opt_idx(2, nrhs, prhs, "Parameters");
    if (idx > 0) { params = build_params(prhs[idx], &np, "sqlread"); if (!params) { free_strlist(cols, ncols); return; } }
    idx = opt_idx(2, nrhs, prhs, "MaxRows");
    if (idx > 0) {
        double d = arg_num(prhs[idx], "sqlread", "MaxRows", &bad);
        if (bad) { free_strlist(cols, ncols); free_params(params, np); return; }
        if (d < 0 || d != floor(d)) {
            free_strlist(cols, ncols); free_params(params, np);
            badarg_at(b, "sqlread：MaxRows 必须是非负整数。"); return;
        }
        co.max_rows = (size_t)d;
    }
    idx = opt_idx(2, nrhs, prhs, "Options");
    if (idx > 0) {
        if (!bxIsStruct(prhs[idx])) {
            badarg_at(b, "sqlread：Options 必须是 databaseImportOptions() 返回的结构体。");
            free_strlist(cols, ncols); free_params(params, np); return;
        }
        optsarr = (bxArray *)prhs[idx];
    }
    if (optsarr && cols) {
        free_strlist(cols, ncols); free_params(params, np);
        badarg_at(b, "sqlread：Columns 与 Options 不能同时给。请只用其一——"
                    "走 Options 时把列清单写进 opts.SelectedVariableNames。");
        return;
    }

    memset(&r, 0, sizeof r);
    if (optsarr) {
        if (sqlread_via_import_options(b, table, optsarr, &co, &r, &st) != 0) {
            free_strlist(cols, ncols); free_params(params, np);
            return;
        }
    } else {
        st = db_read_table(b->db, table, (const char *const *)cols, ncols, params, np, co.max_rows, &r);
    }
    free_strlist(cols, ncols);
    free_params(params, np);
    if (st != DB_OK) {
        char msg[DB_ERRMSG_MAX + 40];
        snprintf(msg, sizeof msg, "sqlread：%s", r.errmsg[0] ? r.errmsg : db_status_str(st));
        db_note_error(b->db, st, msg);
        db_result_clear(&r);
        bxErrMsgTxt(msg);
        return;
    }
    if (apply_common_opts(2, nrhs, prhs, &r, &co, "sqlread") != 0) { db_result_clear(&r); return; }
    db_result_unique_names(&r);
    if (emit_result_outputs(nlhs, plhs, &r, &co) != 0) {
        db_result_clear(&r);
        return;
    }
    db_result_clear(&r);
}

static const char *const OPT_WRITE[] = { "IfExists", "Truncate" };
void f_sqlwrite(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    char table[DB_NAME_MAX];
    input_table it;
    void *keep = NULL;
    db_result r;
    db_status st;
    int64_t written = 0;
    db_if_exists ife = DB_IF_APPEND;
    int truncate = 0, idx, bad = 0;

    UNUSED(nlhs);
    if (nrhs < 3) { badarg_at(b, "sqlwrite：用法为 sqlwrite(conn, tablename, data)。"); return; }
    b = need_conn(prhs[0], "sqlwrite");
    if (!b) return;
    if (arg_cstr(prhs[1], table, sizeof table, "sqlwrite", "tablename")) return;
    if (check_name_value(3, nrhs, prhs, "sqlwrite", OPT_WRITE, sizeof OPT_WRITE / sizeof *OPT_WRITE)) return;
    if (bxIsEmpty(prhs[2])) { badarg_at(b, "sqlwrite：待写入数据不能为空。"); return; }
    if (build_input_table(prhs[2], &it, "sqlwrite", &keep) < 0) {
        char msg[400];
        snprintf(msg, sizeof msg,
                 "sqlwrite：无法解析待写入数据（实际类型 %s，%dx%d）。支持 table、struct、"
                 "数值矩阵、字符矩阵、字符串数组与元胞列向量。",
                 bxTypeCStr(prhs[2]), (int)bxGetM(prhs[2]), (int)bxGetN(prhs[2]));
        input_table_release(&it);
        badarg_at(b, msg);
        return;
    }
    idx = opt_idx(3, nrhs, prhs, "IfExists");
    if (idx > 0) {
        char v[24];
        if (arg_cstr(prhs[idx], v, sizeof v, "sqlwrite", "IfExists")) { input_table_release(&it); return; }
        if (opt_value_is(v, "append")) ife = DB_IF_APPEND;
        else if (opt_value_is(v, "replace")) ife = DB_IF_REPLACE;
        else if (opt_value_is(v, "error")) ife = DB_IF_ERROR;
        else if (opt_value_is(v, "update")) ife = DB_IF_UPDATE;
        else { input_table_release(&it);
               badarg_at(b, "sqlwrite：IfExists 只能是 'append'、'replace'、'error'、'update'。"); return; }
    }
    idx = opt_idx(3, nrhs, prhs, "Truncate");
    if (idx > 0) { truncate = arg_logical(prhs[idx], "sqlwrite", "Truncate", &bad); if (bad) { input_table_release(&it); return; } }

    memset(&r, 0, sizeof r);
    st = db_write_table(b->db, table, &(db_table){ it.cols, it.ncols, it.nrows, it.positional_ok }, ife, truncate, &written, &r);
    input_table_release(&it);
    if (st != DB_OK) {
        char msg[DB_ERRMSG_MAX + 40];
        snprintf(msg, sizeof msg, "sqlwrite：%s", r.errmsg[0] ? r.errmsg : db_status_str(st));
        db_note_error(b->db, st, msg);
        db_result_clear(&r);
        bxErrMsgTxt(msg);
        return;
    }
    db_result_clear(&r);
    if (nlhs >= 1) plhs[0] = bxCreateDoubleScalar((double)written);
}

void f_commit(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    db_status st;
    UNUSED(nlhs);
    if (nrhs != 1) { badarg_at(b, "commit：用法为 commit(conn)。"); return; }
    b = need_conn(prhs[0], "commit");
    if (!b) return;
    st = db_commit(b->db);
    if (st != DB_OK) {
        char msg[600];
        snprintf(msg, sizeof msg, "commit：%s", db_last_error(b->db));
        db_note_error(b->db, st, msg);
        bxErrMsgTxt(msg);
        return;
    }
    if (nlhs >= 1) plhs[0] = bxCreateLogicalScalar(true);
}

void f_rollback(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    db_status st;
    UNUSED(nlhs);
    if (nrhs != 1) { badarg_at(b, "rollback：用法为 rollback(conn)。"); return; }
    b = need_conn(prhs[0], "rollback");
    if (!b) return;
    st = db_rollback(b->db);
    if (st != DB_OK) {
        char msg[600];
        snprintf(msg, sizeof msg, "rollback：%s", db_last_error(b->db));
        db_note_error(b->db, st, msg);
        bxErrMsgTxt(msg);
        return;
    }
    if (nlhs >= 1) plhs[0] = bxCreateLogicalScalar(true);
}

static int txn_call(const char *who, int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[],
                    db_status (*fn)(db_conn *))
{
    const ConnBox *b = NULL;
    db_status st;
    if (nrhs != 1) {
        char msg[128];
        snprintf(msg, sizeof msg, "%s：用法为 %s(conn)。", who, who);
        badarg_at(b, msg);
        return -1;
    }
    b = need_conn(prhs[0], who);
    if (!b) return -1;
    st = fn(b->db);
    if (st != DB_OK) {
        char msg[600];
        snprintf(msg, sizeof msg, "%s：%s", who, db_last_error(b->db));
        db_note_error(b->db, st, msg);
        bxErrMsgTxt(msg);
        return -1;
    }
    if (nlhs >= 1) plhs[0] = bxCreateLogicalScalar(true);
    return 0;
}

static db_status begin_immediate(db_conn *c) { return db_begin(c, NULL); }

void f_begin(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    UNUSED(nlhs);
    (void)txn_call("begin", nlhs, plhs, nrhs, prhs, begin_immediate);
}

void f_savepoint(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    UNUSED(nlhs);
    (void)txn_call("savepoint", nlhs, plhs, nrhs, prhs, begin_immediate);
}

void f_release(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    UNUSED(nlhs);
    (void)txn_call("release", nlhs, plhs, nrhs, prhs, db_commit);
}

void f_import_opts(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    char src[DB_SOURCE_MAX];
    db_options o;
    db_status st;
    const char *fn[11];
    bxArray *s;
    size_t i;
    bxArray *vn, *vt, *sv;

    if (nlhs > 1) { badarg_at(b, "databaseImportOptions：输出参数过多。"); return; }
    if (nrhs != 2) { badarg_at(b, "databaseImportOptions：用法为 opts = databaseImportOptions(conn, source)。"); return; }
    b = need_conn(prhs[0], "databaseImportOptions");
    if (!b) return;
    if (arg_cstr(prhs[1], src, sizeof src, "databaseImportOptions", "source")) return;

    memset(&o, 0, sizeof o);
    st = db_options_probe(b->db, src, &o);
    if (st != DB_OK) {
        char msg[DB_ERRMSG_MAX + 60];
        snprintf(msg, sizeof msg, "databaseImportOptions：%s", db_last_error(b->db));
        db_options_clear(&o);
        badarg_at(b, msg);
        return;
    }
    fn[0] = "DataSource"; fn[1] = "SQLStatement"; fn[2] = "TargetTable";
    fn[3] = "VariableNames"; fn[4] = "VariableTypes"; fn[5] = "SelectedVariableNames";
    fn[6] = "ExcludeDuplicates"; fn[7] = "VariableNamingRule"; fn[8] = "MaxRows";
    fn[9] = "FillValues"; fn[10] = "ConvertDatetime";
    s = make_struct(11, fn);
    if (!s) { db_options_clear(&o); fail_oom(); return; }
    bxSetField(s, 0, "DataSource", bxCreateStringScalar(o.source));
    bxSetField(s, 0, "SQLStatement", bxCreateStringScalar(o.stmt));
    bxSetField(s, 0, "TargetTable", bxCreateStringScalar(o.target));
    {
        const char **tmp = (const char **)calloc(o.ncol ? o.ncol : 1, sizeof(char *));
        if (tmp) {
            for (i = 0; i < o.ncol; i++) tmp[i] = o.var_names[i];
            vn = bxCreateStringMatrixFromStrings((baSize)o.ncol, 1, tmp);
            for (i = 0; i < o.ncol; i++) tmp[i] = o.var_types[i];
            vt = bxCreateStringMatrixFromStrings((baSize)o.ncol, 1, tmp);
            sv = bxCreateCellMatrix((baSize)o.ncol, 1);
            if (sv) for (i = 0; i < o.ncol; i++) bxSetCell(sv, (baIndex)i, bxCreateStringScalar(o.var_names[i]));
            free(tmp);
        } else { vn = vt = NULL; sv = bxCreateCellMatrix(0, 1); }
    }
    if (vn) bxSetField(s, 0, "VariableNames", vn);
    if (vt) bxSetField(s, 0, "VariableTypes", vt);
    if (sv) bxSetField(s, 0, "SelectedVariableNames", sv);
    bxSetField(s, 0, "ExcludeDuplicates", bxCreateLogicalScalar(false));
    bxSetField(s, 0, "VariableNamingRule", bxCreateStringScalar("preserve"));
    bxSetField(s, 0, "MaxRows", bxCreateDoubleScalar(0));
    bxSetField(s, 0, "FillValues", bxCreateCellMatrix(0, 1));
    bxSetField(s, 0, "ConvertDatetime", bxCreateLogicalScalar(o.convert_datetime ? true : false));
    db_options_clear(&o);
    plhs[0] = s;
}

void f_lasterror(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b;
    const char *fn[2];
    bxArray *s;
    db_status st;
    if (nlhs != 1 || nrhs != 1) { bxErrMsgTxt("lasterror：用法为 err = lasterror(conn)。"); return; }
    b = need_conn(prhs[0], "lasterror");
    if (!b) return;
    {
        db_conninfo ci;
        db_conn_snapshot(b->db, &ci);
        st = ci.last_code;
        fn[0] = "Code"; fn[1] = "Message";
        s = make_struct(2, fn);
        if (!s) { fail_oom(); return; }
        bxSetField(s, 0, "Code", bxCreateStringScalar(db_status_str(st)));
        bxSetField(s, 0, "Message", bxCreateStringScalar(ci.last_err));
    }
    plhs[0] = s;
}

void f_tables(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b;
    db_result r;
    conv_opts co;
    UNUSED(nrhs);
    if (nlhs > 1) { bxErrMsgTxt("sqltables：输出参数过多。"); return; }
    if (nrhs < 1) { bxErrMsgTxt("sqltables：用法为 sqltables(conn)。"); return; }
    b = need_conn(prhs[0], "sqltables");
    if (!b) return;
    memset(&co, 0, sizeof co);
    co.null_text = "";
    memset(&r, 0, sizeof r);
    if (db_list_tables(b->db, &r) != DB_OK) {
        char msg[600];
        snprintf(msg, sizeof msg, "sqltables：%s", r.errmsg);
        db_result_clear(&r); report_badarg(msg); return;
    }
    db_result_unique_names(&r);
    if (nlhs >= 1) {
        plhs[0] = result_to_table(&r, &co);
        if (!plhs[0]) bxErrMsgTxt("sqltables：结果 table 构造失败（内存不足），不能静默返回空。");
    }
    db_result_clear(&r);
}

void f_columns(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    const ConnBox *b = NULL;
    db_result r;
    conv_opts co;
    char t[DB_NAME_MAX];
    if (nlhs > 1) { badarg_at(b, "sqlcolumns：输出参数过多。"); return; }
    if (nrhs != 2) { badarg_at(b, "sqlcolumns：用法为 sqlcolumns(conn, tablename)。"); return; }
    b = need_conn(prhs[0], "sqlcolumns");
    if (!b) return;
    if (arg_cstr(prhs[1], t, sizeof t, "sqlcolumns", "tablename")) return;
    memset(&co, 0, sizeof co);
    co.null_text = "";
    memset(&r, 0, sizeof r);
    if (db_list_columns(b->db, t, &r) != DB_OK) {
        char msg[600];
        snprintf(msg, sizeof msg, "sqlcolumns：%s", r.errmsg[0] ? r.errmsg : db_last_error(b->db));
        db_result_clear(&r); badarg_at(b, msg); return;
    }
    db_result_unique_names(&r);
    if (nlhs >= 1) {
        plhs[0] = result_to_table(&r, &co);
        if (!plhs[0]) bxErrMsgTxt("sqlcolumns：结果 table 构造失败（内存不足），不能静默返回空。");
    }
    db_result_clear(&r);
}

void f_version(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    char buf[64];
    UNUSED(nrhs); UNUSED(prhs);
    if (nlhs > 1) { bxErrMsgTxt("sqliteversion：输出参数过多。"); return; }
    snprintf(buf, sizeof buf, "%s (插件 %s)", db_sqlite_version(), PLUGIN_VERSION);
    if (nlhs >= 1) plhs[0] = bxCreateStringScalar(buf);
}

void f_open_count(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    UNUSED(nrhs); UNUSED(prhs);
    if (nlhs > 1) { bxErrMsgTxt("openconnections：输出参数过多。"); return; }
    if (nlhs >= 1) plhs[0] = bxCreateDoubleScalar((double)db_open_count());
}

void f_own_probe(int nlhs, bxArray *plhs[], int nrhs, const bxArray *prhs[])
{
    g_call_conn = NULL;
    size_t n = (nrhs >= 1) ? (size_t)arg_num(prhs[0], "own_probe", "n", NULL) : 20000;
    bxArray *t, *c1;
    double *d;
    size_t i;
    int ok = 0;
    if (nlhs > 1) { bxErrMsgTxt("own_probe：输出参数过多。"); return; }
    t = bxCreateTable((baSize)n, 1);
    c1 = bxCreateDoubleMatrix((baSize)n, 1, bxREAL);
    if (!t || !c1) { bxErrMsgTxt("own_probe：内存不足。"); return; }
    d = bxGetDoublesRW(c1);
    for (i = 0; i < n; i++) d[i] = (double)i * 3.0;
    { const char *nm[1]; nm[0] = "v"; bxSetTableColumn(t, 0, c1); bxSetTableColumnNames(t, nm); }
    bxDestroyArray(c1);
    {
        bxArray *x = bxCreateDoubleMatrix((baSize)n, 1, bxREAL);
        bxArray *y = bxCreateDoubleMatrix((baSize)n, 1, bxREAL);
        double *px = x ? bxGetDoublesRW(x) : NULL;
        double *py = y ? bxGetDoublesRW(y) : NULL;
        if (px) for (i = 0; i < n; i++) px[i] = -1.0;
        if (py) for (i = 0; i < n; i++) py[i] = -2.0;
        bxDestroyArray(x); bxDestroyArray(y);
    }
    {
        const bxArray *back = bxGetTableColumnRO(t, 0);
        if (back && bxGetNumberOfElements(back) == (baSize)n) {
            const double *bd = bxGetPrRO(back);
            ok = 1;
            for (i = 0; i < n; i++) if (bd[i] != (double)i * 3.0) { ok = 0; break; }
        }
    }
    bxDestroyArray(t);
    if (nlhs >= 1) plhs[0] = bxCreateLogicalScalar(ok ? true : false);
}


static bexfun_info_t flist[] = {
    {"sqlite",                  f_sqlite,
     "conn = sqlite(dbfile)\n"
     "conn = sqlite(dbfile, mode)\n"
     "conn = sqlite(dbfile, mode, name, value, ...)\n"
     "打开或创建 SQLite 数据库，返回 SQLiteConnection 对象。\n"
     "mode: 'readwrite'(默认) / 'readonly' / 'create' / 'new' / 'memory'。\n"
     "选项: BusyTimeout、Timeout、JournalMode、ForeignKeys、Synchronous、CacheSize、CaseSensitiveLike、StmtCache。\n"},
    {"close",                   f_close,    "close(conn) 关闭连接并释放资源。"},
    {"isopen",                  f_isopen,   "status = isopen(conn) 连接是否仍然有效。"},
    {"fetch",                   f_fetch,
     "results = fetch(conn, sqlquery)\n"
     "[results, info] = fetch(conn, sqlquery)\n"
     "执行 SELECT 并返回 table；第二个可选输出 info 带 Rows、Truncated（MaxRows 是否截断）"
     "与 IsEmpty（0 行，即「空表」需有独立反馈）。"},
    {"execute",                 f_execute,  "execute(conn, sqlquery) 执行非查询语句。"},
    {"sqlread",                 f_sqlread,
     "data = sqlread(conn, tablename)\n"
     "[data, info] = sqlread(conn, tablename)\n"
     "读取整张表；第二个可选输出 info 带 Rows、Truncated 与 IsEmpty（0 行时为空表）。"},
    {"sqlwrite",                f_sqlwrite, "n = sqlwrite(conn, tablename, data) 写入数据。"},
    {"begin",                   f_begin,    "begin(conn) 开启事务：最外层 BEGIN，已在外层时叠 SAVEPOINT。"},
    {"savepoint",               f_savepoint,"savepoint(conn) 在当前事务里再叠一层保存点。"},
    {"release",                 f_release,  "release(conn) 退出当前一层事务（只有最外层那一次才真正 COMMIT，深层只 RELEASE SAVEPOINT）。"},
    {"commit",                  f_commit,   "commit(conn) 提交事务（支持嵌套）。"},
    {"rollback",                f_rollback, "rollback(conn) 回滚事务（支持嵌套）。"},
    {"databaseImportOptions",   f_import_opts,
     "opts = databaseImportOptions(conn, source) 生成数据导入选项对象。"},
    {"lasterror",               f_lasterror,  "err = lasterror(conn) 取回最近一次失败的错误码与信息。"},
    {"sqltables",               f_tables,   "t = sqltables(conn) 列出所有表和视图。"},
    {"sqlcolumns",              f_columns,  "t = sqlcolumns(conn, tablename) 列出表的列信息。"},
    {"sqliteversion",           f_version,  "v = sqliteversion() SQLite 库版本。"},
    {"openconnections",         f_open_count, "n = openconnections() 当前存活连接数（泄漏自检）。"},
    {"own_probe",               f_own_probe,  "内部自检：容器所有权语义。"},
    {"", NULL, NULL},
};

bexfun_info_t *bxPluginFunctions(void) { return flist; }

int bxPluginInit(int nrhs, const bxArray *prhs[])
{
    UNUSED(nrhs); UNUSED(prhs);
    g_conn_sid = bxRegisterCStruct(PLUGIN_NAME, conn_dup, conn_delete);
    if (g_conn_sid <= 0) { bxErrMsgTxt("插件初始化失败：注册连接对象类型（bxRegisterCStruct）。"); return 1; }
    if (bxSetCStructName(g_conn_sid, CONN_CLASS) != 0) { bxErrMsgTxt("插件初始化失败：设置连接对象类名（bxSetCStructName）。"); return 1; }
    if (bxSetCStructToString(g_conn_sid, conn_to_string, conn_string_delete) != 0) { bxErrMsgTxt("插件初始化失败：注册连接对象的显示函数（bxSetCStructToString）。"); return 1; }
    if (bxRegisterOperator(PLUGIN_NAME, "dotref", g_conn_sid, f_dotref) != 0) { bxErrMsgTxt("插件初始化失败：注册点索引运算符（bxRegisterOperator dotref）。"); return 1; }
    return 0;
}

int bxPluginFini(void)
{
    if (db_open_count() != 0) return 1;
    return 0;
}
