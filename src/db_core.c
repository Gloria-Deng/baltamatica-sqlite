/* db_core.c —— 平台无关数据引擎层实现（纯 C11 + SQLite 官方 amalgamation） */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#  ifndef _DEFAULT_SOURCE
#    define _DEFAULT_SOURCE 1
#  endif
#  ifndef _GNU_SOURCE
#    define _GNU_SOURCE 1
#  endif
#endif

#include "db_core.h"

#include "sqlite3.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#  include <io.h>
#  include <windows.h>
   typedef SRWLOCK db_lock_t;
#  define DB_LOCK_INIT        SRWLOCK_INIT
#  define db_lock_acquire(l)  AcquireSRWLockExclusive(l)
#  define db_lock_release(l)  ReleaseSRWLockExclusive(l)
   typedef struct _stat64 db_stat_t;
#  define SEP_CH(c) ((c) == '/' || (c) == '\\')
#  define DB_MODE_BIT_W S_IWRITE
   static int db_u8tow_heap(const char *u8, WCHAR **out)
   {
       int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, u8, -1, NULL, 0);
       WCHAR *w;
       *out = NULL;
       if (n <= 0) return 0;
       w = (WCHAR *)malloc((size_t)n * sizeof(WCHAR));
       if (!w) return 0;
       if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, u8, -1, w, n) != n) { free(w); return 0; }
       *out = w;
       return 1;
   }
   static int db_statf(const char *p, db_stat_t *s)
   {
       WCHAR *w = NULL;
       if (db_u8tow_heap(p, &w)) { int r = _wstat64(w, s); free(w); return r; }
       return _stat64(p, s);
   }
   static int db_accessf(const char *p, int mode)
   {
       WCHAR *w = NULL;
       if (db_u8tow_heap(p, &w)) { int r = _waccess(w, mode); free(w); return r; }
       return _access(p, mode);
   }
#else
#  include <unistd.h>
#  include <pthread.h>
   typedef struct stat db_stat_t;
   typedef pthread_mutex_t db_lock_t;
#  define DB_LOCK_INIT        PTHREAD_MUTEX_INITIALIZER
#  define db_lock_acquire(l)  pthread_mutex_lock(l)
#  define db_lock_release(l)  pthread_mutex_unlock(l)
#  define SEP_CH(c) ((c) == '/')
#  define DB_MODE_BIT_W S_IWUSR
   static int db_statf(const char *p, db_stat_t *s) { return stat(p, s); }
   static int db_accessf(const char *p, int mode) { return access(p, mode); }
#endif

#ifdef _WIN32
   typedef CRITICAL_SECTION db_oplock_t;
#  define db_oplock_init(m)    (InitializeCriticalSection(m), 0)
#  define db_oplock_enter(m)   EnterCriticalSection(m)
#  define db_oplock_leave(m)   LeaveCriticalSection(m)
#  define db_oplock_destroy(m) DeleteCriticalSection(m)
#else
   typedef pthread_mutex_t db_oplock_t;
   static int db_oplock_init(pthread_mutex_t *m)
   {
       pthread_mutexattr_t a;
       int r;
       pthread_mutexattr_init(&a);
       pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
       r = pthread_mutex_init(m, &a);
       pthread_mutexattr_destroy(&a);
       return r;
   }
#  define db_oplock_enter(m)   pthread_mutex_lock(m)
#  define db_oplock_leave(m)   pthread_mutex_unlock(m)
#  define db_oplock_destroy(m) pthread_mutex_destroy(m)
#endif
#define DB_OP_ENTER(c) do { if (c) db_oplock_enter(&(c)->op); } while (0)
#define DB_OP_LEAVE(c) do { if (c) { txn_resync(c); db_oplock_leave(&(c)->op); } } while (0)

static void txn_resync(db_conn *c);

#define SP_PREFIX  "bsqlite_sp"


static void seterr(char *buf, size_t cap, const char *fmt, ...)
{
    va_list ap;
    if (buf == NULL || cap == 0) return;
    va_start(ap, fmt);
    vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    buf[cap - 1] = '\0';
}

static void conn_seterr(db_conn *c, const char *fmt, ...);
static void conn_err_sqlite(db_conn *c, const char *what);

static char *xstrdup(const char *s)
{
    size_t n;
    char *p;
    if (s == NULL) return NULL;
    n = strlen(s) + 1;
    p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static char *blob_to_hex_text(const void *p, size_t len)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t i;
    char *s;
    if (p == NULL) return NULL;
    if (len > ((size_t)-1 - 4) / 2) return NULL;
    s = (char *)malloc(2 * len + 4);
    if (!s) return NULL;
    s[0] = 'X';
    s[1] = '\'';
    for (i = 0; i < len; i++) {
        unsigned char b = ((const unsigned char *)p)[i];
        s[2 + i * 2] = hx[b >> 4];
        s[3 + i * 2] = hx[b & 15];
    }
    s[2 + len * 2] = '\'';
    s[3 + len * 2] = '\0';
    return s;
}

static void str_lower(const char *in, char *out, size_t cap)
{
    size_t i = 0;
    if (!in || !out || cap == 0) return;
    for (; in[i] && i + 1 < cap; i++)
        out[i] = (char)tolower((unsigned char)in[i]);
    out[i] = '\0';
}

static int ci_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    for (;;) {
        unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return 0;
        if (ca == 0) return 1;
        a++; b++;
    }
}

const char *db_status_str(db_status st)
{
    switch (st) {
    case DB_OK:        return "OK";
    case DB_E_BADARG:  return "BADARG";
    case DB_E_NOTFOUND:return "NOTFOUND";
    case DB_E_PATH:    return "PATH";
    case DB_E_PERM:    return "PERM";
    case DB_E_READONLY:return "READONLY";
    case DB_E_CLOSED:  return "CLOSED";
    case DB_E_SQL:     return "SQL";
    case DB_E_NOTABLE: return "NOTABLE";
    case DB_E_SCHEMA:  return "SCHEMA";
    case DB_E_EXISTS:  return "EXISTS";
    case DB_E_NOMEM:   return "NOMEM";
    case DB_E_RANGE:   return "RANGE";
    case DB_E_NOTSUP:  return "NOTSUP";
    case DB_E_INTERNAL:return "INTERNAL";
    }
    return "UNKNOWN";
}

const char *db_kind_str(db_kind k)
{
    switch (k) {
    case DB_COL_EMPTY:    return "empty";
    case DB_COL_INT64:    return "int64";
    case DB_COL_DOUBLE:   return "double";
    case DB_COL_TEXT:     return "string";
    case DB_COL_BLOB:     return "uint8";
    case DB_COL_LOGICAL:  return "logical";
    case DB_COL_DATETIME: return "datetime";
    }
    return "unknown";
}

typedef struct { const char *alias; db_kind kind; } kind_alias;
static const kind_alias KIND_ALIASES[] = {
    {"double",   DB_COL_DOUBLE},   {"real",      DB_COL_DOUBLE},
    {"float64",  DB_COL_DOUBLE},   {"single",    DB_COL_DOUBLE},
    {"float32",  DB_COL_DOUBLE},
    {"int8",     DB_COL_INT64},    {"int16",     DB_COL_INT64},
    {"int32",    DB_COL_INT64},    {"int64",     DB_COL_INT64},
    {"integer",  DB_COL_INT64},    {"int",       DB_COL_INT64},
    {"uint16",   DB_COL_INT64},    {"uint32",    DB_COL_INT64},
    {"uint64",   DB_COL_INT64},    {"long",      DB_COL_INT64},
    {"string",   DB_COL_TEXT},     {"text",      DB_COL_TEXT},
    {"char",     DB_COL_TEXT},
    {"logical",  DB_COL_LOGICAL},  {"bool",      DB_COL_LOGICAL},
    {"boolean",  DB_COL_LOGICAL},
    {"datetime", DB_COL_DATETIME}, {"date",      DB_COL_DATETIME},
    {"timestamp",DB_COL_DATETIME},
    {"binary",   DB_COL_BLOB},     {"blob",      DB_COL_BLOB},
    {"uint8",    DB_COL_BLOB},
    {"auto",     DB_COL_EMPTY},    {"default",   DB_COL_EMPTY},
    {"empty",    DB_COL_EMPTY}
};

int db_kind_from_name(const char *name, db_kind *out)
{
    size_t i;
    if (!name || !out) return -1;
    for (i = 0; i < sizeof KIND_ALIASES / sizeof KIND_ALIASES[0]; i++) {
        if (ci_eq(name, KIND_ALIASES[i].alias)) { *out = KIND_ALIASES[i].kind; return 0; }
    }
    return -1;
}

size_t db_kind_alias_list(char *buf, size_t cap, int include_datetime)
{
    size_t i, n = 0, used = 0;
    for (i = 0; i < sizeof KIND_ALIASES / sizeof KIND_ALIASES[0]; i++) {
        size_t l;
        if (!include_datetime && KIND_ALIASES[i].kind == DB_COL_DATETIME) continue;
        l = strlen(KIND_ALIASES[i].alias);
        if (buf && used + l + (n ? 1u : 0u) + 1u <= cap) {
            if (n) buf[used++] = '|';
            memcpy(buf + used, KIND_ALIASES[i].alias, l);
            used += l;
            buf[used] = '\0';
        }
        n++;
    }
    return n;
}

void db_value_set_null(db_value *v)      { if (!v) return; memset(v, 0, sizeof *v); v->kind = DB_COL_EMPTY; }
void db_value_set_int(db_value *v, int64_t x) { db_value_set_null(v); v->kind = DB_COL_INT64; v->i64 = x; }
void db_value_set_double(db_value *v, double x) { db_value_set_null(v); v->kind = DB_COL_DOUBLE; v->f64 = x; }
void db_value_set_text(db_value *v, const char *s) { db_value_set_null(v); v->kind = DB_COL_TEXT; v->text = s; }
void db_value_set_blob(db_value *v, const void *p, size_t n) { db_value_set_null(v); v->kind = DB_COL_BLOB; v->obj = p; v->olen = n; }

void db_normalize_decltype(char *out, size_t cap, const char *decl)
{
    size_t o = 0;
    int seen = 0;
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!decl) return;
    for (; *decl; decl++) {
        char ch = *decl;
        if (ch == '(') break;
        if (isspace((unsigned char)ch)) { if (seen && o && out[o - 1] != ' ' && o + 1 < cap) out[o++] = ' '; continue; }
        if (o + 1 >= cap) break;
        out[o++] = (char)toupper((unsigned char)ch);
        seen = 1;
    }
    out[o] = '\0';
    while (o && (out[o - 1] == ' ')) out[--o] = '\0';
}

db_kind db_infer_kind(const char *decltype, int saw_big, int saw_real,
                      int saw_text, int saw_blob)
{
    char d[DB_TYPE_MAX];
    db_normalize_decltype(d, sizeof d, decltype);
    if (saw_blob) return saw_text ? DB_COL_TEXT : DB_COL_BLOB;
    if (saw_text) return DB_COL_TEXT;
    if (saw_real) return DB_COL_DOUBLE;
    if (saw_big)  return DB_COL_INT64;
    if (strstr(d, "REAL") || strstr(d, "FLOA") || strstr(d, "DOUB") ||
        strstr(d, "NUMERIC") || strstr(d, "DECIMAL") || strstr(d, "FLOAT"))
        return DB_COL_DOUBLE;
    if (strstr(d, "BLOB")) return DB_COL_BLOB;
    if (strstr(d, "CHAR") || strstr(d, "CLOB") || strstr(d, "TEXT")) return DB_COL_TEXT;
    if (strstr(d, "BOOL")) return DB_COL_LOGICAL;
    if (strstr(d, "INT"))  return DB_COL_INT64;
    return DB_COL_DOUBLE;
}

int64_t db_d2i(double x, int *ok)
{
    if (ok) *ok = 1;
    if (isnan(x) || isinf(x)) { if (ok) *ok = 0; return 0; }
    if (x >= 9223372036854775808.0 || x < -9223372036854775808.0) { if (ok) *ok = 0; return 0; }
    return (int64_t)llround(x);
}


static int dt_digits(const char *s, size_t pos, size_t cnt)
{
    size_t i;
    for (i = 0; i < cnt; i++)
        if (s[pos + i] < '0' || s[pos + i] > '9') return 0;
    return 1;
}

static int dt_num(const char *s, size_t pos, size_t cnt)
{
    int v = 0;
    size_t i;
    for (i = 0; i < cnt; i++) v = v * 10 + (s[pos + i] - '0');
    return v;
}

static int dt_is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

static int dt_days_in_month(int y, int m)
{
    static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 0;
    if (m == 2 && dt_is_leap(y)) return 29;
    return d[m - 1];
}

static int dt_date_ok(int y, int mo, int d)
{
    if (y < 1 || y > 9999) return 0;
    if (mo < 1 || mo > 12) return 0;
    if (d < 1 || d > dt_days_in_month(y, mo)) return 0;
    return 1;
}

static int dt_date_sep(char c) { return c == '-' || c == '/'; }

db_dt_shape db_datetime_canonical_ms(const char *s, char *out, size_t cap, int *frac_ms)
{
    size_t len;
    int y, mo, d, hh, mi, ss, n, k, frac = 0, ndig = 0;
    long pow10;

    if (frac_ms) *frac_ms = 0;
    if (!s || !out || cap < 20) return DB_DT_NONE;
    len = strlen(s);

    if (len == 8) {
        if (!dt_digits(s, 0, 2) || s[2] != ':' || !dt_digits(s, 3, 2)
            || s[5] != ':' || !dt_digits(s, 6, 2)) return DB_DT_NONE;
        hh = dt_num(s, 0, 2); mi = dt_num(s, 3, 2); ss = dt_num(s, 6, 2);
        if (hh > 23 || mi > 59 || ss > 59) return DB_DT_NONE;
        n = snprintf(out, cap, "0000-01-01 %02d:%02d:%02d", hh, mi, ss);
        if (n < 0 || (size_t)n >= cap) return DB_DT_NONE;
        return DB_DT_TIME;
    }
    if (len == 10 || (len >= 19 && len <= 29)) {
        if (!dt_date_sep(s[4]) || s[7] != s[4]) return DB_DT_NONE;
        if (!dt_digits(s, 0, 4) || !dt_digits(s, 5, 2) || !dt_digits(s, 8, 2))
            return DB_DT_NONE;
        y = dt_num(s, 0, 4); mo = dt_num(s, 5, 2); d = dt_num(s, 8, 2);
        if (!dt_date_ok(y, mo, d)) return DB_DT_NONE;
        if (len == 10) {
            n = snprintf(out, cap, "%04d-%02d-%02d 00:00:00", y, mo, d);
            if (n < 0 || (size_t)n >= cap) return DB_DT_NONE;
            return DB_DT_DATE;
        }
        if ((s[10] != ' ' && s[10] != 'T') || !dt_digits(s, 11, 2) || s[13] != ':'
            || !dt_digits(s, 14, 2) || s[16] != ':' || !dt_digits(s, 17, 2))
            return DB_DT_NONE;
        hh = dt_num(s, 11, 2); mi = dt_num(s, 14, 2); ss = dt_num(s, 17, 2);
        if (hh > 23 || mi > 59 || ss > 59) return DB_DT_NONE;
        if (len > 19) {
            if (s[19] != '.') return DB_DT_NONE;
            if (len - 20 > 9) return DB_DT_NONE;
            pow10 = 1;
            for (k = 20; k < (int)len; k++) {
                if (s[k] < '0' || s[k] > '9') return DB_DT_NONE;
                frac = frac * 10 + (s[k] - '0');
                pow10 *= 10;
                ndig++;
            }
            if (!ndig) return DB_DT_NONE;
            while (pow10 < 1000) { frac *= 10; pow10 *= 10; }
            while (pow10 > 1000) { frac /= 10; pow10 /= 10; }
            if (frac > 999) return DB_DT_NONE;
            if (!frac_ms) return DB_DT_NONE;
        }
        n = snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d", y, mo, d, hh, mi, ss);
        if (n < 0 || (size_t)n >= cap) return DB_DT_NONE;
        if (frac_ms) *frac_ms = frac;
        return DB_DT_DATETIME;
    }
    return DB_DT_NONE;
}

db_dt_shape db_datetime_canonical(const char *s, char *out, size_t cap)
{
    return db_datetime_canonical_ms(s, out, cap, NULL);
}

static int64_t dt_days_from_civil(int y, int m, int d)
{
    int64_t yy = y;
    yy -= m <= 2;
    int64_t era = (yy >= 0 ? yy : yy - 399) / 400;
    unsigned yoe = (unsigned)(yy - era * 400);
    unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void dt_civil_from_days(int64_t z, int *y, int *m, int *d)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp + (mp < 10 ? 3 : -9));
    *y = (int)(yy + (*m <= 2));
}

