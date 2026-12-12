#define _POSIX_C_SOURCE 200809L
#include "shell.h"
#include "error.h"
#include "context.h"
#include "async_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CP_TLS char g_error[256] = "";

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

static void need(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: shell.%s() requires %d argument(s)\n", line, name, want);
        cp_abort();
    }
}

static void need_string(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_STRING) {
        cp_report("Error line %d: shell.%s() requires %s to be a string\n", line, name, what);
        cp_abort();
    }
}

/* jalankan cmd lewat /bin/sh -c; return dictionary hasil, atau nil kalau gagal
 * (pesan ada di g_error). */
static Value run_command(const char *cmd) {
    CPIORequest request = {
        .operation = CP_IO_SHELL_RUN,
        .a = cmd,
        .a_len = strlen(cmd)
    };
    CPIOResult worker_result;
    if (cp_io_execute(&request, &worker_result)) {
        g_error[0] = '\0';
        if (worker_result.status != CP_WORK_OK) {
            snprintf(g_error, sizeof g_error, "%.*s",
                     (int)sizeof(g_error) - 1,
                     worker_result.error[0] ? worker_result.error : "command failed");
            cp_io_result_clear(&worker_result);
            return value_nil();
        }
        Value result = value_collection(VAL_DICT);
        value_dict_set(&result, "status", 6, value_number(worker_result.code));
        value_dict_set(&result, "out", 3,
                       value_string(worker_result.data ?
                                        (const char *)worker_result.data : "",
                                    (int)worker_result.data_len));
        value_dict_set(&result, "err", 3,
                       value_string(worker_result.aux ?
                                        (const char *)worker_result.aux : "",
                                    (int)worker_result.aux_len));
        value_dict_set(&result, "ok", 2,
                       value_bool(worker_result.code == 0));
        cp_io_result_clear(&worker_result);
        return result;
    }

    snprintf(g_error, sizeof g_error, "worker pool unavailable");
    return value_nil();
}

/* jalankan command tanpa pipe; stdout/stderr mewarisi terminal pemanggil */
static Value exec_command(const char *cmd) {
    CPIORequest request = {
        .operation = CP_IO_SHELL_EXEC,
        .a = cmd,
        .a_len = strlen(cmd)
    };
    CPIOResult worker_result;
    if (cp_io_execute(&request, &worker_result)) {
        g_error[0] = '\0';
        if (worker_result.status != CP_WORK_OK) {
            snprintf(g_error, sizeof g_error, "%.*s",
                     (int)sizeof(g_error) - 1,
                     worker_result.error[0] ? worker_result.error : "command failed");
            cp_io_result_clear(&worker_result);
            return value_nil();
        }
        int64_t code = worker_result.code;
        cp_io_result_clear(&worker_result);
        return value_number(code);
    }

    snprintf(g_error, sizeof g_error, "worker pool unavailable");
    return value_nil();
}

/* cari `name` di PATH; return path (string) atau nil */
static Value which_command(const char *name) {
    if (!*name) return value_nil();

    const char *path = getenv("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin";
    CPIORequest request = {
        .operation = CP_IO_SHELL_WHICH,
        .a = name,
        .a_len = strlen(name),
        .b = path,
        .b_len = strlen(path)
    };
    CPIOResult worker_result;
    if (cp_io_execute(&request, &worker_result)) {
        if (worker_result.status != CP_WORK_OK) {
            cp_io_result_clear(&worker_result);
            return value_nil();
        }
        Value result = worker_result.code ?
            value_string((const char *)worker_result.data,
                         (int)worker_result.data_len) : value_nil();
        cp_io_result_clear(&worker_result);
        return result;
    }
    return value_nil();
}

Value shell_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "exec")) {
        need(line, "exec", argc, 1);
        need_string(line, "exec", args[0], "cmd");
        Value r = exec_command(args[0].sval);
        if (r.type == VAL_NIL) {
            cp_report("Error line %d: shell.exec() failed: %s\n", line, g_error);
            cp_abort();
        }
        return r;
    }
    if (fn_is(fn, fnlen, "run")) {
        need(line, "run", argc, 1);
        need_string(line, "run", args[0], "cmd");
        Value r = run_command(args[0].sval);
        if (r.type == VAL_NIL) {
            cp_report("Error line %d: shell.run() failed: %s\n", line, g_error);
            cp_abort();
        }
        return r;
    }
    if (fn_is(fn, fnlen, "which")) {
        need(line, "which", argc, 1);
        need_string(line, "which", args[0], "name");
        return which_command(args[0].sval);
    }

    cp_report("Error line %d: module 'shell' has no function '%.*s'\n", line, fnlen, fn);
    cp_abort();
}
