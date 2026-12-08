#define _POSIX_C_SOURCE 200809L
#include "fs.h"
#include "error.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FS_MAX_FILE (64U * 1024U * 1024U)

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void fs_error(int line, const char *name, const char *path) {
    cp_report("Error line %d: fs.%s('%s') failed: %s\n",
              line, name, path, strerror(errno));
    cp_abort();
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
    if (value.type != VAL_STRING) {
        cp_report("Error line %d: fs.%s() requires %s to be a string\n",
                  line, name, what);
        cp_abort();
    }
    return value.sval;
}

static Value fs_read(int line, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) fs_error(line, "read", path);

    if (fseek(f, 0, SEEK_END) != 0) {
        int saved = errno;
        fclose(f);
        errno = saved;
        fs_error(line, "read", path);
    }
    long size = ftell(f);
    if (size < 0 || (unsigned long)size > FS_MAX_FILE) {
        fclose(f);
        cp_report("Error line %d: fs.read() file is too large (maximum 64 MiB)\n",
                  line);
        cp_abort();
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        int saved = errno;
        fclose(f);
        errno = saved;
        fs_error(line, "read", path);
    }

    size_t cap = (size_t)size;
    char *buf = malloc(cap + 1);
    if (!buf) {
        fclose(f);
        cp_report("Error line %d: fs.read() out of memory\n", line);
        cp_abort();
    }
    size_t got = fread(buf, 1, cap, f);
    int failed = ferror(f) || got != cap;
    int saved = errno;
    fclose(f);
    if (failed) {
        free(buf);
        errno = saved ? saved : EIO;
        fs_error(line, "read", path);
    }
    if (memchr(buf, '\0', got)) {
        free(buf);
        cp_report("Error line %d: fs.read() cannot return files containing NUL bytes\n",
                  line);
        cp_abort();
    }
    Value result = value_string(buf, (int)got);
    free(buf);
    return result;
}

static Value fs_write(int line, const char *name, const char *path,
                      const char *text, int append) {
    FILE *f = fopen(path, append ? "ab" : "wb");
    if (!f) fs_error(line, name, path);
    size_t len = strlen(text);
    int ok = fwrite(text, 1, len, f) == len;
    int saved = errno;
    if (fclose(f) != 0) {
        ok = 0;
        saved = errno;
    }
    if (!ok) {
        errno = saved ? saved : EIO;
        fs_error(line, name, path);
    }
    return value_bool(1);
}

static Value fs_size(int line, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) fs_error(line, "size", path);
    if (!S_ISREG(st.st_mode)) {
        cp_report("Error line %d: fs.size('%s') is not a regular file\n", line, path);
        cp_abort();
    }
    if (st.st_size < 0 || (long long)st.st_size > 2147483647LL) {
        cp_report("Error line %d: fs.size('%s') is too large\n", line, path);
        cp_abort();
    }
    return value_number((int)st.st_size);
}

static Value fs_mtime(int line, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) fs_error(line, "mtime", path);
    if ((long long)st.st_mtime > 2147483647LL ||
        (long long)st.st_mtime < -2147483647LL - 1) {
        cp_report("Error line %d: fs.mtime('%s') is out of range\n", line, path);
        cp_abort();
    }
    return value_number((int)st.st_mtime);
}

static Value fs_read_range(int line, const char *path, int offset, int length) {
    if (offset < 0 || length < 0) {
        cp_report("Error line %d: fs.read_range() requires non-negative offset and "
                  "length\n", line);
        cp_abort();
    }
    FILE *f = fopen(path, "rb");
    if (!f) fs_error(line, "read_range", path);

    if (fseek(f, 0, SEEK_END) != 0) {
        int saved = errno;
        fclose(f);
        errno = saved;
        fs_error(line, "read_range", path);
    }
    long size = ftell(f);
    if (size < 0) {
        int saved = errno;
        fclose(f);
        errno = saved ? saved : EIO;
        fs_error(line, "read_range", path);
    }
    if ((long)offset > size) {
        fclose(f);
        cp_report("Error line %d: fs.read_range('%s') offset %d is past end of file "
                  "(%ld)\n", line, path, offset, size);
        cp_abort();
    }
    long want = length;
    if (want > size - (long)offset) want = size - (long)offset;
    if (want > (long)FS_MAX_FILE) {
        fclose(f);
        cp_report("Error line %d: fs.read_range() range is too large (maximum 64 MiB)\n",
                  line);
        cp_abort();
    }
    if (fseek(f, (long)offset, SEEK_SET) != 0) {
        int saved = errno;
        fclose(f);
        errno = saved;
        fs_error(line, "read_range", path);
    }

    char *buf = malloc((size_t)want + 1);
    if (!buf) {
        fclose(f);
        cp_report("Error line %d: fs.read_range() out of memory\n", line);
        cp_abort();
    }
    size_t got = fread(buf, 1, (size_t)want, f);
    int failed = ferror(f) || (long)got != want;
    int saved = errno;
    fclose(f);
    if (failed) {
        free(buf);
        errno = saved ? saved : EIO;
        fs_error(line, "read_range", path);
    }
    if (memchr(buf, '\0', got)) {
        free(buf);
        cp_report("Error line %d: fs.read_range() cannot return data containing NUL "
                  "bytes\n", line);
        cp_abort();
    }
    Value result = value_string(buf, (int)got);
    free(buf);
    return result;
}