db_dt_shape db_datetime_canonical_ms_tz(const char *s, char *out, size_t cap, int *frac_ms,
                                        int *offset_kind)
{
    char clean[DB_FMT_MAX];
    size_t len, body;
    int y, mo, d2, hh, mi, ss, n, k, frac = 0, ndig = 0, offsign = 0, offhh = 0, offmm = 0;
    long pow10;
    db_dt_shape shape;

    if (offset_kind) *offset_kind = 0;
    shape = db_datetime_canonical_ms(s, out, cap, frac_ms);
    if (shape != DB_DT_NONE) return shape;
    if (!s || !out) return DB_DT_NONE;
    len = strlen(s);
    if (len < 20) return DB_DT_NONE;
    if (s[19] == 'Z' || s[19] == 'z') {
        if (len != 20) return DB_DT_NONE;
        body = 19;
        offsign = 1; offhh = 0; offmm = 0;
    } else if (s[19] == '+' || s[19] == '-') {
        offsign = (s[19] == '+') ? 1 : -1;
        if (len == 25 && s[22] == ':') {
            if (!dt_digits(s, 20, 2) || !dt_digits(s, 23, 2)) return DB_DT_NONE;
            offhh = dt_num(s, 20, 2); offmm = dt_num(s, 23, 2);
        } else if (len == 24) {
            if (!dt_digits(s, 20, 4)) return DB_DT_NONE;
            offhh = dt_num(s, 20, 2); offmm = dt_num(s, 22, 2);
        } else {
            return DB_DT_NONE;
        }
        if (offhh > 23 || offmm > 59) return DB_DT_NONE;
        body = 19;
    } else if (s[19] == '.') {
        k = 20;
        while (k < (int)len && s[k] >= '0' && s[k] <= '9') k++;
        ndig = k - 20;
        if (ndig < 1 || ndig > 9) return DB_DT_NONE;
        if (k == (int)len) return DB_DT_NONE;
        if (ndig && !frac_ms) return DB_DT_NONE;
        if (s[k] == 'Z' || s[k] == 'z') {
            if (k + 1 != (int)len) return DB_DT_NONE;
            offsign = 1; offhh = 0; offmm = 0;
        } else if (s[k] == '+' || s[k] == '-') {
            offsign = (s[k] == '+') ? 1 : -1;
            if (len - (size_t)k == 6 && s[k + 3] == ':') {
                if (!dt_digits(s, k + 1, 2) || !dt_digits(s, k + 4, 2)) return DB_DT_NONE;
                offhh = dt_num(s, k + 1, 2); offmm = dt_num(s, k + 4, 2);
            } else if (len - (size_t)k == 5) {
                if (!dt_digits(s, k + 1, 4)) return DB_DT_NONE;
                offhh = dt_num(s, k + 1, 2); offmm = dt_num(s, k + 3, 2);
            } else {
                return DB_DT_NONE;
            }
            if (offhh > 23 || offmm > 59) return DB_DT_NONE;
        } else {
            return DB_DT_NONE;
        }
        body = 19;
        if (ndig && frac_ms) {
            pow10 = 1;
            for (k = 20; k < 20 + ndig; k++) { frac = frac * 10 + (s[k] - '0'); pow10 *= 10; }
            while (pow10 < 1000) { frac *= 10; pow10 *= 10; }
            while (pow10 > 1000) { frac /= 10; pow10 /= 10; }
            *frac_ms = frac;
        }
    } else {
        return DB_DT_NONE;
    }
    if (body != 19) return DB_DT_NONE;
    snprintf(clean, sizeof clean, "%.*s", (int)body, s);
    {
        char canon[DB_FMT_MAX];
        int64_t days, secs;
        if (db_datetime_canonical_ms(clean, canon, sizeof canon, NULL) != DB_DT_DATETIME)
            return DB_DT_NONE;
        y = dt_num(canon, 0, 4); mo = dt_num(canon, 5, 2); d2 = dt_num(canon, 8, 2);
        hh = dt_num(canon, 11, 2); mi = dt_num(canon, 14, 2); ss = dt_num(canon, 17, 2);
        days = dt_days_from_civil(y, mo, d2);
        secs = days * 86400 + hh * 3600 + mi * 60 + ss - (int64_t)offsign * (offhh * 3600 + offmm * 60);
        if (secs < 0) secs -= 86399;
        days = secs / 86400;
        secs -= days * 86400;
        dt_civil_from_days(days, &y, &mo, &d2);
        hh = (int)(secs / 3600); mi = (int)((secs / 60) % 60); ss = (int)(secs % 60);
        if (y < 1 || y > 9999) return DB_DT_NONE;
        n = snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d", y, mo, d2, hh, mi, ss);
        if (n < 0 || (size_t)n >= cap) return DB_DT_NONE;
        if (offset_kind) *offset_kind = 1;
        return DB_DT_DATETIME;
    }
}

const char *db_datetime_format(db_dt_shape shape)
{
    if (shape == DB_DT_DATE || shape == DB_DT_DATETIME || shape == DB_DT_TIME)
        return "yyyy-MM-dd HH:mm:ss";
    return NULL;
}

static int sq_cat(char *dst, size_t cap, size_t *o, const char *fmt, ...)
{
    va_list ap;
    int n;
    size_t left;
    if (!dst || !o || cap < 4 || *o + 1 >= cap) return -1;
    left = cap - *o;
    va_start(ap, fmt);
    n = vsnprintf(dst + *o, left, fmt, ap);
    va_end(ap);
    if (n < 0) { dst[*o] = '\0'; return -1; }
    if ((size_t)n >= left) { *o = cap - 1; dst[*o] = '\0'; return -1; }
    *o += (size_t)n;
    return 0;
}

int db_quote_ident(char *out, size_t cap, const char *name)
{
    size_t o = 0, i;
    if (!out || !name || cap < 3) return -1;
    out[o++] = '"';
    for (i = 0; name[i]; i++) {
        if (name[i] == '"') { if (o + 2 >= cap) return -1; out[o++] = '"'; out[o++] = '"'; }
        else { if (o + 1 >= cap) return -1; out[o++] = name[i]; }
    }
    if (o + 1 >= cap) return -1;
    out[o++] = '"';
    out[o] = '\0';
    return (int)o;
}

static int ident_ok(const char *s)
{
    size_t n = 0;
    if (!s || !*s) return 0;
    for (; *s; s++, n++) {
        if ((unsigned char)*s < 0x20) return 0;
        if (n >= (size_t)DB_NAME_MAX - 1) return 0;
    }
    return 1;
}

static int starts_with_kw(const char *sql, const char *kw)
{
    size_t i = 0, k = 0;
    while (sql[i] && isspace((unsigned char)sql[i])) i++;
    while (kw[k]) {
        if (toupper((unsigned char)sql[i]) != toupper((unsigned char)kw[k])) return 0;
        i++; k++;
    }
    return sql[i] == '\0' || isspace((unsigned char)sql[i]) || sql[i] == '(' || sql[i] == '"';
}

static int looks_like_query(const char *sql)
{
    return starts_with_kw(sql, "SELECT") || starts_with_kw(sql, "WITH") ||
           starts_with_kw(sql, "VALUES") || starts_with_kw(sql, "PRAGMA") ||
           starts_with_kw(sql, "EXPLAIN") || starts_with_kw(sql, "TABLE");
}

int db_abs_path(const char *in, char *out, size_t cap)
{
    if (!in || !out || cap == 0) return -1;
    out[0] = '\0';
#ifdef _WIN32
    {
        WCHAR *w = NULL;
        WCHAR *wa = (WCHAR *)malloc(4096 * sizeof(WCHAR));
        int done = 0;
        if (wa && db_u8tow_heap(in, &w)) {
            if (_wfullpath(wa, w, 4096)) {
                int n = WideCharToMultiByte(CP_UTF8, 0, wa, -1, out, (int)cap, NULL, NULL);
                if (n > 0) { out[cap - 1] = '\0'; done = 1; }
            }
            free(w);
        }
        free(wa);
        if (done) return 0;
        snprintf(out, cap, "%s", in);
        return -1;
    }
#else
    {
        char *p = realpath(in, NULL);
        if (p) { snprintf(out, cap, "%s", p); free(p); return 0; }
        {
            char cwd[1024];
            if (getcwd(cwd, sizeof cwd)) {
                if (in[0] == '/' ) snprintf(out, cap, "%s", in);
                else               snprintf(out, cap, "%s/%s", cwd, in);
            } else snprintf(out, cap, "%s", in);
        }
        return -1;
    }
#endif
}


void db_column_free(db_column *c)
{
    size_t i;
    if (!c) return;
    if (c->obj) {
        if (c->kind == DB_COL_TEXT || c->kind == DB_COL_BLOB)
            for (i = 0; i < c->n; i++) free(c->obj[i]);
        free(c->obj);
    }
    free(c->i64); free(c->f64); free(c->olen); free(c->isnull);
    memset(c, 0, sizeof *c);
}

db_status db_column_alloc(db_column *c, const char *name, const char *decltype,
                          db_kind kind, size_t n)
{
    memset(c, 0, sizeof *c);
    if (name) { strncpy(c->name, name, DB_NAME_MAX - 1); c->name[DB_NAME_MAX - 1] = '\0'; }
    if (decltype) { strncpy(c->decltype, decltype, DB_TYPE_MAX - 1); c->decltype[DB_TYPE_MAX - 1] = '\0'; }
    c->kind = kind;
    c->n = n;
    c->int_min = 0; c->int_max = 0;
    if (n == 0) return DB_OK;
    c->isnull = (uint8_t *)calloc(n, 1);
    if (kind == DB_COL_INT64 || kind == DB_COL_LOGICAL) c->i64 = (int64_t *)calloc(n, sizeof(int64_t));
    if (kind == DB_COL_DOUBLE || kind == DB_COL_DATETIME) c->f64 = (double *)malloc(n * sizeof(double));
    if (kind == DB_COL_TEXT || kind == DB_COL_BLOB) {
        c->obj = (void **)calloc(n, sizeof(void *));
        if (kind == DB_COL_BLOB) c->olen = (size_t *)calloc(n, sizeof(size_t));
    }
    if (!c->isnull) { db_column_free(c); return DB_E_NOMEM; }
    if (kind == DB_COL_INT64 || kind == DB_COL_LOGICAL) { if (!c->i64) { db_column_free(c); return DB_E_NOMEM; } }
    else if (kind == DB_COL_DOUBLE || kind == DB_COL_DATETIME) { if (!c->f64) { db_column_free(c); return DB_E_NOMEM; } }
    else if (kind == DB_COL_TEXT || kind == DB_COL_BLOB) { if (!c->obj) { db_column_free(c); return DB_E_NOMEM; } }
    if (kind == DB_COL_DOUBLE || kind == DB_COL_DATETIME) { size_t i; for (i = 0; i < n; i++) c->f64[i] = NAN; }
    return DB_OK;
}

void db_result_clear(db_result *r)
{
    size_t i;
    if (!r) return;
    for (i = 0; i < r->ncols; i++) db_column_free(&r->cols[i]);
    free(r->cols);
    memset(r, 0, sizeof *r);
}

void db_result_drop_data(db_result *r)
{
    size_t i;
    db_status keep_st;
    char keep_msg[DB_ERRMSG_MAX];
    if (!r) return;
    keep_st = r->status;
    snprintf(keep_msg, sizeof keep_msg, "%s", r->errmsg);
    for (i = 0; i < r->ncols; i++) db_column_free(&r->cols[i]);
    free(r->cols);
    memset(r, 0, sizeof *r);
    r->status = keep_st;
    snprintf(r->errmsg, sizeof r->errmsg, "%s", keep_msg);
}

db_status db_result_new(db_result *r, size_t ncols, size_t nrows)
{
    size_t i;
    memset(r, 0, sizeof *r);
    r->status = DB_OK;
    if (ncols == 0) return DB_OK;
    r->cols = (db_column *)calloc(ncols, sizeof(db_column));
    if (!r->cols) return DB_E_NOMEM;
    r->ncols = ncols;
    r->nrows = nrows;
    for (i = 0; i < ncols; i++) {
        db_column_alloc(&r->cols[i], "", "", DB_COL_EMPTY, 0);
        r->cols[i].n = nrows;
    }
    return DB_OK;
}

db_status db_result_check_rect(db_result *r)
{
    size_t i;
    if (!r || r->ncols == 0) return DB_OK;
    for (i = 1; i < r->ncols; i++)
        if (r->cols[i].n != r->cols[0].n) return DB_E_SCHEMA;
    r->nrows = r->cols[0].n;
    return DB_OK;
}


typedef struct {
    db_result *r;
    size_t    *cap;
    size_t     nrows;
    size_t     maxrows;
    int        truncated;
} builder;

static void bl_release(builder *b)
{
    size_t i;
    if (!b) return;
    free(b->cap);
    b->cap = NULL;
    if (!b->r) return;
    for (i = 0; i < b->r->ncols; i++) b->r->cols[i].n = b->nrows;
    b->r->nrows = b->nrows;
}

static size_t cap_for(size_t need) { return need < 16 ? 16 : need * 2; }

/*
 * 列存储的容量不变式（本文件唯一权威定义）：
 *     b->cap[ci] == isnull 的元素数 == 当前 kind 那一组数据数组的元素数
 * 一切写入前都必须先 bl_room()，它负责把 isnull 与「当前 kind 的数据数组」
 * 一起扩到同一个容量；换 kind 时（bl_upgrade / bl_promote）也只允许按这个容量
 * 重新分配数据数组，isnull 保持原样以保留已经写下的空值标记。
 */
static db_status bl_room(builder *b, size_t ci)
{
    db_column *c = &b->r->cols[ci];
    size_t newcap;
    void *p;

    if (c->n < b->cap[ci]) return DB_OK;
    newcap = cap_for(c->n + 1);

    p = realloc(c->isnull, newcap);
    if (!p) return DB_E_NOMEM;
    memset((uint8_t *)p + c->n, 0, newcap - c->n);
    c->isnull = (uint8_t *)p;

    switch (c->kind) {
    case DB_COL_INT64:
    case DB_COL_LOGICAL:
        p = realloc(c->i64, newcap * sizeof(int64_t));
        if (!p) return DB_E_NOMEM;
        c->i64 = (int64_t *)p;
        break;
    case DB_COL_DOUBLE:
    case DB_COL_DATETIME:
        p = realloc(c->f64, newcap * sizeof(double));
        if (!p) return DB_E_NOMEM;
        c->f64 = (double *)p;
        break;
    case DB_COL_TEXT:
    case DB_COL_BLOB:
        p = realloc(c->obj, newcap * sizeof(void *));
        if (!p) return DB_E_NOMEM;
        c->obj = (void **)p;
        if (c->kind == DB_COL_BLOB) {
            p = realloc(c->olen, newcap * sizeof(size_t));
            if (!p) return DB_E_NOMEM;
            c->olen = (size_t *)p;
        }
        break;
    case DB_COL_EMPTY:
    default:
        break;
    }
    b->cap[ci] = newcap;
    return DB_OK;
}

static db_status bl_init(builder *b, db_result *out, size_t ncols, const char **names,
                         const char **decltypes, const db_kind *kinds, size_t maxrows)
{
    size_t i;
    memset(b, 0, sizeof *b);
    b->r = out;
    b->maxrows = maxrows;
    db_result_clear(out);
    out->cols = (db_column *)calloc(ncols ? ncols : 1, sizeof(db_column));
    b->cap = (size_t *)calloc(ncols ? ncols : 1, sizeof(size_t));
    if (!out->cols || !b->cap) { free(b->cap); b->cap = NULL; db_result_clear(out); return DB_E_NOMEM; }
    out->ncols = ncols;
    for (i = 0; i < ncols; i++) {
        db_column *c = &out->cols[i];
        const char *src = (names && names[i] && *names[i]) ? names[i] : "?column?";
        memset(c, 0, sizeof *c);
        snprintf(c->name, DB_NAME_MAX, "%s", src);
        if (decltypes && decltypes[i]) snprintf(c->decltype, DB_TYPE_MAX, "%s", decltypes[i]);
        c->kind = kinds[i];
        b->cap[i] = 0;
    }
    return DB_OK;
}

static db_status bl_upgrade(builder *b, size_t ci, db_kind to)
{
    db_column *c = &b->r->cols[ci];
    size_t cap = b->cap[ci];
    if (c->kind == to) return DB_OK;
    if (c->kind != DB_COL_EMPTY) return DB_E_INTERNAL;
    c->kind = to;
    if (cap == 0) return DB_OK;
    return bl_room(b, ci);
}

static db_status bl_promote(builder *b, size_t ci, db_kind to)
{
    db_column *c = &b->r->cols[ci];
    size_t i, n = c->n, cap = b->cap[ci];

    if (c->kind == to) return DB_OK;
    if (c->kind == DB_COL_EMPTY) return bl_upgrade(b, ci, to);
    if (cap == 0) { c->kind = to; return DB_OK; }

    if (to == DB_COL_DOUBLE && (c->kind == DB_COL_INT64 || c->kind == DB_COL_LOGICAL)) {
        double *f = (double *)malloc(cap * sizeof(double));
        if (!f) return DB_E_NOMEM;
        for (i = 0; i < cap; i++) f[i] = NAN;
        for (i = 0; i < n; i++) if (!c->isnull[i]) f[i] = (double)c->i64[i];
        free(c->i64); c->i64 = NULL;
        c->f64 = f; c->kind = DB_COL_DOUBLE;
        return DB_OK;
    }
    if (to == DB_COL_TEXT) {
        void **o = (void **)calloc(cap, sizeof(void *));
        if (!o) return DB_E_NOMEM;
        for (i = 0; i < n; i++) {
            char buf[DB_NUMBUF_MAX];
            if (c->isnull[i]) continue;
            if (c->kind == DB_COL_BLOB) {
                o[i] = blob_to_hex_text(c->obj ? c->obj[i] : NULL,
                                        (c->obj && c->olen) ? c->olen[i] : 0);
            } else {
                if (c->i64) snprintf(buf, sizeof buf, "%lld", (long long)c->i64[i]);
                else if (c->f64) snprintf(buf, sizeof buf, "%.17g", c->f64[i]);
                else continue;
                o[i] = xstrdup(buf);
            }
            if (!o[i]) { size_t j; for (j = 0; j < i; j++) free(o[j]); free(o); return DB_E_NOMEM; }
        }
        free(c->i64); c->i64 = NULL;
        free(c->f64); c->f64 = NULL;
        if (c->obj && c->kind != DB_COL_TEXT) {
            for (i = 0; i < n; i++) free(c->obj[i]);
            free(c->obj);
            c->obj = NULL;
            free(c->olen); c->olen = NULL;
        }
        c->obj = o; c->kind = DB_COL_TEXT;
        return DB_OK;
    }
    return DB_E_NOTSUP;
}

