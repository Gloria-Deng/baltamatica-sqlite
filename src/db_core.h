
/* db_core.h —— 北太天元 SQLite 插件的平台无关数据引擎层 */

#ifndef BSQLITE_DB_CORE_H
#define BSQLITE_DB_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif


#define DB_ERRMSG_MAX 512
#define DB_NUMBUF_MAX 48
#define DB_NAME_MAX   256
#define DB_SOURCE_MAX  2048
#define DB_FIELDREF_MAX  40
#define DB_FMT_MAX       80
#define DB_TYPE_MAX    64
#define INT64_EXACT_LIMIT 9007199254740992LL
#define DB_KEY_MAX     64

typedef enum {
    DB_IF_APPEND = 0,
    DB_IF_REPLACE,
    DB_IF_ERROR,
    DB_IF_UPDATE
} db_if_exists;

typedef enum {
    DB_NAME_PRESERVE = 0,
    DB_NAME_MODIFY,
    DB_NAME_FILTER
} db_naming_rule;


typedef enum {
    DB_OK = 0,
    DB_E_BADARG,
    DB_E_NOTFOUND,
    DB_E_PATH,
    DB_E_PERM,
    DB_E_READONLY,
    DB_E_CLOSED,
    DB_E_SQL,
    DB_E_NOTABLE,
    DB_E_SCHEMA,
    DB_E_EXISTS,
    DB_E_NOMEM,
    DB_E_RANGE,
    DB_E_NOTSUP,
    DB_E_INTERNAL
} db_status;

const char *db_status_str(db_status st);


typedef enum {
    DB_COL_EMPTY = 0,
    DB_COL_INT64,
    DB_COL_DOUBLE,
    DB_COL_TEXT,
    DB_COL_BLOB,
    DB_COL_LOGICAL,
    DB_COL_DATETIME
} db_kind;

const char *db_kind_str(db_kind k);
int db_kind_from_name(const char *name, db_kind *out);
size_t db_kind_alias_list(char *buf, size_t cap, int include_datetime);

typedef struct db_value {
    db_kind   kind;
    int64_t   i64;
    double    f64;
    const char *text;
    const void *obj;
    size_t     olen;
} db_value;

void db_value_set_null(db_value *v);
void db_value_set_int(db_value *v, int64_t x);
void db_value_set_double(db_value *v, double x);
void db_value_set_text(db_value *v, const char *s);
void db_value_set_blob(db_value *v, const void *p, size_t n);

typedef struct db_column {
    char    name[DB_NAME_MAX];
    char    decltype[DB_TYPE_MAX];
    db_kind kind;
    size_t  n;
    size_t  nnull;
    int64_t *i64;
    double  *f64;
    void   **obj;
    size_t  *olen;
    uint8_t *isnull;
    int64_t  int_min, int_max;
} db_column;

void db_column_free(db_column *c);
db_status db_column_alloc(db_column *c, const char *name, const char *decltype,
                          db_kind kind, size_t n);


typedef struct db_result {
    db_column *cols;
    size_t     ncols;
    size_t     nrows;
    int        truncated;
    int        is_query;
    int64_t    rows_changed;
    int64_t    last_rowid;
    int        nstmt;
    db_status  status;
    char       errmsg[DB_ERRMSG_MAX];
} db_result;

void db_result_clear(db_result *r);

void db_result_drop_data(db_result *r);
db_status db_result_new(db_result *r, size_t ncols, size_t nrows);

db_status db_result_select_columns(db_result *r, const char *const *names, size_t n);
db_status db_result_set_kind(db_result *r, size_t col, db_kind want);
db_status db_result_fill_nulls(db_result *r, size_t col, const db_value *fill);
db_status db_result_dedup(db_result *r, size_t *removed);
void db_result_apply_naming(db_result *r, db_naming_rule rule);
void db_result_unique_names(db_result *r);
db_status db_result_check_rect(db_result *r);


typedef struct db_icolumn {
    const char     *name;
    db_kind         kind;
    size_t          n;
    const int64_t  *i64;
    const double   *f64;
    const void *const *obj;
    const size_t   *olen;
    const uint8_t  *isnull;
} db_icolumn;

typedef struct db_table {
    const db_icolumn *cols;
    size_t ncols;
    size_t nrows;
    int positional_ok;
} db_table;


typedef struct db_conn db_conn;

