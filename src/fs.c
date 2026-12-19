#define _POSIX_C_SOURCE 200809L
#include "fs.h"
#include "async_io.h"
#include "error.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void need_count(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: fs.%s() requires %d argument(s)\n",
                  line, name, want);
        cp_abort();
    }
}

static const char *need_string(int line, const char *name, Value value,
                               const char *what) {
    if (value.type != VAL_STRING && value.type != VAL_BYTES) {
        cp_report("Error line %d: fs.%s() requires %s to be a string or bytes\n",
                  line, name, what);
        cp_abort();
    }
    return value.sval;
}

static const char *need_path(int line, const char *name, Value value,
                             const char *what) {
    const char *path = need_string(line, name, value, what);
    if (memchr(path, '\0', (size_t)value.slen)) {
        cp_report("Error line %d: fs.%s() path must not contain NUL bytes\n",
                  line, name);
        cp_abort();
    }
    return path;
}

static CPIORequest path_request(CPIOOperation operation, const char *path,
                               size_t path_len) {
    CPIORequest request = {
        .operation = operation,
        .a = path,
        .a_len = path_len
    };
    return request;
}

static int execute_or_abort(int line, const char *name, const char *path,
                            CPIORequest *request, CPIOResult *result) {
    if (!cp_io_execute(request, result)) {
        cp_report("Error line %d: fs.%s('%s') failed: worker pool unavailable\n",
                  line, name, path);
        cp_abort();
    }
    if (result->status != CP_WORK_OK) {
        char message[sizeof(result->error)];
        const char *detail = result->error;
        const char *separator = strstr(detail, ": ");
        if (separator) detail = separator + 2;
        snprintf(message, sizeof(message), "%s",
                 *detail ? detail : "worker operation failed");
        cp_io_result_clear(result);
        cp_report("Error line %d: fs.%s('%s') failed: %s\n",
                  line, name, path, message);
        cp_abort();
    }
    return 1;
}

static Value read_result(int line, const char *name, const char *path,
                         CPIORequest *request) {
    CPIOResult result;
    execute_or_abort(line, name, path, request, &result);
    Value value = value_bytes(result.data ? (const char *)result.data : "",
                              (int)result.data_len);
    cp_io_result_clear(&result);
    return value;
}

