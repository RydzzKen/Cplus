#define _POSIX_C_SOURCE 200809L
#include "sqlite.h"
#include "error.h"
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;
typedef void (*sqlite3_destructor_type)(void *);

enum {
    SQL_OK = 0,
    SQL_ROW = 100,
    SQL_DONE = 101,
    SQL_INTEGER = 1,
    SQL_FLOAT = 2,
    SQL_TEXT = 3,
    SQL_BLOB = 4,
    SQL_NULL = 5,
    SQL_OPEN_READWRITE = 0x00000002,
    SQL_OPEN_CREATE = 0x00000004,
    SQL_OPEN_FULLMUTEX = 0x00010000
};

typedef struct {
    void *library;
    int (*open_v2)(const char *, sqlite3 **, int, const char *);
    int (*close)(sqlite3 *);
    int (*prepare_v2)(sqlite3 *, const char *, int, sqlite3_stmt **, const char **);
    int (*step)(sqlite3_stmt *);
    int (*finalize)(sqlite3_stmt *);
    int (*bind_parameter_count)(sqlite3_stmt *);
    int (*bind_null)(sqlite3_stmt *, int);
    int (*bind_int)(sqlite3_stmt *, int, int);
    int (*bind_int64)(sqlite3_stmt *, int, long long);
    int (*bind_double)(sqlite3_stmt *, int, double);
    int (*bind_text)(sqlite3_stmt *, int, const char *, int, sqlite3_destructor_type);
    int (*bind_blob)(sqlite3_stmt *, int, const void *, int, sqlite3_destructor_type);
    int (*column_count)(sqlite3_stmt *);
    const char *(*column_name)(sqlite3_stmt *, int);
    int (*column_type)(sqlite3_stmt *, int);
    long long (*column_int64)(sqlite3_stmt *, int);
    double (*column_double)(sqlite3_stmt *, int);
    const unsigned char *(*column_text)(sqlite3_stmt *, int);
    const void *(*column_blob)(sqlite3_stmt *, int);
    int (*column_bytes)(sqlite3_stmt *, int);
    int (*changes)(sqlite3 *);
    long long (*last_insert_rowid)(sqlite3 *);
    const char *(*errmsg)(sqlite3 *);
    int (*busy_timeout)(sqlite3 *, int);
} SqliteApi;

typedef struct {
    int id;
    sqlite3 *db;
} DbEntry;

static SqliteApi g_sql;
static int g_sql_loaded = 0;
static DbEntry *g_databases = NULL;
static int g_database_count = 0;
static int g_database_cap = 0;
static int g_next_id = 1;

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void sql_error(int line, const char *name, const char *message) {
    cp_report("Error line %d: sqlite.%s() %s\n", line, name, message);
    cp_abort();
}

static void need_count(int line, const char *name, int argc, int min, int max) {
    if (argc < min || argc > max) {
        if (min == max)
            cp_report("Error line %d: sqlite.%s() requires %d argument(s)\n",
                      line, name, min);
        else
            cp_report("Error line %d: sqlite.%s() requires %d or %d argument(s)\n",
                      line, name, min, max);
        cp_abort();
    }
}

static const char *need_string(int line, const char *name, Value value,
                               const char *what) {
    if (value.type != VAL_STRING) {
        cp_report("Error line %d: sqlite.%s() requires %s to be a string\n",
                  line, name, what);
        cp_abort();
    }
    return value.sval;
}

static int load_sqlite(void) {
    if (g_sql_loaded) return g_sql.library != NULL;
    g_sql_loaded = 1;

    static const char *names[] = {
#if defined(__APPLE__)
        "libsqlite3.dylib",
        "/usr/lib/libsqlite3.dylib",
#else
        "libsqlite3.so.0",
        "libsqlite3.so",
#endif
        NULL
    };
    for (int i = 0; names[i] && !g_sql.library; i++)
        g_sql.library = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    if (!g_sql.library) return 0;

#define LOAD_SQL(name) do { \
    *(void **)(&g_sql.name) = dlsym(g_sql.library, "sqlite3_" #name); \
    if (!g_sql.name) goto missing_symbol; \
} while (0)
    LOAD_SQL(open_v2);
    LOAD_SQL(close);
    LOAD_SQL(prepare_v2);
    LOAD_SQL(step);
    LOAD_SQL(finalize);
    LOAD_SQL(bind_parameter_count);
    LOAD_SQL(bind_null);
    LOAD_SQL(bind_int);
    LOAD_SQL(bind_int64);
    LOAD_SQL(bind_double);
    LOAD_SQL(bind_text);
    LOAD_SQL(bind_blob);
    LOAD_SQL(column_count);
    LOAD_SQL(column_name);
    LOAD_SQL(column_type);
    LOAD_SQL(column_int64);
    LOAD_SQL(column_double);
    LOAD_SQL(column_text);
    LOAD_SQL(column_blob);
    LOAD_SQL(column_bytes);
    LOAD_SQL(changes);
    LOAD_SQL(last_insert_rowid);
    LOAD_SQL(errmsg);
    LOAD_SQL(busy_timeout);
#undef LOAD_SQL
    return 1;

missing_symbol:
    dlclose(g_sql.library);
    memset(&g_sql, 0, sizeof g_sql);
    g_sql_loaded = 1;
    return 0;
}

