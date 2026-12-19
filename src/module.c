#define _XOPEN_SOURCE 700
#include "module.h"
#include "error.h"
#include "parser.h"
#include "eval.h"
#include "context.h"
#include "coroutine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* Awalan instalasi, diisi dari Makefile (make install PREFIX=...) */
#ifndef CPLUS_PREFIX
#define CPLUS_PREFIX "/usr/local"
#endif

/* ---------- cache modul yang sudah dimuat ---------- */
typedef struct {
    char path[PATH_MAX];   /* path absolut hasil realpath */
    Env *env;
    int  loading;          /* 1 = sedang dimuat (deteksi import melingkar) */
} Loaded;

/* Cache modul dan env modul bawaan adalah resource tingkat proses. Aman
 * dibagi selama hanya satu eksekusi berjalan (model coroutine di B5); worker
 * paralel di B8 harus memakai salinan sendiri. Lihat src/context.h. */
static Loaded *g_mods = NULL;
static int g_mod_count = 0, g_mod_cap = 0;

/* ---------- jalur pencarian ---------- */
static char g_script_dir[PATH_MAX] = ".";   /* folder proyek (script utama) */
static char g_main_path[PATH_MAX] = "";     /* file skrip utama (realpath), kosong untuk -e/REPL */
static char g_user_modules[PATH_MAX] = "";
/* Library standar dicari berurutan di:
 *   1. $CPLUS_HOME/lib                (override manual)
 *   2. <folder binary>/lib            (hasil unzip / build di tempat)
 *   3. <folder binary>/../share/cplus/lib  (layout bin/ + share/, relocatable)
 *   4. <PREFIX>/share/cplus/lib       (hasil make install)            */
#define LIB_DIRS 4
static char g_lib_dirs[LIB_DIRS][PATH_MAX + 32];

/* Per-eksekusi: folder file yang sedang dijalankan, dipakai untuk me-resolve
 * import relatif. Thread baru mulai kosong lalu diisi dari g_script_dir. */
static CP_TLS char g_cur_dir[PATH_MAX];

static void cur_dir_ensure(void) {
    if (!g_cur_dir[0] && g_script_dir[0])
        snprintf(g_cur_dir, sizeof g_cur_dir, "%s", g_script_dir);
}

static void dir_of(const char *path, char *out, size_t cap) {
    const char *slash = strrchr(path, '/');
    if (!slash)          { snprintf(out, cap, "."); return; }
    if (slash == path)   { snprintf(out, cap, "/"); return; }
    snprintf(out, cap, "%.*s", (int)(slash - path), path);
}

void module_init(const char *argv0, const char *script_path) {
    char exe[PATH_MAX];
    ssize_t k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (k > 0) {
        exe[k] = '\0';
    } else if (!realpath(argv0, exe)) {
        snprintf(exe, sizeof(exe), "%s", argv0);
    }
    char exedir[PATH_MAX];
    dir_of(exe, exedir, sizeof(exedir));
    const char *home = getenv("CPLUS_HOME");
    const char *user_home = getenv("HOME");
    if (home && *home) snprintf(g_lib_dirs[0], sizeof(g_lib_dirs[0]), "%s/lib", home);
    else               g_lib_dirs[0][0] = '\0';
    snprintf(g_lib_dirs[1], sizeof(g_lib_dirs[1]), "%s/lib", exedir);
    snprintf(g_lib_dirs[2], sizeof(g_lib_dirs[2]), "%s/../share/cplus/lib", exedir);
    snprintf(g_lib_dirs[3], sizeof(g_lib_dirs[3]), "%s/share/cplus/lib", CPLUS_PREFIX);
    if (user_home && *user_home)
        snprintf(g_user_modules, sizeof(g_user_modules), "%s/.local/share/cplus/modules", user_home);
    else
        g_user_modules[0] = '\0';

    if (script_path) {
        char d[PATH_MAX];
        dir_of(script_path, d, sizeof(d));
        if (!realpath(d, g_script_dir)) snprintf(g_script_dir, sizeof(g_script_dir), "%s", d);
        if (!realpath(script_path, g_main_path))
            snprintf(g_main_path, sizeof(g_main_path), "%s", script_path);
    } else {
        snprintf(g_script_dir, sizeof(g_script_dir), ".");
        g_main_path[0] = '\0';
    }
    snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", g_script_dir);
}