static db_status bl_put_int(builder *b, size_t ci, int64_t v)
{
    db_column *c = &b->r->cols[ci];
    db_status st;

    if (c->kind == DB_COL_DOUBLE) {
        if ((st = bl_room(b, ci)) != DB_OK) return st;
        c->f64[c->n] = (double)v; c->isnull[c->n] = 0; c->n++;
        return DB_OK;
    }
    if (c->kind == DB_COL_TEXT) {
        char buf[DB_NUMBUF_MAX];
        if ((st = bl_room(b, ci)) != DB_OK) return st;
        snprintf(buf, sizeof buf, "%lld", (long long)v);
        c->obj[c->n] = xstrdup(buf);
        if (!c->obj[c->n]) return DB_E_NOMEM;
        c->isnull[c->n] = 0; c->n++;
        return DB_OK;
    }
    if (c->kind == DB_COL_BLOB) {
        char buf[DB_NUMBUF_MAX];
        if ((st = bl_promote(b, ci, DB_COL_TEXT)) != DB_OK) return st;
        if ((st = bl_room(b, ci)) != DB_OK) return st;
        c = &b->r->cols[ci];
        snprintf(buf, sizeof buf, "%lld", (long long)v);
        c->obj[c->n] = xstrdup(buf);
        if (!c->obj[c->n]) return DB_E_NOMEM;
        c->isnull[c->n] = 0; c->n++;
        return DB_OK;
    }
    if (c->kind == DB_COL_EMPTY) {
        if ((st = bl_upgrade(b, ci, DB_COL_INT64)) != DB_OK) return st;
        c = &b->r->cols[ci];
    }
    if (c->kind != DB_COL_INT64 && c->kind != DB_COL_LOGICAL) return DB_E_INTERNAL;
    if ((st = bl_room(b, ci)) != DB_OK) return st;
    if (c->n == 0) { c->int_min = c->int_max = v; }
    else { if (v < c->int_min) c->int_min = v; if (v > c->int_max) c->int_max = v; }
    c->i64[c->n] = v; c->isnull[c->n] = 0; c->n++;
    return DB_OK;
}

static db_status bl_put_double(builder *b, size_t ci, double v)
{
    db_column *c = &b->r->cols[ci];
    db_status st;

    if (c->kind == DB_COL_EMPTY) {
        if ((st = bl_upgrade(b, ci, DB_COL_DOUBLE)) != DB_OK) return st;
        c = &b->r->cols[ci];
    } else if ((c->kind == DB_COL_INT64 || c->kind == DB_COL_LOGICAL) &&
               (v != floor(v) || fabs(v) > (double)INT64_EXACT_LIMIT)) {
        if ((st = bl_promote(b, ci, DB_COL_DOUBLE)) != DB_OK) return st;
        c = &b->r->cols[ci];
    }
    if (c->kind == DB_COL_DOUBLE) {
        if ((st = bl_room(b, ci)) != DB_OK) return st;
        c->f64[c->n] = v; c->isnull[c->n] = 0; c->n++;
        return DB_OK;
    }
    if (c->kind == DB_COL_INT64 || c->kind == DB_COL_LOGICAL) {
        if ((st = bl_room(b, ci)) != DB_OK) return st;
        {   int ok = 0;
            int64_t iv = db_d2i(v, &ok);
            if (!ok) return DB_E_INTERNAL;
            c->i64[c->n] = iv; c->isnull[c->n] = 0; c->n++;
        }
        return DB_OK;
    }
    if (c->kind == DB_COL_TEXT || c->kind == DB_COL_BLOB) {
        char buf[DB_NUMBUF_MAX];
        if (c->kind == DB_COL_BLOB) {
            if ((st = bl_promote(b, ci, DB_COL_TEXT)) != DB_OK) return st;
            c = &b->r->cols[ci];
        }
        if ((st = bl_room(b, ci)) != DB_OK) return st;
        snprintf(buf, sizeof buf, "%.17g", v);
        c->obj[c->n] = xstrdup(buf);
        if (!c->obj[c->n]) return DB_E_NOMEM;
        c->isnull[c->n] = 0; c->n++;
        return DB_OK;
    }
    return DB_E_INTERNAL;
}

static db_status bl_put_text(builder *b, size_t ci, const char *s, size_t len, int is_blob)
{
    db_column *c = &b->r->cols[ci];
    db_status st;

    if (c->kind == DB_COL_EMPTY) {
        if ((st = bl_upgrade(b, ci, is_blob ? DB_COL_BLOB : DB_COL_TEXT)) != DB_OK) return st;
        c = &b->r->cols[ci];
    } else if (c->kind != DB_COL_TEXT && (c->kind != DB_COL_BLOB || !is_blob)) {
        if ((st = bl_promote(b, ci, DB_COL_TEXT)) != DB_OK) return st;
        c = &b->r->cols[ci];
    }
    if ((st = bl_room(b, ci)) != DB_OK) return st;

    if (c->kind == DB_COL_BLOB) {
        void *copy = malloc(len ? len : 1);
        if (!copy) return DB_E_NOMEM;
        if (len) memcpy(copy, s, len);
        c->obj[c->n] = copy; c->olen[c->n] = len; c->isnull[c->n] = 0; c->n++;
        return DB_OK;
    }
    {
        char *copy = (char *)malloc(len + 1);
        if (!copy) return DB_E_NOMEM;
        if (len) memcpy(copy, s, len);
        copy[len] = '\0';
        c->obj[c->n] = copy; c->isnull[c->n] = 0; c->n++;
        return DB_OK;
    }
}

static db_status bl_put_null(builder *b, size_t ci)
{
    db_column *c = &b->r->cols[ci];
    db_status st = bl_room(b, ci);
    if (st != DB_OK) return st;
    if (c->kind == DB_COL_DOUBLE) c->f64[c->n] = NAN;
    else if (c->kind == DB_COL_TEXT || c->kind == DB_COL_BLOB) c->obj[c->n] = NULL;
    c->isnull[c->n] = 1;
    c->nnull++;
    c->n++;
    return DB_OK;
}

static db_kind kind_from_decl(const char *decl)
{
    char d[DB_TYPE_MAX];
    db_normalize_decltype(d, sizeof d, decl);
    if (!d[0]) return DB_COL_EMPTY;
    if (strstr(d, "BOOL")) return DB_COL_LOGICAL;
    if (strstr(d, "DATE") || strstr(d, "TIME")) return DB_COL_TEXT;
    if (strstr(d, "BLOB")) return DB_COL_BLOB;
    if (strstr(d, "CHAR") || strstr(d, "CLOB") || strstr(d, "TEXT")) return DB_COL_TEXT;
    if (strstr(d, "INT")) return DB_COL_INT64;
    if (strstr(d, "REAL") || strstr(d, "FLOA") || strstr(d, "DOUB")) return DB_COL_DOUBLE;
    if (strstr(d, "NUM") || strstr(d, "DEC")) return DB_COL_DOUBLE;
    return DB_COL_EMPTY;
}


#define DB_STMT_CACHE_SLOTS 16
typedef struct {
    sqlite3_stmt *st;
    char         *sql;
    long long     seq;
    long long     epoch;
} db_cached_stmt;

struct db_conn {
    sqlite3 *db;
    char     file[DB_NAME_MAX * 2];
    char     shown[DB_NAME_MAX * 2];
    char     mode[32];
    int      readonly;
    int      is_memory;
    int      txn_depth;
    int      txn_outer;
    int      closed;
    int      refs;
    int      dying;
    db_oplock_t op;
    db_status last_code;
    unsigned busy_ms;
    int64_t  last_rowid;
    db_cached_stmt stmtc[DB_STMT_CACHE_SLOTS];
    int      stmtc_n;
    int      stmtc_on;
    size_t   stmtc_hits, stmtc_miss, stmtc_dropped;
    long long stmtc_seq;
    char     opt_text[DB_TYPE_MAX];
    char     last_err[DB_ERRMSG_MAX];
};

static void stmtc_free(db_conn *c);

static size_t g_open_count = 0;
static long long g_schema_epoch = 0;
static db_lock_t g_db_lock = DB_LOCK_INIT;

static long long schema_epoch_now(void)
{
    long long e;
    db_lock_acquire(&g_db_lock);
    e = g_schema_epoch;
    db_lock_release(&g_db_lock);
    return e;
}
static void schema_touch(void)
{
    db_lock_acquire(&g_db_lock);
    g_schema_epoch++;
    db_lock_release(&g_db_lock);
}

size_t db_open_count(void)
{
    size_t n;
    db_lock_acquire(&g_db_lock);
    n = g_open_count;
    db_lock_release(&g_db_lock);
    return n;
}
const char *db_sqlite_version(void) { return sqlite3_libversion(); }

static void conn_seterr(db_conn *c, const char *fmt, ...)
{
    va_list ap;
    if (!c) return;
    db_oplock_enter(&c->op);
    va_start(ap, fmt);
    vsnprintf(c->last_err, DB_ERRMSG_MAX, fmt, ap);
    va_end(ap);
    c->last_err[DB_ERRMSG_MAX - 1] = '\0';
    db_oplock_leave(&c->op);
}

static void conn_err_sqlite(db_conn *c, const char *what)
{
    const char *m = (c && c->db) ? sqlite3_errmsg(c->db) : "无连接";
    int code = (c && c->db) ? sqlite3_extended_errcode(c->db) : 0;
    conn_seterr(c, "%s：%s（SQLite 扩展码 %d）", what, m ? m : "未知错误", code);
}

static db_status rc_to_status(int rc)
{
    switch (rc & 0xff) {
    case SQLITE_OK:         return DB_OK;
    case SQLITE_ERROR:      return DB_E_SQL;
    case SQLITE_READONLY:   return DB_E_READONLY;
    case SQLITE_PERM:
    case SQLITE_AUTH:       return DB_E_PERM;
    case SQLITE_CONSTRAINT: return DB_E_SQL;
    case SQLITE_BUSY:
    case SQLITE_LOCKED:     return DB_E_SQL;
    case SQLITE_NOMEM:      return DB_E_NOMEM;
    case SQLITE_NOTADB:
    case SQLITE_CORRUPT:    return DB_E_SQL;
    case SQLITE_CANTOPEN:   return DB_E_PATH;
    case SQLITE_RANGE:      return DB_E_RANGE;
    default:                return DB_E_SQL;
    }
}

static db_status open_rc_to_status(int rc, const char *path)
{
    (void)path;
    switch (rc) {
    case SQLITE_CANTOPEN: return DB_E_PATH;
    case SQLITE_PERM:
    case SQLITE_AUTH:     return DB_E_PERM;
    case SQLITE_READONLY: return DB_E_READONLY;
    case SQLITE_NOTADB:   return DB_E_SQL;
    case SQLITE_NOMEM:    return DB_E_NOMEM;
    default:              return rc_to_status(rc);
    }
}

static int is_memory_spec(const char *s)
{
    return s && (strcmp(s, ":memory:") == 0 || strcmp(s, "mode=memory") == 0 ||
                 strncmp(s, "file::memory:", 13) == 0 || strcmp(s, ":mem:") == 0);
}

static db_status parse_mode(const char *mode, int *readonly, int *flags,
                            int *must_new, char *err, size_t cap)
{
    typedef struct { const char *alias; int group; } mode_alias;
    enum { MG_RO = 0, MG_RW, MG_CREATE, MG_NEW, MG_MEMORY, MG__N };
    static const mode_alias MODE_ALIASES[] = {
        {"readonly", MG_RO},    {"ro", MG_RO},    {"read_only", MG_RO},  {"read-only", MG_RO},
        {"readwrite", MG_RW},   {"rw", MG_RW},    {"read_write", MG_RW}, {"read-write", MG_RW},
        {"append", MG_RW},
        {"create", MG_CREATE},  {"newcreate", MG_CREATE},
        {"new", MG_NEW},        {"exclusive", MG_NEW}, {"create_only", MG_NEW},
        {"memory", MG_MEMORY},  {"mem", MG_MEMORY},    {"temp", MG_MEMORY},
    };
    static const char *MODE_GROUP_PRIMARY[MG__N] = {
        "readonly", "readwrite", "create", "new", "memory"
    };
    char m[32];
    size_t k;
    *readonly = 0; *must_new = 0;
    *flags = SQLITE_OPEN_URI | SQLITE_OPEN_FULLMUTEX;
    if (!mode || !*mode) { *flags |= SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE; return DB_OK; }
    str_lower(mode, m, sizeof m);
    for (k = 0; k < sizeof MODE_ALIASES / sizeof MODE_ALIASES[0]; k++) {
        if (strcmp(m, MODE_ALIASES[k].alias) != 0) continue;
        switch (MODE_ALIASES[k].group) {
        case MG_RO:     *readonly = 1; *flags |= SQLITE_OPEN_READONLY; return DB_OK;
        case MG_RW:     *flags |= SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE; return DB_OK;
        case MG_CREATE: *flags |= SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE; return DB_OK;
        case MG_NEW:    *flags |= SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE; *must_new = 1; return DB_OK;
        case MG_MEMORY: *flags |= SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE
                                 | SQLITE_OPEN_MEMORY; return DB_OK;
        }
    }
    seterr(err, cap, "未知的 mode '%s'。可用（语义组主词）：'%s'、'%s'、'%s'、'%s'、'%s'"
                     "（每组另有常用别名，如 ro/rw/mem/temp/exclusive）。",
           mode, MODE_GROUP_PRIMARY[MG_RO], MODE_GROUP_PRIMARY[MG_RW],
           MODE_GROUP_PRIMARY[MG_CREATE], MODE_GROUP_PRIMARY[MG_NEW], MODE_GROUP_PRIMARY[MG_MEMORY]);
    return DB_E_BADARG;
}

static int is_uri_spec(const char *s) { return s && !strncmp(s, "file:", 5) && s[5] != '\0'; }

db_conn *db_open(const char *dbfile, const char *mode, db_status *st,
                 char *err, size_t errcap)
{
    db_conn *c;
    sqlite3 *db = NULL;
    int rc, flags, readonly, must_new;
    db_status stt;
    char em[DB_ERRMSG_MAX];

    em[0] = '\0';
    stt = parse_mode(mode, &readonly, &flags, &must_new, em, sizeof em);
    if (stt != DB_OK) {
        if (err && errcap) snprintf(err, errcap, "%s", em);
        if (st) *st = stt;
        return NULL;
    }
    if (!dbfile) dbfile = ":memory:";

    c = (db_conn *)calloc(1, sizeof(db_conn));
    if (!c) { if (st) *st = DB_E_NOMEM; if (err && errcap) snprintf(err, errcap, "内存不足。"); return NULL; }
    c->readonly = readonly;
    c->txn_depth = 0;
    c->busy_ms = 5000;
    strncpy(c->mode, mode && *mode ? mode : "readwrite", sizeof c->mode - 1);
    c->mode[sizeof c->mode - 1] = '\0';
    str_lower(c->mode, c->mode, sizeof c->mode);

    if (readonly && !is_memory_spec(dbfile)) c->mode[0] = 'r';

    if (is_memory_spec(dbfile) || (flags & SQLITE_OPEN_MEMORY)) {
        c->is_memory = 1;
        snprintf(c->file, sizeof c->file, "%s", (flags & SQLITE_OPEN_MEMORY) ? ":memory:" : dbfile);
        snprintf(c->shown, sizeof c->shown, ":memory:（内存数据库）");
        dbfile = ":memory:";
    } else if (is_uri_spec(dbfile)) {
        size_t u;
        for (u = 0; dbfile[u]; u++) {
            if ((unsigned char)dbfile[u] < 0x20) {
                free(c); if (st) *st = DB_E_BADARG;
                if (err && errcap) snprintf(err, errcap, "URI 中含非法控制字符。");
                return NULL;
            }
        }
        snprintf(c->file, sizeof c->file, "%s", dbfile);
        snprintf(c->shown, sizeof c->shown, "%s", dbfile);
    } else {
        db_stat_t sb;
        char dir[DB_NAME_MAX * 2];
        size_t i, last = 0;
        if (!*dbfile) { free(c); if (st) *st = DB_E_BADARG; if (err && errcap) snprintf(err, errcap, "数据库文件路径不能为空字符串。"); return NULL; }
        for (i = 0; dbfile[i]; i++) {
            if ((unsigned char)dbfile[i] < 0x20) {
                free(c); if (st) *st = DB_E_BADARG;
                if (err && errcap) snprintf(err, errcap, "路径中含非法控制字符。");
                return NULL;
            }
            if (SEP_CH(dbfile[i])) last = i;
        }
        if (last && last + 1 < sizeof dir) {
            memcpy(dir, dbfile, last); dir[last] = '\0';
#ifdef _WIN32
#endif
            if (db_statf(dir, &sb) != 0) {
                free(c); if (st) *st = DB_E_PATH;
                if (err && errcap) snprintf(err, errcap, "路径非法或所在目录不存在：%s", dir);
                return NULL;
            }
        }
        if (db_statf(dbfile, &sb) == 0) {
            if (must_new) {
                free(c); if (st) *st = DB_E_EXISTS;
                if (err && errcap) snprintf(err, errcap, "文件已存在：%s（mode='new' 要求新建）", dbfile);
                return NULL;
            }
            if (S_ISDIR(sb.st_mode)) {
                free(c); if (st) *st = DB_E_PATH;
                if (err && errcap) snprintf(err, errcap, "该路径是目录而非文件：%s", dbfile);
                return NULL;
            }
            if (readonly && (db_accessf(dbfile, 4) != 0)) {
                free(c); if (st) *st = DB_E_PERM;
                if (err && errcap) snprintf(err, errcap, "权限不足，无法读取：%s", dbfile);
                return NULL;
            }
            if (!readonly && (sb.st_mode & DB_MODE_BIT_W) == 0) {
                free(c); if (st) *st = DB_E_PERM;
                if (err && errcap) snprintf(err, errcap, "权限不足，无法写入：%s", dbfile);
                return NULL;
            }
        } else {
            if (readonly) {
                free(c); if (st) *st = DB_E_NOTFOUND;
                if (err && errcap) snprintf(err, errcap, "数据库文件不存在：%s（mode='readonly' 不会创建文件）", dbfile);
                return NULL;
            }
        }
        snprintf(c->file, sizeof c->file, "%s", dbfile);
        db_abs_path(dbfile, c->shown, sizeof c->shown);
    }

    rc = sqlite3_open_v2(dbfile, &db, flags, NULL);
    if (rc != SQLITE_OK) {
        int code = rc;
        char msg[512];
        snprintf(msg, sizeof msg, "%s", db ? sqlite3_errmsg(db) : "无法打开数据库");
        if (db) sqlite3_close(db);
        free(c);
        if (st) *st = open_rc_to_status(code, dbfile);
        if (err && errcap) snprintf(err, errcap, "打开数据库失败：%s", msg);
        return NULL;
    }
    if (sqlite3_db_readonly(db, "main") == 1) {
        c->readonly = 1;
    }
    sqlite3_busy_timeout(db, (int)c->busy_ms);
    if (db_oplock_init(&c->op) != 0) {
        sqlite3_close(db); free(c);
        if (st) *st = DB_E_NOMEM;
        if (err && errcap) snprintf(err, errcap, "初始化连接锁失败（内存不足）。");
        return NULL;
    }
    c->db = db;
    c->refs = 1;
    db_lock_acquire(&g_db_lock);
    g_open_count++;
    db_lock_release(&g_db_lock);
    if (st) *st = DB_OK;
    return c;
}