static void require_sqlite(int line, const char *name) {
    if (!load_sqlite())
        sql_error(line, name,
                  "requires the SQLite runtime library (libsqlite3) to be installed");
}

static DbEntry *find_db(int line, const char *name, Value value) {
    if (value.type != VAL_NUMBER || value.ival <= 0) {
        cp_report("Error line %d: sqlite.%s() requires a valid database handle\n",
                  line, name);
        cp_abort();
    }
    for (int i = 0; i < g_database_count; i++)
        if (g_databases[i].id == value.ival && g_databases[i].db)
            return &g_databases[i];
    cp_report("Error line %d: sqlite.%s() received a closed or unknown database handle\n",
              line, name);
    cp_abort();
    return NULL;
}

static Value integer_value(long long n) {
    /* Nilai INTEGER SQLite selalu int64, jadi selalu muat jadi angka C+. */
    return value_number((int64_t)n);
}

static int bind_params(int line, const char *name, sqlite3 *db,
                       sqlite3_stmt *stmt, Value params) {
    int expected = g_sql.bind_parameter_count(stmt);
    int count = params.type == VAL_ARRAY ? value_collection_length(params) : 0;
    if (params.type != VAL_NIL && params.type != VAL_ARRAY) {
        cp_report("Error line %d: sqlite.%s() parameters must be an array\n",
                  line, name);
        return 0;
    }
    if (count != expected) {
        cp_report("Error line %d: sqlite.%s() query has %d parameter(s), got %d\n",
                  line, name, expected, count);
        return 0;
    }

    for (int i = 0; i < count; i++) {
        Value *value = value_collection_at(params, i);
        int rc;
        switch (value->type) {
            case VAL_NIL:
                rc = g_sql.bind_null(stmt, i + 1);
                break;
            case VAL_BOOL:
                rc = g_sql.bind_int(stmt, i + 1, value->ival ? 1 : 0);
                break;
            case VAL_NUMBER:
                rc = g_sql.bind_int64(stmt, i + 1, (long long)value->ival);
                break;
            case VAL_FLOAT:
                rc = g_sql.bind_double(stmt, i + 1, value->fval);
                break;
            case VAL_STRING:
                rc = g_sql.bind_text(stmt, i + 1, value->sval ? value->sval : "",
                                     value->slen,
                                     (sqlite3_destructor_type)-1);
                break;
            case VAL_BYTES:
                rc = g_sql.bind_blob(stmt, i + 1, value->sval ? value->sval : "",
                                     value->slen,
                                     (sqlite3_destructor_type)-1);
                break;
            default:
                cp_report("Error line %d: sqlite.%s() parameter %d must be a scalar value\n",
                          line, name, i + 1);
                return 0;
        }
        if (rc != SQL_OK) {
            cp_report("Error line %d: sqlite.%s() could not bind parameter %d: %s\n",
                      line, name, i + 1, g_sql.errmsg(db));
            return 0;
        }
    }
    return 1;
}

static int prepare_one(int line, const char *name, sqlite3 *db,
                       const char *sql, sqlite3_stmt **stmt) {
    const char *tail = NULL;
    int rc = g_sql.prepare_v2(db, sql, -1, stmt, &tail);
    if (rc != SQL_OK || !*stmt) {
        if (*stmt) {
            g_sql.finalize(*stmt);
            *stmt = NULL;
        }
        cp_report("Error line %d: sqlite.%s() could not prepare SQL: %s\n",
                  line, name, g_sql.errmsg(db));
        return 0;
    }
    for (;;) {
        while (*tail && isspace((unsigned char)*tail)) tail++;
        if (tail[0] == '-' && tail[1] == '-') {
            while (*tail && *tail != '\n') tail++;
            continue;
        }
        if (tail[0] == '/' && tail[1] == '*') {
            const char *end = strstr(tail + 2, "*/");
            if (!end) break;
            tail = end + 2;
            continue;
        }
        break;
    }
    if (*tail != '\0') {
        g_sql.finalize(*stmt);
        *stmt = NULL;
        cp_report("Error line %d: sqlite.%s() accepts one SQL statement at a time\n",
                  line, name);
        return 0;
    }
    return 1;
}