/* ---------- modul bawaan (ditulis dalam C) ---------- */
static const char *NATIVE_NAMES[] = {
    "http", "time", "datetime", "json", "env", "shell", "net", "fs",
    "crypto", "uuid", "secret", "inquirer_native", "sqlite_native",
    "threading", "supervisor_native", "regex", "process", "binary", "csv",
    "compression_native",
    "multiprocessing_native", "argparse"
};
#define NATIVE_COUNT ((int)(sizeof NATIVE_NAMES / sizeof NATIVE_NAMES[0]))
static Env *g_native_envs[NATIVE_COUNT];

/* return 1 kalau spec adalah modul bawaan dan sudah didaftarkan ke `into` */
static int import_native(const char *spec, Env *into) {
    for (int i = 0; i < NATIVE_COUNT; i++) {
        if (strcmp(spec, NATIVE_NAMES[i]) != 0) continue;
        if (!g_native_envs[i]) {
            g_native_envs[i] = env_new(NULL);
            g_native_envs[i]->native = NATIVE_NAMES[i];
        }
        env_define(into, spec, (int)strlen(spec), value_module(g_native_envs[i]));
        return 1;
    }
    return 0;
}

/* return: 1 ketemu (path absolut di out), 0 tidak ketemu, -1 path terlarang */
static int resolve(const char *spec, char *out) {
    char cand[2 * PATH_MAX + 64];
    size_t sl = strlen(spec);
    const char *ext = (sl > 3 && strcmp(spec + sl - 3, ".cp") == 0) ? "" : ".cp";

    /* tahap 2: path relatif ke file yang sedang jalan */
    if (strncmp(spec, "./", 2) == 0 || strncmp(spec, "../", 3) == 0) {
        snprintf(cand, sizeof(cand), "%s/%s%s", g_cur_dir, spec, ext);
        return realpath(cand, out) != NULL;
    }

    /* nama polos: tidak boleh absolut / naik folder */
    if (spec[0] == '/' || strstr(spec, "..")) return -1;

    /* tahap 1: library standar dulu (lihat daftar g_lib_dirs) */
    for (int i = 0; i < LIB_DIRS; i++) {
        if (!g_lib_dirs[i][0]) continue;
        snprintf(cand, sizeof(cand), "%s/%s%s", g_lib_dirs[i], spec, ext);
        if (realpath(cand, out)) return 1;
    }

    /* tahap 2: modul proyek (modules/ di folder script utama) */
    snprintf(cand, sizeof(cand), "%s/modules/%s%s", g_script_dir, spec, ext);
    if (realpath(cand, out)) return 1;

    /* tahap 3: modul yang dipasang untuk pengguna ini */
    if (g_user_modules[0]) {
        snprintf(cand, sizeof(cand), "%s/%s%s", g_user_modules, spec, ext);
        if (realpath(cand, out)) return 1;
    }
    return 0;
}

static char *read_all(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc(size + 1);
    size_t got = fread(buf, 1, size, f);
    buf[got] = '\0';
    fclose(f);
    return buf;
}

static void module_checkpoint_resume(void *unused) {
    (void)unused;
    cp_co_checkpoint_resume();
}

/* nama modul = basename file tanpa folder & ekstensi ".cp" */
static int module_base_name(const char *path, const char **base) {
    const char *slash = strrchr(path, '/');
    const char *b = slash ? slash + 1 : path;
    int blen = (int)strlen(b);
    if (blen > 3 && strcmp(b + blen - 3, ".cp") == 0) blen -= 3;
    *base = b;
    return blen;
}