Value fs_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "read")) {
        need_count(line, "read", argc, 1);
        const char *path = need_path(line, "read", args[0], "path");
        CPIORequest request = path_request(CP_IO_FS_READ, path,
                                          (size_t)args[0].slen);
        return read_result(line, "read", path, &request);
    }
    if (fn_is(fn, fnlen, "write") || fn_is(fn, fnlen, "append")) {
        const char *name = fn_is(fn, fnlen, "append") ? "append" : "write";
        need_count(line, name, argc, 2);
        const char *path = need_path(line, name, args[0], "path");
        const char *text = need_string(line, name, args[1], "text");
        CPIORequest request = path_request(
            name[0] == 'a' ? CP_IO_FS_APPEND : CP_IO_FS_WRITE,
            path, (size_t)args[0].slen);
        request.b = text;
        request.b_len = (size_t)args[1].slen;
        CPIOResult result;
        execute_or_abort(line, name, path, &request, &result);
        cp_io_result_clear(&result);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "exists") ||
        fn_is(fn, fnlen, "is_file") ||
        fn_is(fn, fnlen, "is_dir") ||
        fn_is(fn, fnlen, "is_symlink")) {
        const char *name = fn_is(fn, fnlen, "exists") ? "exists" :
                           fn_is(fn, fnlen, "is_file") ? "is_file" :
                           fn_is(fn, fnlen, "is_dir") ? "is_dir" : "is_symlink";
        CPIOOperation operation = fn_is(fn, fnlen, "exists") ? CP_IO_FS_EXISTS :
                                  fn_is(fn, fnlen, "is_file") ? CP_IO_FS_IS_FILE :
                                  fn_is(fn, fnlen, "is_dir") ? CP_IO_FS_IS_DIR :
                                  CP_IO_FS_IS_SYMLINK;
        need_count(line, name, argc, 1);
        const char *path = need_path(line, name, args[0], "path");
        CPIORequest request = path_request(operation, path,
                                          (size_t)args[0].slen);
        CPIOResult result;
        execute_or_abort(line, name, path, &request, &result);
        int64_t value = result.code;
        cp_io_result_clear(&result);
        return value_bool(value != 0);
    }
    if (fn_is(fn, fnlen, "mkdir")) {
        need_count(line, "mkdir", argc, 1);
        const char *path = need_path(line, "mkdir", args[0], "path");
        CPIORequest request = path_request(CP_IO_FS_MKDIR, path,
                                          (size_t)args[0].slen);
        CPIOResult result;
        execute_or_abort(line, "mkdir", path, &request, &result);
        cp_io_result_clear(&result);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "remove")) {
        need_count(line, "remove", argc, 1);
        const char *path = need_path(line, "remove", args[0], "path");
        CPIORequest request = path_request(CP_IO_FS_REMOVE, path,
                                          (size_t)args[0].slen);
        CPIOResult result;
        execute_or_abort(line, "remove", path, &request, &result);
        cp_io_result_clear(&result);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "rename")) {
        need_count(line, "rename", argc, 2);
        const char *from = need_path(line, "rename", args[0], "source path");
        const char *to = need_path(line, "rename", args[1], "destination path");
        CPIORequest request = path_request(CP_IO_FS_RENAME, from,
                                          (size_t)args[0].slen);
        request.b = to;
        request.b_len = (size_t)args[1].slen;
        CPIOResult result;
        execute_or_abort(line, "rename", from, &request, &result);
        cp_io_result_clear(&result);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "size") || fn_is(fn, fnlen, "mtime")) {
        const char *name = fn_is(fn, fnlen, "size") ? "size" : "mtime";
        need_count(line, name, argc, 1);
        const char *path = need_path(line, name, args[0], "path");
        CPIORequest request = path_request(
            name[0] == 's' ? CP_IO_FS_SIZE : CP_IO_FS_MTIME,
            path, (size_t)args[0].slen);
        CPIOResult result;
        execute_or_abort(line, name, path, &request, &result);
        int64_t number = result.code;
        cp_io_result_clear(&result);
        return value_number(number);
    }
    if (fn_is(fn, fnlen, "read_range")) {
        need_count(line, "read_range", argc, 3);
        const char *path = need_path(line, "read_range", args[0], "path");
        if (args[1].type != VAL_NUMBER) {
            cp_report("Error line %d: fs.read_range() requires offset to be a number\n",
                      line);
            cp_abort();
        }
        if (args[2].type != VAL_NUMBER) {
            cp_report("Error line %d: fs.read_range() requires length to be a number\n",
                      line);
            cp_abort();
        }
        if (args[1].ival < 0 || args[2].ival < 0) {
            cp_report("Error line %d: fs.read_range() requires non-negative offset and "
                      "length\n", line);
            cp_abort();
        }
        CPIORequest request = path_request(CP_IO_FS_READ_RANGE, path,
                                          (size_t)args[0].slen);
        request.x = args[1].ival;
        request.y = args[2].ival;
        return read_result(line, "read_range", path, &request);
    }
    if (fn_is(fn, fnlen, "truncate")) {
        need_count(line, "truncate", argc, 2);
        const char *path = need_path(line, "truncate", args[0], "path");
        if (args[1].type != VAL_NUMBER) {
            cp_report("Error line %d: fs.truncate() requires size to be a number\n",
                      line);
            cp_abort();
        }
        if (args[1].ival < 0) {
            cp_report("Error line %d: fs.truncate() requires size to be non-negative\n",
                      line);
            cp_abort();
        }
        CPIORequest request = path_request(CP_IO_FS_TRUNCATE, path,
                                          (size_t)args[0].slen);
        request.x = args[1].ival;
        CPIOResult result;
        execute_or_abort(line, "truncate", path, &request, &result);
        cp_io_result_clear(&result);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "chmod")) {
        need_count(line, "chmod", argc, 2);
        const char *path = need_path(line, "chmod", args[0], "path");
        if (args[1].type != VAL_NUMBER) {
            cp_report("Error line %d: fs.chmod() requires mode to be a number\n", line);
            cp_abort();
        }
        if (args[1].ival < 0 || args[1].ival > 07777) {
            cp_report("Error line %d: fs.chmod() requires mode between 0 and 07777\n",
                      line);
            cp_abort();
        }
        CPIORequest request = path_request(CP_IO_FS_CHMOD, path,
                                          (size_t)args[0].slen);
        request.x = args[1].ival;
        CPIOResult result;
        execute_or_abort(line, "chmod", path, &request, &result);
        cp_io_result_clear(&result);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "write_atomic")) {
        need_count(line, "write_atomic", argc, 2);
        const char *path = need_path(line, "write_atomic", args[0], "path");
        const char *text = need_string(line, "write_atomic", args[1], "text");
        CPIORequest request = path_request(CP_IO_FS_WRITE_ATOMIC, path,
                                          (size_t)args[0].slen);
        request.b = text;
        request.b_len = (size_t)args[1].slen;
        CPIOResult result;
        execute_or_abort(line, "write_atomic", path, &request, &result);
        cp_io_result_clear(&result);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "list")) {
        need_count(line, "list", argc, 1);
        const char *path = need_path(line, "list", args[0], "path");
        CPIORequest request = path_request(CP_IO_FS_LIST, path,
                                          (size_t)args[0].slen);
        CPIOResult result;
        execute_or_abort(line, "list", path, &request, &result);
        Value entries = value_collection(VAL_ARRAY);
        size_t offset = 0;
        while (offset < result.data_len) {
            const unsigned char *end = memchr(result.data + offset, 0,
                                               result.data_len - offset);
            if (!end) {
                cp_io_result_clear(&result);
                value_free(entries);
                cp_report("Error line %d: fs.list() received invalid worker data\n",
                          line);
                cp_abort();
            }
            size_t len = (size_t)(end - (result.data + offset));
            value_array_push(&entries,
                             value_string((const char *)result.data + offset,
                                          (int)len));
            offset += len + 1;
        }
        cp_io_result_clear(&result);
        return entries;
    }
    if (fn_is(fn, fnlen, "realpath")) {
        need_count(line, "realpath", argc, 1);
        const char *path = need_path(line, "realpath", args[0], "path");
        CPIORequest request = path_request(CP_IO_FS_REALPATH, path,
                                          (size_t)args[0].slen);
        CPIOResult result;
        if (!cp_io_execute(&request, &result)) {
            cp_report("Error line %d: fs.realpath('%s') failed: worker pool unavailable\n",
                      line, path);
            cp_abort();
        }
        if (result.status != CP_WORK_OK) {
            cp_io_result_clear(&result);
            return value_nil();
        }
        Value resolved = value_string((const char *)result.data, (int)result.data_len);
        cp_io_result_clear(&result);
        return resolved;
    }
    if (fn_is(fn, fnlen, "stat")) {
        need_count(line, "stat", argc, 1);
        const char *path = need_path(line, "stat", args[0], "path");
        CPIORequest request = path_request(CP_IO_FS_STAT, path,
                                          (size_t)args[0].slen);
        CPIOResult result;
        execute_or_abort(line, "stat", path, &request, &result);
        if (result.data_len != sizeof(CPIOStat)) {
            cp_io_result_clear(&result);
            cp_report("Error line %d: fs.stat() received invalid worker data\n", line);
            cp_abort();
        }
        CPIOStat info;
        memcpy(&info, result.data, sizeof(info));
        cp_io_result_clear(&result);
        Value dict = value_collection(VAL_DICT);
        value_dict_set(&dict, "mode", 4, value_number(info.mode));
        value_dict_set(&dict, "size", 4, value_number(info.size));
        value_dict_set(&dict, "mtime", 5, value_number(info.mtime));
        value_dict_set(&dict, "is_file", 7, value_bool(info.is_file));
        value_dict_set(&dict, "is_dir", 6, value_bool(info.is_dir));
        value_dict_set(&dict, "is_symlink", 10, value_bool(info.is_symlink));
        return dict;
    }

    cp_report("Error line %d: module 'fs' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}