/* 线程安全契约（插件设计需考虑多线程调用安全，保证数据库操作
 * 原子性）：
 *  ① 同一个 db_conn 上的每一次公开调用（查询/执行/读写表/事务/配置）是**原子的**：
 *     引擎给每个连接配了一把可重入操作锁，两个线程在同一连接上并发调用会被串行化，
 *     不会出现半个事务、交错记账或被互相覆盖的 last_err。
 *  ② 「同一连接上的多步业务逻辑」仍然**不是**线程安全的：需要并发扩展的正确用法
 *     是每个线程各开一个 sqlite() 连接，或把多步操作放进同一次调用里、由本层的
 *     事务接口包住。
 *  ③ db_conn 本体之外没有任何跨连接共享的可变状态，除存活连接计数与引用计数
 *     （g_db_lock 保护）之外；引用归零后连接进入 dying，禁止再被 acquire 复活。
 */
db_conn *db_open(const char *dbfile, const char *mode, db_status *st,
                 char *err, size_t errcap);

db_status db_close(db_conn *c);
void db_conn_free(db_conn *c);
int  db_isopen(const db_conn *c);

void db_name_make_unique(char *buf, size_t cap, const char *const *seen, size_t nseen);

typedef struct {
    char      database[DB_NAME_MAX * 2];
    char      mode[32];
    int       is_open;
    int       readonly;
    int       txn_depth;
    db_status last_code;
    char      last_err[DB_ERRMSG_MAX];
} db_conninfo;
void db_conn_snapshot(const db_conn *c, db_conninfo *out);

const char *db_get_file(const db_conn *c);
const char *db_get_mode(const db_conn *c);
int  db_is_readonly(const db_conn *c);
int  db_txn_depth(const db_conn *c);
const char *db_last_error(const db_conn *c);
void        db_note_error(db_conn *c, db_status st, const char *msg);
db_status   db_last_status(const db_conn *c);
size_t db_open_count(void);

db_conn *db_conn_acquire(db_conn *c);
int    db_conn_release(db_conn *c);
const char *db_sqlite_version(void);

db_status db_set_option(db_conn *c, const char *key, const db_value *v,
                        char *err, size_t errcap);
void db_stmt_cache_stats(const db_conn *c, size_t *hits, size_t *miss,
                         size_t *dropped, int *enabled);

db_status db_get_option(db_conn *c, const char *key, db_value *out,
                        char *err, size_t errcap);


db_status db_query(db_conn *c, const char *sql,
                   const db_value *params, size_t nparams,
                   size_t maxrows, db_result *out);

db_status db_execute(db_conn *c, const char *sql,
                     const db_value *params, size_t nparams,
                     int64_t *rows_changed, int64_t *last_rowid,
                     db_result *out);

db_status db_read_table(db_conn *c, const char *table,
                        const char *const *cols, size_t ncols,
                        const db_value *params, size_t nparams,
                        size_t maxrows, db_result *out);

db_status db_write_table(db_conn *c, const char *table, const db_table *data,
                         db_if_exists if_exists, int truncate_first,
                         int64_t *written, db_result *out);

db_status db_list_tables(db_conn *c, db_result *out);
db_status db_list_columns(db_conn *c, const char *table, db_result *out);
int  db_table_exists(db_conn *c, const char *table);


#define DB_TXN_MAX_DEPTH 32
db_status db_begin(db_conn *c, const char *mode);
db_status db_commit(db_conn *c);
db_status db_rollback(db_conn *c);
#define db_savepoint(c)  db_begin((c), NULL)
#define db_release(c)    db_commit(c)


typedef struct db_options {
    char source[DB_SOURCE_MAX];
    int  is_query;
    char stmt[2048];
    char target[DB_NAME_MAX];

    char   **var_names;
    char   **var_types;
    size_t   ncol;
    size_t   nowned;

    char   **selected;
    size_t   nsel;
    char   **want_types;
    db_value *fills;

    int      exclude_duplicates;
    db_naming_rule naming_rule;
    size_t   max_rows;
    int      convert_datetime;
    char     errmsg[DB_ERRMSG_MAX];
} db_options;

db_status db_options_probe(db_conn *c, const char *source, db_options *o);
void db_options_clear(db_options *o);
db_status db_read_with_options(db_conn *c, const db_options *o, db_result *out);


int db_quote_ident(char *out, size_t cap, const char *name);
void db_normalize_decltype(char *out, size_t cap, const char *decl);
db_kind db_infer_kind(const char *decltype, int saw_int_over_2e53, int saw_real,
                      int saw_text, int saw_blob);
int64_t db_d2i(double x, int *ok);

typedef enum { DB_DT_NONE = 0, DB_DT_DATE, DB_DT_DATETIME, DB_DT_TIME } db_dt_shape;

db_dt_shape db_datetime_canonical_ms(const char *s, char *out, size_t cap, int *frac_ms);
db_dt_shape db_datetime_canonical(const char *s, char *out, size_t cap);
db_dt_shape db_datetime_canonical_ms_tz(const char *s, char *out, size_t cap, int *frac_ms,
                                        int *offset_kind);
const char *db_datetime_format(db_dt_shape shape);
int db_abs_path(const char *in, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