static int column_value(sqlite3_stmt *stmt, int column, Value *out) {
    int type = g_sql.column_type(stmt, column);
    if (type == SQL_NULL) {
        *out = value_nil();
        return 1;
    }
    if (type == SQL_INTEGER) {
        *out = integer_value(g_sql.column_int64(stmt, column));
        return 1;
    }
    if (type == SQL_FLOAT) {
        *out = value_float(g_sql.column_double(stmt, column));
        return 1;
    }
    if (type == SQL_TEXT) {
        const unsigned char *text = g_sql.column_text(stmt, column);
        int len = g_sql.column_bytes(stmt, column);
        if (!text && len > 0) return 0;
        *out = value_string((const char *)(text ? text : (const unsigned char *)""),
                            len);
        return 1;
    }
    if (type == SQL_BLOB) {
        const void *blob = g_sql.column_blob(stmt, column);
        int len = g_sql.column_bytes(stmt, column);
        if (!blob && len > 0) return 0;
        *out = value_bytes(blob ? (const char *)blob : "", len);
        return 1;
    }
    return -1;
}

static Value query_db(int line, DbEntry *entry, const char *sql, Value params) {
    sqlite3_stmt *stmt = NULL;
    if (!prepare_one(line, "query", entry->db, sql, &stmt)) cp_abort();
    if (!bind_params(line, "query", entry->db, stmt, params)) {
        g_sql.finalize(stmt);
        cp_abort();
    }

    Value rows = value_collection(VAL_ARRAY);
    int rc;
    while ((rc = g_sql.step(stmt)) == SQL_ROW) {
        Value row = value_collection(VAL_DICT);
        int columns = g_sql.column_count(stmt);
        for (int i = 0; i < columns; i++) {
            const char *key = g_sql.column_name(stmt, i);
            Value cell = value_nil();
            int ok = column_value(stmt, i, &cell);
            if (ok <= 0) {
                value_free(row);
                value_free(rows);
                g_sql.finalize(stmt);
                if (ok < 0)
                    cp_report("Error line %d: sqlite.query() could not read a result value\n",
                              line);
                else
                    cp_report("Error line %d: sqlite.query() could not read a result value\n",
                              line);
                cp_abort();
            }
            value_dict_set(&row, key ? key : "", (int)strlen(key ? key : ""), cell);
        }
        value_array_push(&rows, row);
    }
    if (rc != SQL_DONE) {
        const char *message = g_sql.errmsg(entry->db);
        char copy[256];
        snprintf(copy, sizeof copy, "%s", message ? message : "SQLite query failed");
        value_free(rows);
        g_sql.finalize(stmt);
        cp_report("Error line %d: sqlite.query() failed: %s\n", line, copy);
        cp_abort();
    }
    g_sql.finalize(stmt);
    return rows;
}

static Value execute_db(int line, DbEntry *entry, const char *sql, Value params) {
    sqlite3_stmt *stmt = NULL;
    if (!prepare_one(line, "exec", entry->db, sql, &stmt)) cp_abort();
    if (!bind_params(line, "exec", entry->db, stmt, params)) {
        g_sql.finalize(stmt);
        cp_abort();
    }
    int rc;
    while ((rc = g_sql.step(stmt)) == SQL_ROW) { }
    if (rc != SQL_DONE) {
        const char *message = g_sql.errmsg(entry->db);
        char copy[256];
        snprintf(copy, sizeof copy, "%s", message ? message : "SQLite statement failed");
        g_sql.finalize(stmt);
        cp_report("Error line %d: sqlite.exec() failed: %s\n", line, copy);
        cp_abort();
    }
    g_sql.finalize(stmt);

    Value result = value_collection(VAL_DICT);
    value_dict_set(&result, "changes", 7, value_number(g_sql.changes(entry->db)));
    value_dict_set(&result, "last_id", 7,
                   integer_value(g_sql.last_insert_rowid(entry->db)));
    return result;
}