/* Muat path yang sudah absolute (hasil realpath) ke cache modul. */
static int module_load_resolved(const char *path, int line) {
    for (int i = 0; i < g_mod_count; i++) {
        if (strcmp(g_mods[i].path, path) == 0) {
            if (g_mods[i].loading) {
                cp_report("Error line %d: circular import of \"%s\"\n", line, path);
                cp_abort();
            }
            return i;
        }
    }

    char *src = read_all(path);   /* sengaja tidak di-free: AST menunjuk ke sini */
    if (!src) {
        cp_report("Error line %d: failed to read %s\n", line, path);
        cp_abort();
    }
    if (g_mod_count >= g_mod_cap) {
        g_mod_cap = g_mod_cap ? g_mod_cap * 2 : 8;
        g_mods = realloc(g_mods, sizeof(Loaded) * g_mod_cap);
    }
    int idx = g_mod_count++;
    snprintf(g_mods[idx].path, sizeof(g_mods[idx].path), "%s", path);
    g_mods[idx].env = env_new(NULL);
    g_mods[idx].loading = 1;

    /* __name__ modul = nama file tanpa .cp; guard __main__ tidak jalan. */
    const char *base = NULL;
    int blen = module_base_name(path, &base);
    env_define(g_mods[idx].env, "__name__", 8, value_string(base, blen));

    CPErrorSource previous_source;
    cp_error_source_get(&previous_source);
    cp_error_source_set(path, src);
    Node *prog = parse(src);
    char saved[PATH_MAX];
    snprintf(saved, sizeof(saved), "%s", g_cur_dir);
    dir_of(path, g_cur_dir, sizeof(g_cur_dir));
    /* Module cache/env are process-shared. Keep module initialization
     * atomic with respect to coroutine checkpoints, even though ordinary
     * script evaluation is cooperatively scheduled. */
    cp_co_checkpoint_suspend();
    cp_cleanup_push(module_checkpoint_resume, NULL);
    eval_program(prog, g_mods[idx].env);
    cp_cleanup_pop(1);
    cp_error_source_restore(&previous_source);
    snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", saved);

    g_mods[idx].loading = 0;   /* cache modul menahan ref dari env_new */
    return idx;
}

void module_import(Node *n, Env *into) {
    cur_dir_ensure();
    char spec[PATH_MAX];
    int len = n->length < (int)sizeof(spec) - 1 ? n->length : (int)sizeof(spec) - 1;
    memcpy(spec, n->start, len);
    spec[len] = '\0';

    if (import_native(spec, into)) return;   /* modul bawaan didahulukan */

    char path[PATH_MAX];
    int r = resolve(spec, path);
    if (r < 0) {
        cp_report("Error line %d: invalid import \"%s\" (absolute paths and '..' are not allowed)\n", n->line, spec);
        cp_abort();
    }
    if (r == 0) {
        cp_report("Error line %d: module \"%s\" not found (searched in lib/, modules/, and relative path)\n", n->line, spec);
        cp_abort();
    }

    int idx = module_load_resolved(path, n->line);

    const char *base = NULL;
    int blen = module_base_name(path, &base);
    env_define(into, base, blen, value_module(g_mods[idx].env));
}

Env *module_env_for_file(const char *path) {
    cur_dir_ensure();
    if (!path || !*path) return NULL;
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) return NULL;
    int idx = module_load_resolved(resolved, 1);
    return g_mods[idx].env;
}

void module_mark(ModMark *m) {
    cur_dir_ensure();
    m->count = g_mod_count;
    snprintf(m->dir, sizeof m->dir, "%s", g_cur_dir);
}

void module_rollback(const ModMark *m) {
    if (g_mod_count > m->count) g_mod_count = m->count;
    snprintf(g_cur_dir, sizeof g_cur_dir, "%s", m->dir);
}

void module_reset(void) {
    /* buang modul yang gagal dimuat (loading masih 1) */
    while (g_mod_count > 0 && g_mods[g_mod_count - 1].loading) g_mod_count--;
    snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", g_script_dir);
}

/* Spawn: path absolut skrip utama; NULL bila tidak ada (-e/REPL). */
const char *module_main_path(void) {
    return g_main_path[0] ? g_main_path : NULL;
}

/* Fork-safety: fork bisa terjadi saat import sedang berjalan; flag loading
 * warisan harus dibersihkan agar import di child tidak dianggap melingkar. */
void module_after_fork_child(void) {
    for (int i = 0; i < g_mod_count; i++)
        g_mods[i].loading = 0;
}