static Value fs_test_path(const char *path,
                          int want_file, int want_dir) {    struct stat st;
    if (stat(path, &st) != 0) return value_bool(0);
    if (want_file) return value_bool(S_ISREG(st.st_mode));
    if (want_dir) return value_bool(S_ISDIR(st.st_mode));
    return value_bool(1);
}

static Value fs_mkdir(int line, const char *path) {
    if (mkdir(path, 0777) == 0) return value_bool(1);
    if (errno == EEXIST) {
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return value_bool(1);
    }
    fs_error(line, "mkdir", path);
    return value_bool(0);
}

static Value fs_list(int line, const char *path) {
    DIR *dir = opendir(path);
    if (!dir) fs_error(line, "list", path);
    Value result = value_collection(VAL_ARRAY);
    errno = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        value_array_push(&result,
                         value_string(entry->d_name, (int)strlen(entry->d_name)));
    }
    int saved = errno;
    closedir(dir);
    if (saved != 0) {
        value_free(result);
        errno = saved;
        fs_error(line, "list", path);
    }
    return result;
}

Value fs_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "read")) {
        need_count(line, "read", argc, 1);
        return fs_read(line, need_string(line, "read", args[0], "path"));
    }
    if (fn_is(fn, fnlen, "write") || fn_is(fn, fnlen, "append")) {
        const char *name = fn_is(fn, fnlen, "append") ? "append" : "write";
        need_count(line, name, argc, 2);
        const char *path = need_string(line, name, args[0], "path");
        const char *text = need_string(line, name, args[1], "text");
        return fs_write(line, name, path, text, name[0] == 'a');
    }
    if (fn_is(fn, fnlen, "exists") ||
        fn_is(fn, fnlen, "is_file") ||
        fn_is(fn, fnlen, "is_dir")) {
        const char *name = fn_is(fn, fnlen, "exists") ? "exists" :
                           fn_is(fn, fnlen, "is_file") ? "is_file" : "is_dir";
        need_count(line, name, argc, 1);
        const char *path = need_string(line, name, args[0], "path");
        return fs_test_path(path,
                            strcmp(name, "is_file") == 0,
                            strcmp(name, "is_dir") == 0);
    }
    if (fn_is(fn, fnlen, "mkdir")) {
        need_count(line, "mkdir", argc, 1);
        return fs_mkdir(line, need_string(line, "mkdir", args[0], "path"));
    }
    if (fn_is(fn, fnlen, "remove")) {
        need_count(line, "remove", argc, 1);
        const char *path = need_string(line, "remove", args[0], "path");
        if (remove(path) != 0) fs_error(line, "remove", path);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "rename")) {
        need_count(line, "rename", argc, 2);
        const char *from = need_string(line, "rename", args[0], "source path");
        const char *to = need_string(line, "rename", args[1], "destination path");
        if (rename(from, to) != 0) fs_error(line, "rename", from);
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "size")) {
        need_count(line, "size", argc, 1);
        return fs_size(line, need_string(line, "size", args[0], "path"));
    }
    if (fn_is(fn, fnlen, "mtime")) {
        need_count(line, "mtime", argc, 1);
        return fs_mtime(line, need_string(line, "mtime", args[0], "path"));
    }
    if (fn_is(fn, fnlen, "read_range")) {
        need_count(line, "read_range", argc, 3);
        const char *path = need_string(line, "read_range", args[0], "path");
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
        return fs_read_range(line, path, args[1].ival, args[2].ival);
    }
    if (fn_is(fn, fnlen, "list")) {
        need_count(line, "list", argc, 1);
        return fs_list(line, need_string(line, "list", args[0], "path"));
    }

    cp_report("Error line %d: module 'fs' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}