static int valid(db_conn *c) { return c && !c->closed && c->db; }

static db_status db_close_impl(db_conn *c)
{
    db_status r;
    if (!c) return DB_E_BADARG;
    DB_OP_ENTER(c);
    if (c->closed) { DB_OP_LEAVE(c); return DB_E_CLOSED; }
    stmtc_free(c);
    sqlite3_close_v2(c->db);
    c->db = NULL;
    c->closed = 1;
    c->txn_depth = 0;
    c->txn_outer = 0;
    db_lock_acquire(&g_db_lock);
    if (g_open_count) g_open_count--;
    db_lock_release(&g_db_lock);
    r = DB_OK;
    DB_OP_LEAVE(c);
    return r;
}
db_status db_close(db_conn *c)
{
    if (!c) return DB_E_BADARG;
    return db_close_impl(c);
}

void db_conn_free(db_conn *c)
{
    if (!c) return;
    if (!c->closed) db_close_impl(c);
    if (c->refs != 0) return;
    db_oplock_destroy(&c->op);
    free(c);
}

db_conn *db_conn_acquire(db_conn *c)
{
    if (!c) return NULL;
    db_lock_acquire(&g_db_lock);
    if (c->dying || c->refs <= 0) { db_lock_release(&g_db_lock); return NULL; }
    c->refs++;
    db_lock_release(&g_db_lock);
    return c;
}

int db_conn_release(db_conn *c)
{
    int last;
    if (!c) return 0;
    db_lock_acquire(&g_db_lock);
    if (c->refs <= 0) { db_lock_release(&g_db_lock); return -1; }
    c->refs--;
    last = (c->refs == 0);
    if (last) c->dying = 1;
    db_lock_release(&g_db_lock);
    return last;
}

int db_isopen(const db_conn *c)
{
    int ok;
    if (!c) return 0;
    DB_OP_ENTER((db_conn *)c);
    ok = (c->closed || !c->db) ? 0 : 1;
    DB_OP_LEAVE((db_conn *)c);
    return ok;
}

const char *db_get_file(const db_conn *c) { return c ? c->shown : ""; }
const char *db_get_mode(const db_conn *c) { return c ? c->mode : ""; }
int  db_is_readonly(const db_conn *c) { return c ? c->readonly : 0; }
int  db_txn_depth(const db_conn *c) { return c ? c->txn_depth : 0; }
const char *db_last_error(const db_conn *c) { return c ? c->last_err : ""; }

void db_note_error(db_conn *c, db_status st, const char *msg)
{
    if (!c) return;
    db_oplock_enter(&c->op);
    c->last_code = st;
    if (msg && msg[0]) {
        snprintf(c->last_err, DB_ERRMSG_MAX, "%s", msg);
    }
    db_oplock_leave(&c->op);
}

db_status db_last_status(const db_conn *c) { return c ? c->last_code : DB_E_BADARG; }

void db_conn_snapshot(const db_conn *c, db_conninfo *out)
{
    db_conn *m;
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!c) return;
    _Static_assert(sizeof(((db_conn *)0)->shown) == sizeof(((db_conninfo *)0)->database), "shown size");
    _Static_assert(sizeof(((db_conn *)0)->mode) == sizeof(((db_conninfo *)0)->mode), "mode size");
    _Static_assert(sizeof(((db_conn *)0)->last_err) == sizeof(((db_conninfo *)0)->last_err), "last_err size");
    m = (db_conn *)c;
    DB_OP_ENTER(m);
    out->is_open    = (m->closed || !m->db) ? 0 : 1;
    out->readonly   = m->readonly;
    out->txn_depth  = m->txn_depth;
    out->last_code  = m->last_code;
    memcpy(out->database, m->shown, sizeof out->database);
    out->database[sizeof out->database - 1] = '\0';
    memcpy(out->mode, m->mode, sizeof out->mode);
    out->mode[sizeof out->mode - 1] = '\0';
    memcpy(out->last_err, m->last_err, sizeof out->last_err);
    out->last_err[sizeof out->last_err - 1] = '\0';
    DB_OP_LEAVE(m);
}

static void conn_record_status(db_conn *c, db_status st)
{
    if (c && st != DB_OK) c->last_code = st;
}

static db_status need_open(db_conn *c, db_result *out)
{
    if (!valid(c)) {
        if (out) { out->status = DB_E_CLOSED; seterr(out->errmsg, sizeof out->errmsg, "数据库连接已关闭或无效。"); }
        return DB_E_CLOSED;
    }
    return DB_OK;
}

static db_status need_writable(db_conn *c, db_result *out)
{
    db_status st = need_open(c, out);
    if (st != DB_OK) return st;
    if (c->readonly) {
        st = DB_E_READONLY;
        conn_seterr(c, "连接以只读方式打开，不能执行写操作。");
        if (out) { out->status = st; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
    }
    return st;
}



static db_status opt_num(const db_value *v, long long *out, const char *label,
                         char *err, size_t errcap)
{
    if (!v || v->kind == DB_COL_EMPTY) {
        seterr(err, errcap, "%s 需要一个数值，收到空值。", label);
        return DB_E_BADARG;
    }
    if (v->kind == DB_COL_INT64 || v->kind == DB_COL_LOGICAL) { *out = v->i64; return DB_OK; }
    if (v->kind == DB_COL_DOUBLE) {
        int ok = 0;
        int64_t n = db_d2i(v->f64, &ok);
        if (!ok) {
            seterr(err, errcap, "%s 的取值必须是整数，收到 %g（NaN/Inf/超出 int64/带小数都不收）。",
                   label, v->f64);
            return DB_E_BADARG;
        }
        *out = (long long)n;
        return DB_OK;
    }
    if (v->kind == DB_COL_TEXT && v->text) {
        char *end = NULL;
        const char *s = v->text;
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) { seterr(err, errcap, "%s 的取值是空串。", label); return DB_E_BADARG; }
        *out = strtoll(s, &end, 10);
        if (end == s) {
            seterr(err, errcap, "%s 的取值 '%s' 不是十进制整数。", label, v->text);
            return DB_E_BADARG;
        }
        while (*end == ' ' || *end == '\t') end++;
        if (*end) {
            seterr(err, errcap, "%s 的取值 '%s' 不是十进制整数（只接受纯数字）。", label, v->text);
            return DB_E_BADARG;
        }
        return DB_OK;
    }
    seterr(err, errcap, "%s 的取值种类不支持（要数值 0/1 或文本 'on'/'off'）。", label);
    return DB_E_BADARG;
}

static db_status opt_bool(const db_value *v, int *out, const char *label,
                          char *err, size_t errcap)
{
    char lk[24];
    *out = 0;
    if (!v) return DB_OK;
    if (v->kind == DB_COL_EMPTY) { *out = 1; return DB_OK; }
    if (v->kind == DB_COL_INT64 || v->kind == DB_COL_LOGICAL) { *out = (v->i64 != 0); return DB_OK; }
    if (v->kind == DB_COL_DOUBLE) {
        int ok = 0;
        int64_t n = db_d2i(v->f64, &ok);
        if (!ok) { seterr(err, errcap, "%s 的取值不是合法整数。", label); return DB_E_BADARG; }
        *out = (n != 0);
        return DB_OK;
    }
    if (v->kind == DB_COL_TEXT) {
        str_lower(v->text ? v->text : "", lk, sizeof lk);
        if (!strcmp(lk, "on") || !strcmp(lk, "true") || !strcmp(lk, "yes") || !strcmp(lk, "1")) { *out = 1; return DB_OK; }
        if (!strcmp(lk, "off") || !strcmp(lk, "false") || !strcmp(lk, "no") || !strcmp(lk, "0")) { *out = 0; return DB_OK; }
        seterr(err, errcap, "%s 只能是 0/1 或 'on'/'off'/'true'/'false'/'yes'/'no'，收到 '%s'。",
               label, v->text ? v->text : "");
        return DB_E_BADARG;
    }
    seterr(err, errcap, "%s 的取值种类不支持。", label);
    return DB_E_BADARG;
}

static db_status db_set_option_impl(db_conn *c, const char *key, const db_value *v,
                                    char *err, size_t errcap)
{
    char k[DB_KEY_MAX];
    db_status st = need_open(c, NULL);
    char sql[256];
    int rc;
    if (st != DB_OK) return st;
    if (!key) return DB_E_BADARG;
    str_lower(key, k, sizeof k);

    if (!strcmp(k, "busytimeout") || !strcmp(k, "busy_timeout") || !strcmp(k, "timeout")) {
        long long ms64 = 5000;
        int ms;
        if (v && v->kind != DB_COL_EMPTY) {
            if (opt_num(v, &ms64, "BusyTimeout", err, errcap) != DB_OK) return DB_E_BADARG;
        }
        if (ms64 < 0) ms64 = 0;
        if (ms64 > 2147483000LL) ms64 = 2147483000LL;
        ms = (int)ms64;
        c->busy_ms = (unsigned)ms;
        sqlite3_busy_timeout(c->db, ms);
        return DB_OK;
    }
    if (!strcmp(k, "foreignkeys") || !strcmp(k, "foreign_keys")) {
        int on = 0;
        if (opt_bool(v, &on, "ForeignKeys", err, errcap) != DB_OK) return DB_E_BADARG;
        if (c->txn_depth > 0) { seterr(err, errcap, "事务进行中不能切换外键约束。"); return DB_E_SQL; }
        snprintf(sql, sizeof sql, "PRAGMA foreign_keys=%s", on ? "ON" : "OFF");
        rc = sqlite3_exec(c->db, sql, 0, 0, NULL);
        if (rc != SQLITE_OK) { conn_err_sqlite(c, "设置 foreign_keys 失败"); seterr(err, errcap, "%s", c->last_err); return DB_E_SQL; }
        return DB_OK;
    }
    if (!strcmp(k, "journalmode") || !strcmp(k, "journal_mode")) {
        const char *m = (v && v->kind == DB_COL_TEXT && v->text) ? v->text : "WAL";
        char mm[16];
        str_lower(m, mm, sizeof mm);
        if (strcmp(mm, "wal") && strcmp(mm, "delete") && strcmp(mm, "memory") &&
            strcmp(mm, "truncate") && strcmp(mm, "persist") && strcmp(mm, "off")) {
            seterr(err, errcap, "journal 模式只能是 'wal'/'delete'/'memory'/'truncate'/'persist'/'off'。");
            return DB_E_BADARG;
        }
        snprintf(sql, sizeof sql, "PRAGMA journal_mode=%s", mm);
        if (sqlite3_exec(c->db, sql, 0, 0, NULL) != SQLITE_OK) {
            conn_err_sqlite(c, "设置 journal_mode 失败"); seterr(err, errcap, "%s", c->last_err); return DB_E_SQL;
        }
        return DB_OK;
    }
    if (!strcmp(k, "synchronous") || !strcmp(k, "sync")) {
        const char *m = (v && v->kind == DB_COL_TEXT && v->text) ? v->text : "NORMAL";
        char sm[16];
        str_lower(m, sm, sizeof sm);
        if (strcmp(sm, "off") && strcmp(sm, "normal") && strcmp(sm, "full") &&
            strcmp(sm, "extra")) {
            seterr(err, errcap, "synchronous 只能是 'off'/'normal'/'full'/'extra'。");
            return DB_E_BADARG;
        }
        snprintf(sql, sizeof sql, "PRAGMA synchronous=%s", sm);
        if (sqlite3_exec(c->db, sql, 0, 0, NULL) != SQLITE_OK) {
            conn_err_sqlite(c, "设置 synchronous 失败"); seterr(err, errcap, "%s", c->last_err); return DB_E_SQL;
        }
        return DB_OK;
    }
    if (!strcmp(k, "cachesize") || !strcmp(k, "cache_size")) {
        long long n = -2000;
        if (v && v->kind != DB_COL_EMPTY) {
            if (opt_num(v, &n, "CacheSize", err, errcap) != DB_OK) return DB_E_BADARG;
        }
        if (n < -2147483647LL || n > 2147483647LL) {
            seterr(err, errcap, "CacheSize 的取值必须在 [-2147483647, 2147483647] 页之内，收到 %lld。", n);
            return DB_E_BADARG;
        }
        snprintf(sql, sizeof sql, "PRAGMA cache_size=%lld", n);
        if (sqlite3_exec(c->db, sql, 0, 0, NULL) != SQLITE_OK) {
            conn_err_sqlite(c, "设置 cache_size 失败"); seterr(err, errcap, "%s", c->last_err); return DB_E_SQL;
        }
        return DB_OK;
    }
    if (!strcmp(k, "casesensitivelike") || !strcmp(k, "casesensitive_like")) {
        int on = 0;
        if (opt_bool(v, &on, "CaseSensitiveLike", err, errcap) != DB_OK) return DB_E_BADARG;
        snprintf(sql, sizeof sql, "PRAGMA case_sensitive_like=%s", on ? "ON" : "OFF");
        if (sqlite3_exec(c->db, sql, 0, 0, NULL) != SQLITE_OK) {
            conn_err_sqlite(c, "设置 case_sensitive_like 失败"); seterr(err, errcap, "%s", c->last_err); return DB_E_SQL;
        }
        return DB_OK;
    }
    if (!strcmp(k, "stmtcache") || !strcmp(k, "stmt_cache")) {
        long long n = 0;
        if (v && v->kind != DB_COL_EMPTY) {
            if (opt_num(v, &n, "StmtCache", err, errcap) != DB_OK) return DB_E_BADARG;
        }
        if (n < 0) n = 0;
        if (n > DB_STMT_CACHE_SLOTS) n = DB_STMT_CACHE_SLOTS;
        c->stmtc_on = (int)n;
        if (!c->stmtc_on) stmtc_free(c);
        return DB_OK;
    }
    seterr(err, errcap, "不支持的配置项 '%s'。可用：BusyTimeout（别名 Timeout）、ForeignKeys、JournalMode、Synchronous、CacheSize、CaseSensitiveLike、StmtCache。", key);
    return DB_E_NOTSUP;
}

static db_status db_get_option_impl(db_conn *c, const char *key, db_value *out, char *err, size_t errcap)
{
    char k[DB_KEY_MAX], sql[128];
    db_status st = need_open(c, NULL);
    sqlite3_stmt *ps = NULL;
    if (st != DB_OK) return st;
    if (!key || !out) return DB_E_BADARG;
    str_lower(key, k, sizeof k);
    db_value_set_null(out);
    if (!strcmp(k, "busytimeout") || !strcmp(k, "busy_timeout") || !strcmp(k, "timeout")) {
        db_value_set_int(out, (int64_t)c->busy_ms); return DB_OK;
    }
    if (!strcmp(k, "journalmode") || !strcmp(k, "journal_mode")) snprintf(sql, sizeof sql, "PRAGMA journal_mode");
    else if (!strcmp(k, "foreignkeys") || !strcmp(k, "foreign_keys")) snprintf(sql, sizeof sql, "PRAGMA foreign_keys");
    else if (!strcmp(k, "synchronous") || !strcmp(k, "sync")) snprintf(sql, sizeof sql, "PRAGMA synchronous");
    else if (!strcmp(k, "cachesize") || !strcmp(k, "cache_size")) snprintf(sql, sizeof sql, "PRAGMA cache_size");
    else if (!strcmp(k, "stmtcache")) {
        db_value_set_int(out, (int64_t)c->stmtc_on); return DB_OK;
    }
    else if (!strcmp(k, "stmtcachehits")) {
        db_value_set_int(out, (int64_t)c->stmtc_hits); return DB_OK;
    }
    else if (!strcmp(k, "stmtcachemiss")) {
        db_value_set_int(out, (int64_t)c->stmtc_miss); return DB_OK;
    }
    else if (!strcmp(k, "stmtcachedropped")) {
        db_value_set_int(out, (int64_t)c->stmtc_dropped); return DB_OK;
    }
    else if (!strcmp(k, "encoding")) snprintf(sql, sizeof sql, "PRAGMA encoding");
    else { seterr(err, errcap, "不支持的配置项 '%s'。", key); return DB_E_NOTSUP; }
    if (sqlite3_prepare_v2(c->db, sql, -1, &ps, NULL) != SQLITE_OK) {
        conn_err_sqlite(c, "读取配置失败"); seterr(err, errcap, "%s", c->last_err); return DB_E_SQL;
    }
    {
        int src = sqlite3_step(ps);
        if (src == SQLITE_ROW) {
            if (sqlite3_column_type(ps, 0) == SQLITE_INTEGER) db_value_set_int(out, sqlite3_column_int64(ps, 0));
            else {
                const char *s = (const char *)sqlite3_column_text(ps, 0);
                snprintf(c->opt_text, sizeof c->opt_text, "%s", s ? s : "");
                db_value_set_text(out, c->opt_text);
            }
            sqlite3_finalize(ps);
            return DB_OK;
        }
        sqlite3_finalize(ps);
        if (src == SQLITE_DONE) {
            seterr(err, errcap, "配置项 '%s' 没有返回读数（PRAGMA 行为与预期不符）。", key);
            return DB_E_SQL;
        }
        conn_err_sqlite(c, "读取配置失败");
        seterr(err, errcap, "%s", c->last_err);
        return DB_E_SQL;
    }
}