static Value transaction_call(int line, DbEntry *entry, const char *sql) {
    Value result = execute_db(line, entry, sql, value_nil());
    value_free(result);
    return value_bool(1);
}

Value sqlite_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "open")) {
        need_count(line, "open", argc, 1, 1);
        const char *path = need_string(line, "open", args[0], "path");
        require_sqlite(line, "open");
        sqlite3 *db = NULL;
        int flags = SQL_OPEN_READWRITE | SQL_OPEN_CREATE | SQL_OPEN_FULLMUTEX;
        int rc = g_sql.open_v2(path, &db, flags, NULL);
        if (rc != SQL_OK) {
            const char *message = db ? g_sql.errmsg(db) : "cannot allocate SQLite connection";
            char copy[256];
            snprintf(copy, sizeof copy, "%s", message ? message : "open failed");
            if (db) g_sql.close(db);
            cp_report("Error line %d: sqlite.open() failed: %s\n", line, copy);
            cp_abort();
        }
        g_sql.busy_timeout(db, 5000);
        if (g_database_count >= g_database_cap) {
            g_database_cap = g_database_cap ? g_database_cap * 2 : 8;
            g_databases = realloc(g_databases,
                                  sizeof(DbEntry) * (size_t)g_database_cap);
        }
        if (g_next_id <= 0) {
            g_sql.close(db);
            sql_error(line, "open", "ran out of database handle IDs");
        }
        int id = g_next_id;
        g_next_id = g_next_id == INT_MAX ? 0 : g_next_id + 1;
        g_databases[g_database_count].id = id;
        g_databases[g_database_count].db = db;
        g_database_count++;
        return value_number(id);
    }

    if (fn_is(fn, fnlen, "version")) {
        need_count(line, "version", argc, 0, 0);
        require_sqlite(line, "version");
        typedef const char *(*version_fn)(void);
        version_fn version = NULL;
        *(void **)(&version) = dlsym(g_sql.library, "sqlite3_libversion");
        if (!version) sql_error(line, "version", "could not read SQLite version");
        return value_string(version(), (int)strlen(version()));
    }

    if (fn_is(fn, fnlen, "query") || fn_is(fn, fnlen, "exec")) {
        const char *name = fn_is(fn, fnlen, "query") ? "query" : "exec";
        need_count(line, name, argc, 2, 3);
        require_sqlite(line, name);
        DbEntry *entry = find_db(line, name, args[0]);
        const char *sql = need_string(line, name, args[1], "SQL");
        Value params = argc == 3 ? args[2] : value_nil();
        return name[0] == 'q'
            ? query_db(line, entry, sql, params)
            : execute_db(line, entry, sql, params);
    }

    if (fn_is(fn, fnlen, "begin") ||
        fn_is(fn, fnlen, "commit") ||
        fn_is(fn, fnlen, "rollback")) {
        const char *name = fn_is(fn, fnlen, "begin") ? "begin" :
                           fn_is(fn, fnlen, "commit") ? "commit" : "rollback";
        need_count(line, name, argc, 1, 1);
        require_sqlite(line, name);
        DbEntry *entry = find_db(line, name, args[0]);
        return transaction_call(line, entry,
                                name[0] == 'b' ? "BEGIN" :
                                name[0] == 'c' ? "COMMIT" : "ROLLBACK");
    }

    if (fn_is(fn, fnlen, "close")) {
        need_count(line, "close", argc, 1, 1);
        require_sqlite(line, "close");
        DbEntry *entry = find_db(line, "close", args[0]);
        int rc = g_sql.close(entry->db);
        if (rc != SQL_OK) {
            cp_report("Error line %d: sqlite.close() failed: %s\n",
                      line, g_sql.errmsg(entry->db));
            cp_abort();
        }
        entry->db = NULL;
        return value_bool(1);
    }

    cp_report("Error line %d: module 'sqlite' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}

/* Fork-safety: koneksi SQLite tidak boleh dipakai/di-close di dua proses.
 * Di child, lupakan handle warisan tanpa memanggil sqlite3_close (itu akan
 * mengganggu koneksi parent); handle akan dibebaskan saat child keluar. */
void sqlite_after_fork_child(void) {
    for (int i = 0; i < g_database_count; i++)
        g_databases[i].db = NULL;
    g_database_count = 0;
    g_database_cap = 0;
    free(g_databases);
    g_databases = NULL;
    g_next_id = 1;
}