static db_status bind_all(db_conn *c, sqlite3_stmt *ps, const db_value *p, size_t np)
{
    size_t i;
    int want = sqlite3_bind_parameter_count(ps);
    if (np > (size_t)want) {
        conn_seterr(c, "参数过多：该 SQL 只有 %d 个占位符，却给了 %u 个参数。", want, (unsigned)np);
        return DB_E_BADARG;
    }
    if (np < (size_t)want) {
        conn_seterr(c, "参数不足：该 SQL 有 %d 个占位符，只给了 %u 个参数。", want, (unsigned)np);
        return DB_E_BADARG;
    }
    for (i = 0; i < np; i++) {
        int idx = (int)i + 1;
        int rc = SQLITE_OK;
        const db_value *v = &p[i];
        switch (v->kind) {
        case DB_COL_EMPTY:  rc = sqlite3_bind_null(ps, idx); break;
        case DB_COL_INT64:
        case DB_COL_LOGICAL:rc = sqlite3_bind_int64(ps, idx, v->i64); break;
        case DB_COL_DATETIME:
        case DB_COL_DOUBLE: rc = sqlite3_bind_double(ps, idx, v->f64); break;
        case DB_COL_TEXT:
            rc = sqlite3_bind_text(ps, idx, v->text ? v->text : "",
                                   v->text ? (int)strlen(v->text) : 0, SQLITE_TRANSIENT); break;
        case DB_COL_BLOB:
            if (v->olen > (size_t)2147483647U) {
                conn_seterr(c, "第 %u 个参数是 %u 字节的二进制块，超过单个绑定可表示的 2147483647 字节上限。",
                            (unsigned)(i + 1), (unsigned)v->olen);
                return DB_E_BADARG;
            }
            rc = sqlite3_bind_blob(ps, idx, v->obj, (int)v->olen, SQLITE_TRANSIENT); break;
        default: conn_seterr(c, "第 %u 个参数种类不支持。", (unsigned)(i + 1)); return DB_E_BADARG;
        }
        if (rc != SQLITE_OK) { conn_err_sqlite(c, "参数绑定失败"); return DB_E_SQL; }
    }
    return DB_OK;
}

static db_status exec_simple(db_conn *c, const char *sql)
{
    char *emsg = NULL;
    int rc = sqlite3_exec(c->db, sql, NULL, NULL, &emsg);
    if (rc != SQLITE_OK) {
        conn_seterr(c, "%s（失败语句开头：%.60s）", emsg ? emsg : "未知原因", sql ? sql : "");
        sqlite3_free(emsg);
        return DB_E_SQL;
    }
    sqlite3_free(emsg);
    schema_touch();
    return DB_OK;
}


static sqlite3_stmt *stmtc_take(db_conn *c, const char *sql, size_t *hit_out)
{
    int i;
    long long now = schema_epoch_now();
    for (i = 0; i < DB_STMT_CACHE_SLOTS; i++) {
        if (!c->stmtc[i].st) continue;
        if (c->stmtc[i].epoch != now) {
            sqlite3_finalize(c->stmtc[i].st);
            free(c->stmtc[i].sql);
            c->stmtc[i].st = NULL; c->stmtc[i].sql = NULL;
            c->stmtc_n--;
            continue;
        }
    }
    for (i = 0; i < DB_STMT_CACHE_SLOTS; i++) {
        if (!c->stmtc[i].st) continue;
        if (strcmp(c->stmtc[i].sql, sql) != 0) continue;
        {
            sqlite3_stmt *st = c->stmtc[i].st;
            free(c->stmtc[i].sql);
            c->stmtc[i].st = NULL; c->stmtc[i].sql = NULL;
            c->stmtc_n--;
            *hit_out = 1;
            return st;
        }
    }
    *hit_out = 0;
    return NULL;
}

static void stmtc_put(db_conn *c, const char *sql, sqlite3_stmt *st)
{
    int i, slot = -1;
    char *dup;
    for (i = 0; i < DB_STMT_CACHE_SLOTS && i < c->stmtc_on; i++) {
        if (!c->stmtc[i].st) { slot = i; break; }
    }
    if (slot < 0) {
        long long best = -1;
        for (i = 0; i < c->stmtc_on && i < DB_STMT_CACHE_SLOTS; i++) {
            if (best < 0 || c->stmtc[i].seq < best) { best = c->stmtc[i].seq; slot = i; }
        }
        if (slot < 0) { sqlite3_finalize(st); return; }
        sqlite3_finalize(c->stmtc[slot].st);
        free(c->stmtc[slot].sql);
        c->stmtc[slot].st = NULL; c->stmtc[slot].sql = NULL;
        c->stmtc_n--;
    }
    dup = xstrdup(sql);
    if (!dup) { sqlite3_finalize(st); return; }
    c->stmtc[slot].st = st;
    c->stmtc[slot].sql = dup;
    c->stmtc[slot].seq = ++c->stmtc_seq;
    c->stmtc[slot].epoch = schema_epoch_now();
    c->stmtc_n++;
}

static void stmtc_ret(db_conn *c, const char *sql, sqlite3_stmt *ps)
{
    if (!ps) return;
    if (!c->stmtc_on || !sql || !*sql) { sqlite3_finalize(ps); return; }
    if (!sqlite3_stmt_readonly(ps)) {
        schema_touch();
        sqlite3_finalize(ps); return;
    }
    if (sqlite3_reset(ps) != SQLITE_OK || sqlite3_clear_bindings(ps) != SQLITE_OK) {
        c->stmtc_dropped++;
        sqlite3_finalize(ps);
        return;
    }
    stmtc_put(c, sql, ps);
}

static void stmtc_free(db_conn *c)
{
    int i;
    if (!c) return;
    for (i = 0; i < DB_STMT_CACHE_SLOTS; i++) {
        if (c->stmtc[i].st) sqlite3_finalize(c->stmtc[i].st);
        free(c->stmtc[i].sql);
        c->stmtc[i].st = NULL; c->stmtc[i].sql = NULL; c->stmtc[i].seq = 0;
    }
    c->stmtc_n = 0;
}

void db_stmt_cache_stats(const db_conn *c, size_t *hits, size_t *miss,
                         size_t *dropped, int *enabled)
{
    if (hits)     *hits     = c ? c->stmtc_hits     : 0;
    if (miss)     *miss     = c ? c->stmtc_miss     : 0;
    if (dropped)  *dropped  = c ? c->stmtc_dropped  : 0;
    if (enabled)  *enabled  = c ? c->stmtc_on       : 0;
}

static db_status query_fill_meta(sqlite3_stmt *ps, size_t ncols,
                                 const char **names, const char **decls, db_kind *kinds)
{
    size_t i;
    for (i = 0; i < ncols; i++) {
        const char *nm = sqlite3_column_name(ps, i);
        const char *dt = (const char *)sqlite3_column_decltype(ps, i);
        char norm[DB_TYPE_MAX];
        names[i] = nm ? nm : "?column?";
        if (dt) { db_normalize_decltype(norm, sizeof norm, (const char *)dt); decls[i] = xstrdup(norm); }
        else decls[i] = xstrdup("");
        if (!decls[i]) {
            size_t j;
            for (j = 0; j < (size_t)ncols; j++) if (decls[j]) free((void *)decls[j]);
            free((void *)names); free((void *)decls); free(kinds);
            return DB_E_NOMEM;
        }
        kinds[i] = kind_from_decl((const char *)dt);
    }
    return DB_OK;
}

#define QM_FREE(dcols, dkind, n) do {                                                 \
        int qm_i_;                                                                    \
        if ((dcols) != NULL) {                                                        \
            for (qm_i_ = 0; qm_i_ < (int)(n); qm_i_++) free((void *)(dcols)[qm_i_]); \
            free((void *)(dcols));                                                    \
        }                                                                             \
        free((void *)(dkind));                                                        \
    } while (0)

static db_status query_prepare_single(db_conn *c, const char *sql, sqlite3_stmt **ps_out,
                                      db_result *out)
{
    sqlite3_stmt *ps = NULL;
    const char *tail = NULL;
    size_t hit = 0;
    int rc;
    if (c->stmtc_on) ps = stmtc_take(c, sql, &hit);
    if (hit) {
        c->stmtc_hits++;
        rc = sqlite3_reset(ps);
        if (rc == SQLITE_OK) rc = sqlite3_clear_bindings(ps);
        if (rc != SQLITE_OK) {
            c->stmtc_dropped++;
            sqlite3_finalize(ps); ps = NULL; hit = 0;
        }
    }
    if (!hit) {
        if (c->stmtc_on) c->stmtc_miss++;
        rc = sqlite3_prepare_v2(c->db, sql, -1, &ps, &tail);
        if (rc != SQLITE_OK) {
            conn_err_sqlite(c, "SQL 语法错误");
            if (out) { out->status = DB_E_SQL; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
            return DB_E_SQL;
        }
    }
    if (tail && *tail) {
        while (*tail && isspace((unsigned char)*tail)) tail++;
        if (*tail) {
            sqlite3_finalize(ps);
            conn_seterr(c, "fetch 只接受单条语句，检测到后续语句：\"%.40s...\"，请改用 execute。", tail);
            if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
            return DB_E_BADARG;
        }
    }
    *ps_out = ps;
    return DB_OK;
}

static db_status db_query_impl(db_conn *c, const char *sql, const db_value *params, size_t nparams,
                               size_t maxrows, db_result *out)
{
    sqlite3_stmt *ps = NULL;
    builder b;
    db_status st;
    int rc, ncols, i;
    const char **names = NULL, **decls = NULL;
    db_kind *kinds = NULL;
    db_result sink;

    if (!out) { memset(&sink, 0, sizeof sink); out = &sink; }
    memset(out, 0, sizeof *out);
    st = need_open(c, out);
    if (st != DB_OK) return st;
    if (!sql || !*sql) {
        conn_seterr(c, "SQL 语句不能为空。");
        if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_BADARG;
    }
    st = query_prepare_single(c, sql, &ps, out);
    if (st != DB_OK) return st;
    ncols = sqlite3_column_count(ps);
    if (ncols <= 0) {
        stmtc_ret(c, sql, ps);
        conn_seterr(c, "该 SQL 不返回结果集。若为 INSERT/UPDATE/DELETE，请改用 execute 或 sqlwrite。");
        if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_BADARG;
    }
    names = (const char **)calloc((size_t)ncols, sizeof(char *));
    decls = (const char **)calloc((size_t)ncols, sizeof(char *));
    kinds = (db_kind *)calloc((size_t)ncols, sizeof(db_kind));
    if (!names || !decls || !kinds) {
        free((void *)names); free((void *)decls); free(kinds);
        stmtc_ret(c, sql, ps); if (out) { out->status = DB_E_NOMEM; seterr(out->errmsg, sizeof out->errmsg, "内存不足。"); }
        return DB_E_NOMEM;
    }
    if (query_fill_meta(ps, (size_t)ncols, names, decls, kinds) != DB_OK) {
        stmtc_ret(c, sql, ps);
        if (out) { out->status = DB_E_NOMEM; seterr(out->errmsg, sizeof out->errmsg, "内存不足。"); }
        return DB_E_NOMEM;
    }
    st = bind_all(c, ps, params, nparams);
    if (st != DB_OK) {
        free((void *)names); QM_FREE(decls, kinds, (int)ncols); stmtc_ret(c, sql, ps);
        if (out) { out->status = st; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return st;
    }
    if (out) {
        st = bl_init(&b, out, (size_t)ncols, names, decls, kinds, maxrows);
        if (st != DB_OK) {
            free((void *)names); QM_FREE(decls, kinds, (int)ncols); stmtc_ret(c, sql, ps);
            out->status = st; seterr(out->errmsg, sizeof out->errmsg, "构建结果集时内存不足。");
            db_result_drop_data(out);
            return st;
        }
    }
    while ((rc = sqlite3_step(ps)) == SQLITE_ROW) {
        if (sqlite3_column_count(ps) != ncols) {
            bl_release(&b);
            free((void *)names); QM_FREE(decls, kinds, (int)ncols);
            sqlite3_finalize(ps);
            conn_seterr(c, "该语句在本次执行中被重新编译（表结构在别处变了），"
                           "本次结果已放弃，请重试这一条查询。");
            out->status = DB_E_SCHEMA; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err);
            db_result_drop_data(out);
            return DB_E_SCHEMA;
        }
        if (maxrows && b.nrows >= maxrows) { b.truncated = 1; break; }
        for (i = 0; i < ncols; i++) {
            int t = sqlite3_column_type(ps, i);
            db_status pst = DB_OK;
            if (t == SQLITE_NULL) pst = bl_put_null(&b, (size_t)i);
            else if (t == SQLITE_INTEGER) pst = bl_put_int(&b, (size_t)i, sqlite3_column_int64(ps, i));
            else if (t == SQLITE_FLOAT) pst = bl_put_double(&b, (size_t)i, sqlite3_column_double(ps, i));
            else if (t == SQLITE_BLOB) pst = bl_put_text(&b, (size_t)i,
                                    (const char *)sqlite3_column_blob(ps, i),
                                    (size_t)sqlite3_column_bytes(ps, i), 1);
            else pst = bl_put_text(&b, (size_t)i, (const char *)sqlite3_column_text(ps, i),
                                   (size_t)sqlite3_column_bytes(ps, i), 0);
            if (pst != DB_OK) {
                bl_release(&b);
                free((void *)names); stmtc_ret(c, sql, ps);
                QM_FREE(decls, kinds, (int)ncols);
                out->status = pst; seterr(out->errmsg, sizeof out->errmsg, "结果集内存不足。");
                db_result_drop_data(out);
                return pst;
            }
        }
        b.nrows = b.r->cols[0].n;
    }
    free((void *)names);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        db_status rst = rc_to_status(rc);
        bl_release(&b); stmtc_ret(c, sql, ps);
        conn_err_sqlite(c, "查询执行失败");
        out->status = rst; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err);
        QM_FREE(decls, kinds, (int)ncols);
        db_result_drop_data(out);
        return rst;
    }
    stmtc_ret(c, sql, ps);
    QM_FREE(decls, kinds, (int)ncols);
    if (out) {
        bl_release(&b);
        out->truncated = b.truncated;
        out->is_query = 1;
        out->status = DB_OK;
        out->last_rowid = sqlite3_last_insert_rowid(c->db);
    }
    if (out == &sink) db_result_clear(out);
    return DB_OK;
}

static db_status db_execute_impl(db_conn *c, const char *sql, const db_value *params, size_t nparams,
                                 int64_t *rows_changed, int64_t *last_rowid, db_result *out)
{
    const char *tail, *cur;
    int nstmt = 0;
    int64_t changed = 0;
    db_status st = need_writable(c, NULL);

    if (out) memset(out, 0, sizeof *out);

    if (st != DB_OK) {
        if (out) { out->status = st; seterr(out->errmsg, sizeof out->errmsg, "%s", db_last_error(c)); }
        return st;
    }
    if (rows_changed) *rows_changed = 0;
    if (last_rowid) *last_rowid = 0;
    if (!sql || !*sql) {
        conn_seterr(c, "SQL 语句不能为空。");
        if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_BADARG;
    }
    for (cur = tail = sql; ; cur = tail) {
        sqlite3_stmt *ps = NULL;
        int rc;
        while (cur && *cur && isspace((unsigned char)*cur)) cur++;
        if (!cur || !*cur) break;
        rc = sqlite3_prepare_v2(c->db, cur, -1, &ps, &tail);
        if (rc != SQLITE_OK) {
            if (rc == SQLITE_READONLY || rc == SQLITE_PERM) {
                conn_seterr(c, "连接是只读的，该语句需要写入：%s", sqlite3_errmsg(c->db));
                st = DB_E_READONLY;
                goto done;
            }
            conn_err_sqlite(c, "SQL 语法错误");
            st = DB_E_SQL;
            goto done;
        }
        if (!ps) {
            if (!tail || !*tail) break;
            continue;
        }
        if (sqlite3_db_readonly(c->db, "main") || c->readonly) {
            if (!sqlite3_stmt_readonly(ps)) {
                sqlite3_finalize(ps);
                conn_seterr(c, "连接以只读方式打开，拒绝执行写语句。");
                st = DB_E_READONLY; goto done;
            }
        }
        st = bind_all(c, ps, params, nparams);
        if (st != DB_OK) { sqlite3_finalize(ps); goto done; }
        while ((rc = sqlite3_step(ps)) == SQLITE_ROW) { }
        if (rc != SQLITE_DONE) {
            sqlite3_finalize(ps);
            conn_err_sqlite(c, "语句执行失败");
            st = rc_to_status(rc); goto done;
        }
        if (!sqlite3_stmt_readonly(ps)) { changed += sqlite3_changes64(c->db); schema_touch(); }
        nstmt++;
        sqlite3_finalize(ps);
        if (!tail || !*tail) break;
    }
    c->last_rowid = sqlite3_last_insert_rowid(c->db);
    if (rows_changed) *rows_changed = changed;
    if (last_rowid) *last_rowid = c->last_rowid;
    st = DB_OK;
done:
    if (out) {
        out->status = st;
        out->is_query = 0;
        out->rows_changed = changed;
        out->last_rowid = sqlite3_last_insert_rowid(c->db);
        out->nstmt = nstmt;
        if (st != DB_OK) seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err);
    }
    return st;
}

static db_status db_read_table_impl(db_conn *c, const char *table, const char *const *cols,
                                    size_t ncols, const db_value *params, size_t nparams,
                                    size_t maxrows, db_result *out);
#define WT_FAIL_FREE(code) do { free(tgt); free(tgbuf); free(pool); free(exi); WT_FAIL(code); } while (0)

static db_status table_col_names(db_conn *c, const char *table, char ***out_names,
                                 size_t *out_n, char **pool);

static db_status wt_resolve_targets(db_conn *c, const char *table, const db_table *data,
                                    size_t ncols, int exists,
                                    const char ***tgt_out, char **tgbuf_out,
                                    char ***exi_out, size_t *nexi_out, char **pool_out,
                                    db_result *out)
{
    const char **tgt = (const char **)calloc(ncols ? ncols : 1, sizeof(char *));
    char *tgbuf = (char *)calloc(ncols ? ncols : 1, DB_NAME_MAX);
    char **exi = NULL;
    size_t nexi = 0;
    char *pool = NULL;
    size_t i;
    *tgt_out = NULL; *tgbuf_out = NULL; *exi_out = NULL; *nexi_out = 0; *pool_out = NULL;
    if (!tgt || !tgbuf) { free(tgt); free(tgbuf); return DB_E_NOMEM; }
    if (exists && table_col_names(c, table, &exi, &nexi, &pool) != DB_OK) { exi = NULL; nexi = 0; }
    for (i = 0; i < ncols; i++) {
        size_t j;
        int hit = -1;
        for (j = 0; nexi && j < nexi; j++) if (ci_eq(exi[j], data->cols[i].name)) { hit = (int)j; break; }
        if (hit >= 0) snprintf(tgbuf + i * DB_NAME_MAX, DB_NAME_MAX, "%s", exi[hit]);
        else if (nexi == ncols && data->positional_ok) snprintf(tgbuf + i * DB_NAME_MAX, DB_NAME_MAX, "%s", exi[i]);
        else {
            char em[DB_ERRMSG_MAX];
            if (nexi == ncols)
                snprintf(em, sizeof em, "目标表没有名为 '%s' 的列（表有 %u 列，数据有 %u 列，列数一致但列名全部不匹配，不做按位置写入）。",
                         data->cols[i].name, (unsigned)nexi, (unsigned)ncols);
            else
                snprintf(em, sizeof em, "目标表没有名为 '%s' 的列，且列数与表结构不一致（表有 %u 列，数据有 %u 列）。",
                         data->cols[i].name, (unsigned)nexi, (unsigned)ncols);
            conn_seterr(c, "%s", em);
            if (out) { out->status = DB_E_SCHEMA; seterr(out->errmsg, sizeof out->errmsg, "%s", em); }
            free(tgt); free(tgbuf); free(pool); free(exi);
            return DB_E_SCHEMA;
        }
        tgt[i] = tgbuf + i * DB_NAME_MAX;
    }
    *tgt_out = tgt; *tgbuf_out = tgbuf; *exi_out = exi; *nexi_out = nexi; *pool_out = pool;
    return DB_OK;
}

static db_status db_write_table_impl(db_conn *c, const char *table, const db_table *data,
                                     db_if_exists if_exists, int truncate_first,
                                     int64_t *written, db_result *out);
db_status db_query(db_conn *c, const char *sql, const db_value *params, size_t nparams,
                   size_t maxrows, db_result *out)
{
    db_status st;
    if (!c) return DB_E_CLOSED;
    DB_OP_ENTER(c);
    st = db_query_impl(c, sql, params, nparams, maxrows, out);
    conn_record_status(c, st);
    DB_OP_LEAVE(c);
    return st;
}
db_status db_execute(db_conn *c, const char *sql, const db_value *params, size_t nparams,
                     int64_t *rows_changed, int64_t *last_rowid, db_result *out)
{
    db_status st;
    if (!c) return DB_E_CLOSED;
    DB_OP_ENTER(c);
    st = db_execute_impl(c, sql, params, nparams, rows_changed, last_rowid, out);
    conn_record_status(c, st);
    DB_OP_LEAVE(c);
    return st;
}
db_status db_read_table(db_conn *c, const char *table, const char *const *cols, size_t ncols,
                        const db_value *params, size_t nparams, size_t maxrows, db_result *out)
{
    db_status st;
    if (!c) return DB_E_CLOSED;
    DB_OP_ENTER(c);
    st = db_read_table_impl(c, table, cols, ncols, params, nparams, maxrows, out);
    conn_record_status(c, st);
    DB_OP_LEAVE(c);
    return st;
}
db_status db_write_table(db_conn *c, const char *table, const db_table *data,
                         db_if_exists if_exists, int truncate_first,
                         int64_t *written, db_result *out)
{
    db_status st;
    if (!c) return DB_E_CLOSED;
    DB_OP_ENTER(c);
    st = db_write_table_impl(c, table, data, if_exists, truncate_first, written, out);
    conn_record_status(c, st);
    DB_OP_LEAVE(c);
    return st;
}
db_status db_set_option(db_conn *c, const char *key, const db_value *v,
                        char *err, size_t errcap)
{
    db_status st;
    if (!c) return DB_E_BADARG;
    DB_OP_ENTER(c);
    st = db_set_option_impl(c, key, v, err, errcap);
    if (st != DB_OK && err && err[0]) conn_seterr(c, "%s", err);
    conn_record_status(c, st);
    DB_OP_LEAVE(c);
    return st;
}
db_status db_get_option(db_conn *c, const char *key, db_value *out, char *err, size_t errcap)
{
    db_status st;
    if (!c) return DB_E_BADARG;
    DB_OP_ENTER(c);
    st = db_get_option_impl(c, key, out, err, errcap);
    if (st != DB_OK && err && err[0]) conn_seterr(c, "%s", err);
    conn_record_status(c, st);
    DB_OP_LEAVE(c);
    return st;
}


int db_table_exists(db_conn *c, const char *table)
{
    sqlite3_stmt *ps = NULL;
    int exists = 0;
    if (!valid(c) || !ident_ok(table)) return 0;
    if (sqlite3_prepare_v2(c->db,
            "SELECT 1 FROM sqlite_master WHERE type IN ('table','view') AND name=?1 LIMIT 1",
            -1, &ps, NULL) == SQLITE_OK) {
        sqlite3_bind_text(ps, 1, table, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(ps) == SQLITE_ROW) exists = 1;
    }
    sqlite3_finalize(ps);
    return exists;
}

static db_status table_cols(db_conn *c, const char *table, db_result *out)
{
    db_status st;
    char sql[DB_NAME_MAX * 2 + 64], q[DB_NAME_MAX * 2 + 8];
    if (!ident_ok(table)) return DB_E_BADARG;
    db_quote_ident(q, sizeof q, table);
    snprintf(sql, sizeof sql, "PRAGMA table_info(%s)", q);
    st = db_query(c, sql, NULL, 0, 0, out);
    return st;
}

db_status db_list_tables(db_conn *c, db_result *out)
{
    return db_query(c, "SELECT name, type FROM sqlite_master "
                       "WHERE type IN ('table','view') AND name NOT LIKE 'sqlite_%' "
                       "ORDER BY type, name", NULL, 0, 0, out);
}

db_status db_list_columns(db_conn *c, const char *table, db_result *out)
{
    db_status st;
    if (!valid(c)) return DB_E_CLOSED;
    if (!ident_ok(table)) { conn_seterr(c, "表名不能为空或含控制字符。"); return DB_E_BADARG; }
    if (!db_table_exists(c, table)) {
        conn_seterr(c, "表 '%s' 不存在。", table);
        if (out) { out->status = DB_E_NOTABLE; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_NOTABLE;
    }
    st = table_cols(c, table, out);
    return st;
}

static db_status table_col_names(db_conn *c, const char *table, char ***out_names,
                                 size_t *out_n, char **pool);

static void too_long(db_conn *c, db_result *out, const char *table)
{
    conn_seterr(c, "表 '%s' 的列名总长超出本引擎单条 SQL 的拼装上限（%d 字节），"
                   "请减少一次读入的列数或缩短列名。", table ? table : "?", 4096);
    if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
}

static db_status db_read_table_impl(db_conn *c, const char *table, const char *const *cols, size_t ncols,
                                    const db_value *params, size_t nparams, size_t maxrows, db_result *out)
{
    char sql[4096];
    size_t o = 0, i;
    char q[DB_NAME_MAX * 2 + 8];
    char **have = NULL; size_t nhave = 0; char *hpool = NULL;
    db_status st;
    if (out) memset(out, 0, sizeof *out);
    st = need_open(c, out);
    if (st != DB_OK) return st;
    if (!ident_ok(table)) {
        conn_seterr(c, "表名必须是 1..%d 个字符且不含控制字符。", DB_NAME_MAX - 1);
        if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_BADARG;
    }
    if (!db_table_exists(c, table)) {
        conn_seterr(c, "表 '%s' 不存在。用 sqltables(conn) 查看现有表。", table);
        if (out) { out->status = DB_E_NOTABLE; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_NOTABLE;
    }
    db_quote_ident(q, sizeof q, table);
    if (sq_cat(sql, sizeof sql, &o, "SELECT ") != 0) { too_long(c, out, table); return DB_E_BADARG; }
    if (cols && ncols) {
        if (table_col_names(c, table, &have, &nhave, &hpool) != DB_OK || nhave == 0) {
            conn_seterr(c, "读取表 '%s' 的列信息失败。", table);
            if (out) { out->status = DB_E_SQL; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
            return DB_E_SQL;
        }
        for (i = 0; i < ncols; i++) {
            char qc[DB_NAME_MAX * 2 + 8];
            size_t h;
            int found = 0;
            if (!ident_ok(cols[i])) { free(have); free(hpool); conn_seterr(c, "列名 '%s' 非法。", cols[i] ? cols[i] : "(空)"); return DB_E_BADARG; }
            for (h = 0; h < nhave; h++) if (ci_eq(have[h], cols[i])) { found = 1; break; }
            if (!found) {
                char em[DB_ERRMSG_MAX];
                snprintf(em, sizeof em,
                         "表 '%s' 没有名为 '%s' 的列（现有列见 sqlcolumns(conn, '%s')）。",
                         table, cols[i], table);
                conn_seterr(c, "%s", em);
                if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", em); }
                free(have); free(hpool);
                return DB_E_BADARG;
            }

            if (db_quote_ident(qc, sizeof qc, cols[i]) < 0) {
                free(have); free(hpool); conn_seterr(c, "列名 '%s' 过长，无法安全加引号。", cols[i]);
                if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
                return DB_E_BADARG;
            }
            if (sq_cat(sql, sizeof sql, &o, "%s%s", i ? ", " : "", qc) != 0) {
                free(have); free(hpool); too_long(c, out, table); return DB_E_BADARG;
            }
        }
    } else if (sq_cat(sql, sizeof sql, &o, "*") != 0) { too_long(c, out, table); return DB_E_BADARG; }
    if (sq_cat(sql, sizeof sql, &o, " FROM %s", q) != 0) {
        free(have); free(hpool); too_long(c, out, table); return DB_E_BADARG;
    }
    free(have); free(hpool);
    return db_query_impl(c, sql, params, nparams, maxrows, out);
}

static const char *sqltype_for(db_kind k)
{
    switch (k) {
    case DB_COL_INT64: case DB_COL_LOGICAL: return "INTEGER";
    case DB_COL_DOUBLE: case DB_COL_DATETIME: return "REAL";
    case DB_COL_BLOB: return "BLOB";
    case DB_COL_TEXT: default: return "TEXT";
    }
}


static db_status table_col_names(db_conn *c, const char *table, char ***out_names,
                                 size_t *out_n, char **pool)
{
    db_result r;
    char sql[DB_NAME_MAX * 2 + 64], q[DB_NAME_MAX * 2 + 8];
    size_t i;
    *out_names = NULL; *out_n = 0; *pool = NULL;
    db_quote_ident(q, sizeof q, table);
    snprintf(sql, sizeof sql, "PRAGMA table_info(%s)", q);
    if (db_query(c, sql, NULL, 0, 0, &r) != DB_OK) { db_result_clear(&r); return DB_E_SQL; }
    if (r.ncols < 2 || r.nrows == 0) { db_result_clear(&r); return DB_E_NOTABLE; }
    {
        db_column *nm = &r.cols[1];
        char *buf = (char *)calloc(r.nrows, DB_NAME_MAX);
        char **arr = (char **)calloc(r.nrows, sizeof(char *));
        if (!buf || !arr) { free(buf); free(arr); db_result_clear(&r); return DB_E_NOMEM; }
        for (i = 0; i < r.nrows; i++) {
            snprintf(buf + i * DB_NAME_MAX, DB_NAME_MAX, "%s",
                     (nm->isnull[i] || !nm->obj[i]) ? "" : (const char *)nm->obj[i]);
            arr[i] = buf + i * DB_NAME_MAX;
        }
        *out_names = arr; *out_n = r.nrows; *pool = buf;
    }
    db_result_clear(&r);
    return DB_OK;
}

static int build_create_table_sql(db_conn *c, char *sql, size_t cap, const char *q,
                                  const db_table *data)
{
    size_t o = 0, i;
    if (sq_cat(sql, cap, &o, "CREATE TABLE %s (", q) != 0) {
        conn_seterr(c, "建表语句超出内部缓冲。");
        return -1;
    }
    for (i = 0; i < data->ncols; i++) {
        char qc[DB_NAME_MAX * 2 + 8];
        if (db_quote_ident(qc, sizeof qc, data->cols[i].name) < 0) {
            conn_seterr(c, "第 %u 个列名过长，无法安全加引号。", (unsigned)(i + 1));
            return -1;
        }
        if (sq_cat(sql, cap, &o, "%s%s %s", i ? ", " : "", qc,
                   sqltype_for(data->cols[i].kind)) != 0) {
            conn_seterr(c, "建表语句超出内部缓冲。");
            return -1;
        }
    }
    if (sq_cat(sql, cap, &o, ")") != 0) {
        conn_seterr(c, "建表语句超出内部缓冲。");
        return -1;
    }
    return 0;
}

static int wt_bind_row(db_conn *c, sqlite3_stmt *ps, const db_table *data, size_t j,
                       char *why, size_t whycap, size_t *fail_col)
{
    size_t i;
    for (i = 0; i < data->ncols; i++) {
        const db_icolumn *col = &data->cols[i];
        int null = col->isnull ? col->isnull[j] : 0;
        int rcb = SQLITE_OK;
        if (null) rcb = sqlite3_bind_null(ps, (int)i + 1);
        else switch (col->kind) {
        case DB_COL_INT64: case DB_COL_LOGICAL:
            rcb = sqlite3_bind_int64(ps, (int)i + 1, col->i64 ? col->i64[j] : 0); break;
        case DB_COL_DOUBLE: case DB_COL_DATETIME: {
            double d = col->f64 ? col->f64[j] : NAN;
            if (isnan(d)) rcb = sqlite3_bind_null(ps, (int)i + 1);
            else rcb = sqlite3_bind_double(ps, (int)i + 1, d);
            break; }
        case DB_COL_TEXT: {
            const char *s = col->obj ? (const char *)col->obj[j] : NULL;
            if (!s) rcb = sqlite3_bind_null(ps, (int)i + 1);
            else rcb = sqlite3_bind_text(ps, (int)i + 1, s, -1, SQLITE_TRANSIENT);
            break; }
        case DB_COL_BLOB: {
            const void *p = col->obj ? col->obj[j] : NULL;
            size_t ln = col->olen ? col->olen[j] : 0;
            if (ln > (size_t)2147483647U) { rcb = SQLITE_ERROR; break; }
            if (!p) rcb = sqlite3_bind_null(ps, (int)i + 1);
            else rcb = sqlite3_bind_blob(ps, (int)i + 1, p, (int)ln, SQLITE_TRANSIENT);
            break; }
        default: rcb = sqlite3_bind_null(ps, (int)i + 1); break;
        }
        if (rcb != SQLITE_OK) {
            snprintf(why, whycap, "%s", sqlite3_errmsg(c->db));
            if (col->kind == DB_COL_BLOB && col->olen && col->olen[j] > (size_t)2147483647U) {
                snprintf(why, whycap, "第 %u 字节的二进制块超过单个绑定可表示的上限",
                         (unsigned)col->olen[j]);
            }
            if (fail_col) *fail_col = i;
            return rcb;
        }
    }
    return SQLITE_OK;
}

static db_status wt_validate(db_conn *c, const char *table, const db_table *data,
                             db_if_exists if_exists, char *q, size_t qcap,
                             size_t *nrows_out, size_t *ncols_out, int *exists_out,
                             db_result *out)
{
    size_t i, ncols, nrows;
    int exists;
    db_status st = need_writable(c, NULL);

    if (st != DB_OK) {
        if (out) { out->status = st; seterr(out->errmsg, sizeof out->errmsg, "%s", c ? db_last_error(c) : "连接无效。"); }
        return st;
    }
    if (!ident_ok(table) || !data || data->ncols == 0) {
        conn_seterr(c, "写入需要非空表名与至少一列数据。");
        if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_BADARG;
    }
    ncols = data->ncols;
    nrows = data->nrows ? data->nrows : data->cols[0].n;
    for (i = 0; i < ncols; i++) {
        if (!ident_ok(data->cols[i].name)) { conn_seterr(c, "第 %u 个列名非法。", (unsigned)(i + 1)); return DB_E_BADARG; }
        if (data->cols[i].n != nrows) {
            conn_seterr(c, "列 '%s' 有 %u 行，与第 1 列的 %u 行不一致。", data->cols[i].name,
                        (unsigned)data->cols[i].n, (unsigned)nrows);
            if (out) { out->status = DB_E_SCHEMA; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
            return DB_E_SCHEMA;
        }
    }
    exists = db_table_exists(c, table);
    if (exists && if_exists == DB_IF_ERROR) {
        conn_seterr(c, "表 '%s' 已存在（IfExists='error'）。可选 'append'、'replace'、'update'。", table);
        if (out) { out->status = DB_E_SCHEMA; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_SCHEMA;
    }
    if (db_quote_ident(q, qcap, table) < 0) {
        conn_seterr(c, "表名过长，无法安全加引号。");
        if (out) { out->status = DB_E_BADARG; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
        return DB_E_BADARG;
    }

    *nrows_out = nrows; *ncols_out = ncols; *exists_out = exists;
    return DB_OK;
}


#define WT_FAIL_FREE(code) do { free(tgt); free(tgbuf); free(pool); free(exi); WT_FAIL(code); } while (0)
static int table_has_key_column(db_conn *c, const char *table)
{
    db_result ti;
    size_t j;
    int has_pk = 0;
    memset(&ti, 0, sizeof ti);
    if (table_cols(c, table, &ti) == DB_OK && ti.ncols >= 6
        && ti.cols[5].kind == DB_COL_INT64) {
        for (j = 0; j < ti.nrows; j++) if (ti.cols[5].i64[j] > 0) { has_pk = 1; break; }
    }
    db_result_clear(&ti);
    return has_pk;
}

static db_status db_write_table_impl(db_conn *c, const char *table, const db_table *data,
                                     db_if_exists if_exists, int truncate_first,
                                     int64_t *written, db_result *out)
{
    char sql[8192], q[DB_NAME_MAX * 2 + 8];
    size_t o = 0, i, j;
    size_t nrows, ncols;
    db_status st;
    sqlite3_stmt *ps = NULL;
    int exists, own_txn = 0;
    int64_t n = 0;

    if (out) memset(out, 0, sizeof *out);

    if (written) *written = 0;
    st = wt_validate(c, table, data, if_exists, q, sizeof q,
                   &nrows, &ncols, &exists, out);
    if (st != DB_OK) return st;

    if (c->txn_depth == 0 && sqlite3_get_autocommit(c->db)) {
        if (exec_simple(c, "BEGIN IMMEDIATE") != DB_OK) {
            if (out) { out->status = DB_E_SQL; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
            return DB_E_SQL;
        }
        own_txn = 1;
    }
#define WT_FAIL(code) do { st = (code); \
        if (own_txn && !sqlite3_get_autocommit(c->db)) exec_simple(c, "ROLLBACK"); \
        if (out) { out->status = st; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); } \
        return st; } while (0)

    if (!exists) {
        if (build_create_table_sql(c, sql, sizeof sql, q, data) != 0) WT_FAIL(DB_E_BADARG);
        st = exec_simple(c, sql);
        if (st != DB_OK) WT_FAIL(st);
        exists = 1;
    } else if (if_exists == DB_IF_REPLACE) {
        char s2[DB_NAME_MAX * 2 + 32];
        snprintf(s2, sizeof s2, "DROP TABLE %s", q);
        st = exec_simple(c, s2);
        if (st != DB_OK) WT_FAIL(st);
        if (build_create_table_sql(c, sql, sizeof sql, q, data) != 0) WT_FAIL(DB_E_BADARG);
        st = exec_simple(c, sql);
        if (st != DB_OK) WT_FAIL(st);
    }

    if (truncate_first) {
        char s2[DB_NAME_MAX * 2 + 32];
        snprintf(s2, sizeof s2, "DELETE FROM %s", q);
        st = exec_simple(c, s2);
        if (st != DB_OK) WT_FAIL(st);
    }

    const char **tgt = NULL;
    char *tgbuf = NULL;
    char **exi = NULL;
    size_t nexi = 0;
    char *pool = NULL;
    st = wt_resolve_targets(c, table, data, ncols, exists, &tgt, &tgbuf, &exi, &nexi, &pool, out);
    if (st != DB_OK) WT_FAIL(st);
    if (if_exists == DB_IF_UPDATE && exists && !table_has_key_column(c, table)) {
        conn_seterr(c, "IfExists='update' 需要目标表有主键或唯一列：'%s' 一个都没有，"
                       "INSERT OR REPLACE 只会按 rowid 追加（重复行而不是更新）。"
                       "请改用 'append'，或给该表定义主键。", table);
        WT_FAIL_FREE(DB_E_BADARG);
    }

    o = 0;
    if (sq_cat(sql, sizeof sql, &o, "%s INTO %s (",
               if_exists == DB_IF_UPDATE ? "INSERT OR REPLACE" : "INSERT", q) != 0) WT_FAIL_FREE(DB_E_BADARG);
    for (i = 0; i < ncols; i++) {
        char qc[DB_NAME_MAX * 2 + 8];
        if (db_quote_ident(qc, sizeof qc, tgt[i]) < 0) WT_FAIL_FREE(DB_E_BADARG);
        if (sq_cat(sql, sizeof sql, &o, "%s%s", i ? ", " : "", qc) != 0) WT_FAIL_FREE(DB_E_BADARG);
    }
    if (sq_cat(sql, sizeof sql, &o, ") VALUES (") != 0) WT_FAIL_FREE(DB_E_BADARG);
    for (i = 0; i < ncols; i++)
        if (sq_cat(sql, sizeof sql, &o, "%s?%u", i ? ", " : "", (unsigned)(i + 1)) != 0) WT_FAIL_FREE(DB_E_BADARG);
    if (sq_cat(sql, sizeof sql, &o, ")") != 0) WT_FAIL_FREE(DB_E_BADARG);
    free(tgt); free(tgbuf); free(pool); free(exi);

    if (sqlite3_prepare_v2(c->db, sql, -1, &ps, NULL) != SQLITE_OK) {
        conn_err_sqlite(c, "准备写入语句失败");
        WT_FAIL(DB_E_SQL);
    }
    for (j = 0; j < nrows; j++) {
        sqlite3_reset(ps);
        sqlite3_clear_bindings(ps);
        {
            char why[DB_ERRMSG_MAX];
            size_t fail_col = 0;
            if (wt_bind_row(c, ps, data, j, why, sizeof why, &fail_col) != SQLITE_OK) {
                sqlite3_finalize(ps);
                if (own_txn) exec_simple(c, "ROLLBACK");
                conn_seterr(c, "写入第 %u 行第 %u 列时绑定失败：%s",
                            (unsigned)(j + 1), (unsigned)(fail_col + 1), why);
                if (out) { out->status = DB_E_SQL; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
                return DB_E_SQL;
            }
        }
        {
            int rcs = sqlite3_step(ps);
            if (rcs != SQLITE_DONE) {
                char why[DB_ERRMSG_MAX];
                db_status sst = rc_to_status(rcs);
                snprintf(why, sizeof why, "%s", sqlite3_errmsg(c->db));
                sqlite3_finalize(ps);
                if (own_txn) exec_simple(c, "ROLLBACK");
                conn_seterr(c, "写入第 %u 行失败（已回滚本次写入）：%s", (unsigned)(j + 1), why);
                if (out) { out->status = sst; seterr(out->errmsg, sizeof out->errmsg, "%s", c->last_err); }
                return sst;
            }
        }
        n++;
    }
    sqlite3_finalize(ps);
    if (own_txn) {
        if (exec_simple(c, "COMMIT") != DB_OK) {
            char why[DB_ERRMSG_MAX];
            snprintf(why, sizeof why, "%s", sqlite3_errmsg(c->db));
            if (!sqlite3_get_autocommit(c->db)) exec_simple(c, "ROLLBACK");
            conn_seterr(c, "提交失败（本批写入已回滚，数据未落库）：%s", why);
            WT_FAIL(DB_E_SQL);
        }
    }
#undef WT_FAIL
    if (written) *written = n;
    if (out) { out->status = DB_OK; out->rows_changed = n; out->is_query = 0; }
    return DB_OK;
}
#undef WT_FAIL_FREE


static void txn_resync(db_conn *c)
{
    if (c && c->db && sqlite3_get_autocommit(c->db)) { c->txn_depth = 0; c->txn_outer = 0; }
}

static db_status db_begin_impl(db_conn *c, const char *mode)
{
    db_status st;
    char sql[64];
    int immediate = (mode == NULL || !*mode || !strcmp(mode, "immediate"));
    if (!immediate && strcmp(mode, "deferred") != 0) return DB_E_BADARG;
    st = immediate ? need_writable(c, NULL) : need_open(c, NULL);
    if (st != DB_OK) return st;
    DB_OP_ENTER(c);
    if (sqlite3_get_autocommit(c->db)) {
        st = exec_simple(c, immediate ? "BEGIN IMMEDIATE" : "BEGIN DEFERRED");
        if (st == DB_OK) { c->txn_depth = 1; c->txn_outer = 1; }
        else txn_resync(c);
        DB_OP_LEAVE(c);
        return st;
    }
    if (c->txn_depth >= DB_TXN_MAX_DEPTH) {
        conn_seterr(c, "事务嵌套已达上限（%d 层）：请先 commit/release 掉不需要的层再继续。",
                    DB_TXN_MAX_DEPTH);
        txn_resync(c);
        DB_OP_LEAVE(c);
        return DB_E_NOTSUP;
    }
    snprintf(sql, sizeof sql, "SAVEPOINT %s%d", SP_PREFIX, c->txn_depth);
    st = exec_simple(c, sql);
    if (st == DB_OK) c->txn_depth++;
    txn_resync(c);
    DB_OP_LEAVE(c);
    return st;
}

static db_status db_commit_impl(db_conn *c)
{
    db_status st = need_open(c, NULL);
    char sql[64];
    if (st != DB_OK) return st;
    DB_OP_ENTER(c);
    if (c->txn_depth <= 0) {
        if (sqlite3_get_autocommit(c->db)) {
            conn_seterr(c, "没有待提交的活跃事务。");
            DB_OP_LEAVE(c);
            return DB_E_SQL;
        }
        st = exec_simple(c, "COMMIT");
        txn_resync(c);
        DB_OP_LEAVE(c);
        return st;
    }
    if (c->txn_depth == 1) {
        if (c->txn_outer) {
            st = exec_simple(c, "COMMIT");
            if (st == DB_OK) { c->txn_depth = 0; c->txn_outer = 0; }
        } else {
            snprintf(sql, sizeof sql, "RELEASE SAVEPOINT %s0", SP_PREFIX);
            st = exec_simple(c, sql);
            if (st == DB_OK) c->txn_depth = 0;
        }
        txn_resync(c);
        DB_OP_LEAVE(c);
        return st;
    }
    snprintf(sql, sizeof sql, "RELEASE SAVEPOINT %s%d", SP_PREFIX, c->txn_depth - 1);
    st = exec_simple(c, sql);
    if (st == DB_OK) c->txn_depth--;
    txn_resync(c);
    DB_OP_LEAVE(c);
    return st;
}

static db_status db_rollback_impl(db_conn *c)
{
    db_status st = need_open(c, NULL);
    int lvl;
    char sql[128];
    if (st != DB_OK) return st;
    DB_OP_ENTER(c);
    if (c->txn_depth <= 0) {
        if (sqlite3_get_autocommit(c->db)) {
            conn_seterr(c, "没有可回滚的活跃事务。");
            DB_OP_LEAVE(c);
            return DB_E_SQL;
        }
        st = exec_simple(c, "ROLLBACK");
        txn_resync(c);
        DB_OP_LEAVE(c);
        return st;
    }
    if (c->txn_depth == 1 && c->txn_outer) {
        st = exec_simple(c, "ROLLBACK");
        if (st == DB_OK) { c->txn_depth = 0; c->txn_outer = 0; }
        txn_resync(c);
        DB_OP_LEAVE(c);
        return st;
    }
    lvl = c->txn_depth - 1;
    snprintf(sql, sizeof sql, "ROLLBACK TO SAVEPOINT %s%d", SP_PREFIX, lvl);
    st = exec_simple(c, sql);
    if (st != DB_OK) { txn_resync(c); DB_OP_LEAVE(c); return st; }
    snprintf(sql, sizeof sql, "RELEASE SAVEPOINT %s%d", SP_PREFIX, lvl);
    c->txn_depth--;
    st = exec_simple(c, sql);
    txn_resync(c);
    DB_OP_LEAVE(c);
    return st;
}

db_status db_begin(db_conn *c, const char *mode)
                                   { return c ? db_begin_impl(c, mode) : DB_E_BADARG; }
db_status db_commit(db_conn *c)    { return c ? db_commit_impl(c) : DB_E_BADARG; }
db_status db_rollback(db_conn *c)  { return c ? db_rollback_impl(c) : DB_E_BADARG; }


static db_status col_convert(db_column *c, db_kind to)
{
    size_t i, n = c->n;
    if (c->kind == to || to == DB_COL_EMPTY) return DB_OK;
    if (c->kind == DB_COL_BLOB &&
        (to == DB_COL_INT64 || to == DB_COL_LOGICAL || to == DB_COL_DOUBLE))
        return DB_E_NOTSUP;
    if (to == DB_COL_DOUBLE) {
        double *f = (double *)malloc((n ? n : 1) * sizeof(double));
        if (!f) return DB_E_NOMEM;
        for (i = 0; i < n; i++) {
            if (c->isnull[i]) { f[i] = NAN; continue; }
            if (c->kind == DB_COL_INT64 || c->kind == DB_COL_LOGICAL) f[i] = (double)c->i64[i];
            else if (c->kind == DB_COL_DOUBLE) f[i] = c->f64[i];
            else f[i] = c->obj[i] ? strtod((const char *)c->obj[i], NULL) : NAN;
        }
        free(c->i64); c->i64 = NULL; free(c->f64);
        if (c->obj) { if (c->kind == DB_COL_TEXT || c->kind == DB_COL_BLOB) for (i = 0; i < n; i++) free(c->obj[i]); free(c->obj); c->obj = NULL; }
        free(c->olen); c->olen = NULL;
        c->f64 = f; c->kind = DB_COL_DOUBLE;
        return DB_OK;
    }
    if (to == DB_COL_INT64 || to == DB_COL_LOGICAL) {
        int64_t *iv = (int64_t *)malloc((n ? n : 1) * sizeof(int64_t));
        if (!iv) return DB_E_NOMEM;
        for (i = 0; i < n; i++) {
            int ok = 1;
            if (c->isnull[i]) { iv[i] = 0; continue; }
            if (c->kind == DB_COL_INT64 || c->kind == DB_COL_LOGICAL) iv[i] = c->i64[i];
            else if (c->kind == DB_COL_DOUBLE) iv[i] = db_d2i(c->f64[i], &ok);
            else iv[i] = c->obj[i] ? db_d2i(strtod((const char *)c->obj[i], NULL), &ok) : 0;
            if (!ok && to == DB_COL_INT64) { free(iv); return DB_E_RANGE; }
        }
        free(c->f64); c->f64 = NULL;
        if (c->obj) { if (c->kind == DB_COL_TEXT || c->kind == DB_COL_BLOB) for (i = 0; i < n; i++) free(c->obj[i]); free(c->obj); c->obj = NULL; }
        free(c->olen); c->olen = NULL;
        free(c->i64);
        c->i64 = iv; c->kind = to;
        return DB_OK;
    }
    if (to == DB_COL_TEXT) {
        void **o;
        size_t j;
        if (c->kind == DB_COL_DATETIME) {
            return DB_E_NOTSUP;
        }
        o = (void **)calloc(n ? n : 1, sizeof(void *));
        if (!o) return DB_E_NOMEM;
        for (i = 0; i < n; i++) {
            char buf[DB_NUMBUF_MAX];
            if (c->isnull[i]) { o[i] = NULL; continue; }
            if (c->kind == DB_COL_BLOB) {
                o[i] = blob_to_hex_text(c->obj ? c->obj[i] : NULL,
                                        (c->obj && c->olen) ? c->olen[i] : 0);
                if (!o[i]) { for (j = 0; j < i; j++) free(o[j]); free(o); return DB_E_NOMEM; }
                continue;
            }
            if (c->kind == DB_COL_INT64 || c->kind == DB_COL_LOGICAL) snprintf(buf, sizeof buf, "%lld", (long long)c->i64[i]);
            else if (c->kind == DB_COL_DOUBLE) snprintf(buf, sizeof buf, "%.17g", c->f64[i]);
            else { o[i] = xstrdup((const char *)c->obj[i]); if (!o[i]) { for (j = 0; j < i; j++) free(o[j]); free(o); return DB_E_NOMEM; } continue; }
            o[i] = xstrdup(buf);
            if (!o[i]) { for (j = 0; j < i; j++) free(o[j]); free(o); return DB_E_NOMEM; }
        }
        if (c->kind != DB_COL_TEXT) {
            free(c->i64); c->i64 = NULL; free(c->f64); c->f64 = NULL;
        }
        if (c->obj) {
            if (c->kind == DB_COL_TEXT || c->kind == DB_COL_BLOB) {
                for (i = 0; i < n; i++) free(c->obj[i]);
            }
            free(c->obj);
        }
        free(c->olen); c->olen = NULL;
        c->obj = o; c->kind = DB_COL_TEXT;
        return DB_OK;
    }
    (void)n;
    return DB_E_NOTSUP;
}

db_status db_result_set_kind(db_result *r, size_t col, db_kind want)
{
    if (!r || col >= r->ncols) return DB_E_BADARG;
    if (want == DB_COL_DATETIME) return DB_E_NOTSUP;
    return col_convert(&r->cols[col], want);
}

db_status db_result_fill_nulls(db_result *r, size_t col, const db_value *fill)
{
    db_column *c;
    size_t i;
    if (!r || col >= r->ncols || !fill || fill->kind == DB_COL_EMPTY) return DB_OK;
    c = &r->cols[col];
    if (fill->kind == DB_COL_DOUBLE &&
        (c->kind == DB_COL_INT64 || c->kind == DB_COL_LOGICAL)) {
        int ok = 0;
        (void)db_d2i(fill->f64, &ok);
        if (!ok) return DB_E_BADARG;
    }
    for (i = 0; i < c->n; i++) {
        if (!c->isnull[i]) continue;
        switch (c->kind) {
        case DB_COL_INT64: case DB_COL_LOGICAL:
            c->i64[i] = fill->kind == DB_COL_DOUBLE ? db_d2i(fill->f64, NULL) : fill->i64; break;
        case DB_COL_DOUBLE: case DB_COL_DATETIME:
            c->f64[i] = fill->kind == DB_COL_INT64 ? (double)fill->i64 : fill->f64; break;
        case DB_COL_TEXT: {
            char buf[DB_NUMBUF_MAX];
            const char *s;
            if (fill->kind == DB_COL_TEXT) s = fill->text ? fill->text : "";
            else if (fill->kind == DB_COL_INT64) { snprintf(buf, sizeof buf, "%lld", (long long)fill->i64); s = buf; }
            else { snprintf(buf, sizeof buf, "%.17g", fill->f64); s = buf; }
            free(c->obj[i]);
            c->obj[i] = xstrdup(s);
            if (!c->obj[i]) return DB_E_NOMEM;
            break; }
        default: return DB_E_NOTSUP;
        }
        c->isnull[i] = 0;
    }
    c->nnull = 0;
    return DB_OK;
}

static int row_equal(db_result *r, size_t a, size_t b)
{
    size_t i;
    for (i = 0; i < r->ncols; i++) {
        db_column *c = &r->cols[i];
        int na = c->isnull[a], nb = c->isnull[b];
        if (na != nb) return 0;
        if (na) continue;
        switch (c->kind) {
        case DB_COL_INT64: case DB_COL_LOGICAL: if (c->i64[a] != c->i64[b]) return 0; break;
        case DB_COL_DOUBLE: case DB_COL_DATETIME: if (c->f64[a] != c->f64[b]) return 0; break;
        case DB_COL_TEXT: {
            const char *sa = c->obj[a] ? (const char *)c->obj[a] : "";
            const char *sb = c->obj[b] ? (const char *)c->obj[b] : "";
            if (strcmp(sa, sb) != 0) return 0;
            break; }
        case DB_COL_BLOB: {
            const void *pa = c->obj[a], *pb = c->obj[b];
            size_t la = c->olen[a], lb = c->olen[b];
            if (la != lb) return 0;
            if (la && memcmp(pa, pb, la) != 0) return 0;
            break; }
        default: return 0;
        }
    }
    return 1;
}

static void row_move(db_result *r, size_t dst, size_t src)
{
    size_t i;
    if (dst == src) return;
    for (i = 0; i < r->ncols; i++) {
        db_column *c = &r->cols[i];
        c->isnull[dst] = c->isnull[src];
        switch (c->kind) {
        case DB_COL_INT64: case DB_COL_LOGICAL: c->i64[dst] = c->i64[src]; break;
        case DB_COL_DOUBLE: case DB_COL_DATETIME: c->f64[dst] = c->f64[src]; break;
        case DB_COL_TEXT: case DB_COL_BLOB:
            free(c->obj[dst]);
            c->obj[dst] = c->obj[src];
            if (c->olen) c->olen[dst] = c->olen[src];
            c->obj[src] = NULL;
            break;
        default: break;
        }
    }
}

db_status db_result_dedup(db_result *r, size_t *removed)
{
    size_t i, keep = 0;
    if (removed) *removed = 0;
    if (!r || r->ncols == 0 || r->nrows == 0) return DB_OK;
    for (i = 0; i < r->nrows; i++) {
        size_t j;
        int dup = 0;
        for (j = 0; j < keep; j++) if (row_equal(r, j, i)) { dup = 1; break; }
        if (!dup) { row_move(r, keep, i); keep++; }
    }
    if (removed) *removed = r->nrows - keep;
    if (keep < r->nrows) {
        size_t k;
        for (k = 0; k < r->ncols; k++) {
            db_column *c = &r->cols[k];
            if (c->kind == DB_COL_TEXT || c->kind == DB_COL_BLOB)
                for (i = keep; i < c->n; i++) { free(c->obj[i]); c->obj[i] = NULL; }
            c->n = keep;
            { size_t q; c->nnull = 0; for (q = 0; q < keep; q++) c->nnull += c->isnull[q]; }
        }
        r->nrows = keep;
    }
    return DB_OK;
}

static int db_result_unique_names_impl(db_result *r)
{
    size_t i, j;
    int changed = 0;
    for (i = 0; i < r->ncols; i++) {
        db_column *c = &r->cols[i];
        int dup;
        for (;;) {
            int t;
            dup = 0;
            for (j = 0; j < i; j++) if (strcmp(r->cols[j].name, c->name) == 0) { dup = 1; break; }
            if (!dup) break;
            for (t = 2; t < 10000; t++) {
                char alt[DB_NAME_MAX];
                size_t m;
                int taken = 0;
                snprintf(alt, sizeof alt, "%.*s_%d", (int)(sizeof alt) - 7, c->name, t);
                for (m = 0; m < i; m++) if (strcmp(r->cols[m].name, alt) == 0) { taken = 1; break; }
                if (!taken) { snprintf(c->name, DB_NAME_MAX, "%s", alt); changed = 1; break; }
            }
            if (t >= 10000) break;
        }
    }
    return changed;
}

void db_result_unique_names(db_result *r)
{
    if (r) db_result_unique_names_impl(r);
}

void db_name_make_unique(char *buf, size_t cap, const char *const *seen, size_t nseen)
{
    size_t m;
    int dup = 0, t;
    char alt[DB_NAME_MAX];
    if (!buf || !buf[0] || cap < 8) return;
    for (m = 0; m < nseen; m++) {
        if (seen[m] && strcmp(seen[m], buf) == 0) { dup = 1; break; }
    }
    if (!dup) return;
    for (t = 2; t < 10000; t++) {
        int taken = 0;
        snprintf(alt, sizeof alt, "%.*s_%d", (int)(cap - 7), buf, t);
        for (m = 0; m < nseen; m++) {
            if (seen[m] && strcmp(seen[m], alt) == 0) { taken = 1; break; }
        }
        if (!taken) {
            snprintf(buf, cap, "%s", alt);
            return;
        }
    }
}

void db_result_apply_naming(db_result *r, db_naming_rule rule)
{
    size_t i;
    if (!r || rule == DB_NAME_PRESERVE) return;
    for (i = 0; i < r->ncols; i++) {
        db_column *c = &r->cols[i];
        char tmp[DB_NAME_MAX];
        size_t o = 0, k;
        int started = 0;
        for (k = 0; c->name[k] && o + 1 < DB_NAME_MAX; k++) {
            unsigned char ch = (unsigned char)c->name[k];
            int legal = (isalnum(ch) && ch < 0x80) || ch == '_';
            if (legal) { tmp[o++] = (char)ch; started = 1; }
            else if (rule == DB_NAME_MODIFY) {
                if (started && o + 1 < DB_NAME_MAX && tmp[o - 1] != '_') tmp[o++] = '_';
            }
        }
        if (!started) tmp[o++] = 'V';
        else if (isdigit((unsigned char)tmp[0]) && o + 1 < DB_NAME_MAX) {
            memmove(tmp + 1, tmp, o); tmp[0] = '_'; o++;
        }
        tmp[o] = '\0';
        memcpy(c->name, tmp, o + 1);
        {
            size_t j;
            int dup = 0;
            for (j = 0; j < i; j++) if (strcmp(r->cols[j].name, c->name) == 0) { dup = 1; break; }
            if (dup) db_result_unique_names_impl(r);
        }
    }
}

db_status db_result_select_columns(db_result *r, const char *const *names, size_t n)
{
    db_column *neu;
    size_t i, j;
    if (!r || !names || n == 0) return DB_OK;
    neu = (db_column *)calloc(n, sizeof(db_column));
    if (!neu) return DB_E_NOMEM;
    for (i = 0; i < n; i++) {
        int found = -1;
        for (j = 0; j < r->ncols; j++) {
            if (ci_eq(r->cols[j].name, names[i])) { found = (int)j; break; }
        }
        if (found < 0) {
            for (j = 0; j < i; j++) db_column_free(&neu[j]);
            free(neu);
            return DB_E_BADARG;
        }
        neu[i] = r->cols[found];
        memset(&r->cols[found], 0, sizeof(db_column));
    }
    for (j = 0; j < r->ncols; j++) db_column_free(&r->cols[j]);
    free(r->cols);
    r->cols = neu;
    r->ncols = n;
    r->nrows = n ? neu[0].n : 0;
    return DB_OK;
}


void db_options_clear(db_options *o)
{
    size_t i;
    if (!o) return;
    for (i = 0; o->var_names && i < o->nowned; i++) free(o->var_names[i]);
    for (i = 0; o->var_types && i < o->nowned; i++) free(o->var_types[i]);
    free(o->var_names); free(o->var_types);
    free(o->fills);
    memset(o, 0, sizeof *o);
}

db_status db_options_probe(db_conn *c, const char *source, db_options *o)
{
    db_result probe;
    db_status st = need_open(c, NULL);
    size_t i;
    char q[DB_NAME_MAX * 2 + 8];

    memset(o, 0, sizeof *o);
    if (st != DB_OK) return st;
    if (!source || !*source) { conn_seterr(c, "source 必须是非空字符向量或字符串标量。"); return DB_E_BADARG; }

    if (looks_like_query(source)) {
        size_t sl = strlen(source);
        const char *p;
        for (p = source; *p; p++) {
            unsigned char ch = (unsigned char)*p;
            if (ch < 0x20 && ch != (unsigned char)'\t'
             && ch != (unsigned char)'\n' && ch != (unsigned char)'\r') {
                conn_seterr(c, "source 含控制字符。");
                return DB_E_BADARG;
            }
        }
        if (sl >= sizeof o->stmt) {
            conn_seterr(c, "source 的语句长度 %u 字节超过上限 %u 字节（引擎按整条语句准备，不做截断）。",
                        (unsigned)sl, (unsigned)(sizeof o->stmt - 1));
            return DB_E_BADARG;
        }
        o->is_query = 1;
        snprintf(o->source, sizeof o->source, "%s", source);
        snprintf(o->stmt, sizeof o->stmt, "%s", source);
        o->target[0] = '\0';
    } else {
        if (!ident_ok(source)) {
            conn_seterr(c, "source 作为表名必须非空、无控制字符、且不超过 %u 个字符。",
                        (unsigned)(DB_NAME_MAX - 2));
            return DB_E_BADARG;
        }
        snprintf(o->source, sizeof o->source, "%s", source);
        if (!db_table_exists(c, source)) {
            conn_seterr(c, "source '%s' 既不是现有表/视图，也不是 SELECT 语句。", source);
            return DB_E_NOTABLE;
        }
        o->is_query = 0;
        db_quote_ident(q, sizeof q, source);
        {
            int n = snprintf(o->stmt, sizeof o->stmt, "SELECT * FROM %s", q);
            if (n < 0 || (size_t)n >= sizeof o->stmt) {
                conn_seterr(c, "表名 %u 字节加引号后超出语句缓冲上限 %u 字节。",
                            (unsigned)(n < 0 ? 0 : n), (unsigned)(sizeof o->stmt - 1));
                return DB_E_BADARG;
            }
        }
        strncpy(o->target, source, DB_NAME_MAX - 1);
    o->target[DB_NAME_MAX - 1] = '\0';
    }
    {
        char lim[4200];
        snprintf(lim, sizeof lim, "SELECT * FROM (%s) WHERE 0", o->stmt);
        st = db_query(c, lim, NULL, 0, 1, &probe);
        if (st != DB_OK) {
            db_result_clear(&probe);
            st = db_query(c, o->stmt, NULL, 0, 1, &probe);
            if (st != DB_OK) { db_result_clear(&probe); return st; }
        }
    }
    o->ncol = probe.ncols;
    o->var_names = (char **)calloc(o->ncol ? o->ncol : 1, sizeof(char *));
    o->var_types = (char **)calloc(o->ncol ? o->ncol : 1, sizeof(char *));
    o->fills = (db_value *)calloc(o->ncol ? o->ncol : 1, sizeof(db_value));
    o->nowned = o->ncol;
    if (!o->var_names || !o->var_types || !o->fills) { db_options_clear(o); db_result_clear(&probe); return DB_E_NOMEM; }
    for (i = 0; i < o->ncol; i++) {
        o->var_names[i] = xstrdup(probe.cols[i].name);
        if (!o->var_names[i]) { db_options_clear(o); db_result_clear(&probe); return DB_E_NOMEM; }
        o->var_types[i] = xstrdup(db_kind_str(probe.cols[i].kind == DB_COL_EMPTY
                                              ? db_infer_kind(probe.cols[i].decltype, 0, 0, 0, 0)
                                              : probe.cols[i].kind));
        if (!o->var_types[i]) { db_options_clear(o); db_result_clear(&probe); return DB_E_NOMEM; }
        db_value_set_null(&o->fills[i]);
    }
    o->naming_rule = DB_NAME_PRESERVE;
    o->max_rows = 0;
    db_result_clear(&probe);
    return DB_OK;
}

db_status db_read_with_options(db_conn *c, const db_options *o, db_result *out)
{
    db_status st;
    if (!o || !o->stmt[0]) return DB_E_BADARG;
    st = db_query(c, o->stmt, NULL, 0, o->max_rows, out);
    if (st != DB_OK) return st;
    if (o->want_types && o->ncol != out->ncols) {
        out->status = DB_E_BADARG;
        seterr(out->errmsg, sizeof out->errmsg,
               "VariableTypes 给了 %u 个类型，但结果有 %u 列，数量必须一致。",
               (unsigned)o->ncol, (unsigned)out->ncols);
        db_result_drop_data(out);
        return DB_E_BADARG;
    }
    if (o->fills && o->ncol && o->ncol != out->ncols) {
        out->status = DB_E_BADARG;
        seterr(out->errmsg, sizeof out->errmsg,
               "FillValues 给了 %u 个填充值，但结果有 %u 列，数量必须一致。",
               (unsigned)o->ncol, (unsigned)out->ncols);
        db_result_drop_data(out);
        return DB_E_BADARG;
    }
    if (o->want_types) {
        size_t i;
        for (i = 0; i < out->ncols && i < o->ncol; i++) {
            db_kind k;
            int known = db_kind_from_name(o->want_types[i], &k);
            if (known == 0 && k != DB_COL_EMPTY) {
                st = db_result_set_kind(out, i, k);
                if (st != DB_OK) { out->status = st; seterr(out->errmsg, sizeof out->errmsg,
                                        "列 '%s' 无法转换为 %s（存在越界值）。", out->cols[i].name, o->want_types[i]); return st; }
            } else if (known != 0) {
                out->status = DB_E_BADARG;
                seterr(out->errmsg, sizeof out->errmsg,
                       "列 '%s' 的 VariableTypes 值 '%s' 无法识别。可用：double、int64、string、"
                       "logical、uint8、empty（datetime 不支持转换，两条路径一致拒绝）。",
                       out->cols[i].name, o->want_types[i]);
                return DB_E_BADARG;
            }
        }
    }
    if (o->fills) {
        size_t i;
        for (i = 0; i < out->ncols && i < o->ncol; i++) {
            if (o->fills[i].kind == DB_COL_EMPTY) continue;
            st = db_result_fill_nulls(out, i, &o->fills[i]);
            if (st != DB_OK) {
                out->status = st;
                seterr(out->errmsg, sizeof out->errmsg,
                       "第 %u 列的填充值与列类型不兼容（越界、NaN、Inf 或带小数）。",
                       (unsigned)i + 1u);
                db_result_drop_data(out);
                return st;
            }
        }
    }
    if (o->nsel && o->selected) {
        st = db_result_select_columns(out, (const char *const *)o->selected, o->nsel);
        if (st != DB_OK) {
            seterr(out->errmsg, sizeof out->errmsg,
                   "SelectedVariableNames 中有列不在结果集中（可先查看 VariableNames）。");
            out->status = st;
            db_result_drop_data(out);
            return st;
        }
    }
    if (o->exclude_duplicates) {
        size_t removed = 0;
        db_result_dedup(out, &removed);
    }
    if (o->naming_rule != DB_NAME_PRESERVE) db_result_apply_naming(out, o->naming_rule);
    out->status = DB_OK;
    return DB_OK;
}
