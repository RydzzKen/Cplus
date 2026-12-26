#define _XOPEN_SOURCE 700
#include "module.h"
#include "error.h"
#include "parser.h"
#include "eval.h"
#include "context.h"
#include "coroutine.h"
#include "bytecode.h"
#include "compiler.h"
#include "vm.h"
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
static ModuleRunner g_module_runner = NULL;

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

/* return env modul bawaan untuk spec, atau NULL kalau bukan modul bawaan */
static Env *native_env_for(const char *spec) {
    for (int i = 0; i < NATIVE_COUNT; i++) {
        if (strcmp(spec, NATIVE_NAMES[i]) != 0) continue;
        if (!g_native_envs[i]) {
            g_native_envs[i] = env_new(NULL);
            g_native_envs[i]->native = NATIVE_NAMES[i];
        }
        return g_native_envs[i];
    }
    return NULL;
}

/* return 1 kalau spec adalah modul bawaan dan sudah didaftarkan ke `into` */
static int import_native(const char *spec, Env *into) {
    Env *native = native_env_for(spec);
    if (!native) return 0;
    env_define(into, spec, (int)strlen(spec), value_module(native));
    return 1;
}

/* return: 1 ketemu (path absolut di out), 0 tidak ketemu, -1 path terlarang */
static int has_cp_suffix(const char *s) {
    size_t n = strlen(s);
    return n > 3 && strcmp(s + n - 3, ".cp") == 0;
}

/* Spec non-relatif tidak boleh absolut atau keluar folder. Segmen kosong,
 * "." dan ".." ditolak supaya path tidak bisa dipakai untuk traversal. */
static int valid_plain_spec(const char *spec) {
    if (!spec[0] || spec[0] == '/') return 0;
    const char *part = spec;
    for (const char *p = spec;; p++) {
        if (*p && *p != '/') continue;
        size_t len = (size_t)(p - part);
        if (len == 0 || (len == 1 && part[0] == '.') ||
            (len == 2 && part[0] == '.' && part[1] == '.'))
            return 0;
        if (!*p) break;
        part = p + 1;
    }
    return 1;
}

static int try_candidate(const char *root, const char *rel, char *out) {
    char cand[2 * PATH_MAX + 64];
    int n = snprintf(cand, sizeof cand, "%s/%s", root, rel);
    if (n < 0 || n >= (int)sizeof cand) return 0;
    return realpath(cand, out) != NULL;
}

/* Cari satu spec di satu root. Urutan:
 *   1. path bertitik (rich.panel -> rich/panel.cp lalu rich/panel/__init__.cp)
 *   2. file datar (rich.panel.cp) dan paket datar (rich.panel/__init__.cp)
 *      untuk kompatibilitas modul satu-file lama.
 */
static int resolve_in_root(const char *root, const char *rel, char *out) {
    char mapped[PATH_MAX];
    int mapped_ok = 0;

    if (!strchr(rel, '/') && strchr(rel, '.') && !has_cp_suffix(rel)) {
        if (strlen(rel) >= sizeof mapped) return 0;
        size_t j = 0;
        int bad = 0;
        for (size_t i = 0; rel[i]; i++) {
            if (rel[i] == '.') {
                if (i == 0 || rel[i + 1] == '.' || rel[i + 1] == '\0') {
                    bad = 1;
                    break;
                }
                mapped[j++] = '/';
            } else {
                mapped[j++] = rel[i];
            }
        }
        if (!bad) {
            mapped[j] = '\0';
            mapped_ok = 1;
            char cand[PATH_MAX + 16];
            if (snprintf(cand, sizeof cand, "%s.cp", mapped) < (int)sizeof cand &&
                try_candidate(root, cand, out))
                return 1;
            if (snprintf(cand, sizeof cand, "%s/__init__.cp", mapped) < (int)sizeof cand &&
                try_candidate(root, cand, out))
                return 1;
        }
    }

    if (!has_cp_suffix(rel)) {
        char cand[PATH_MAX + 16];
        if (snprintf(cand, sizeof cand, "%s.cp", rel) < (int)sizeof cand &&
            try_candidate(root, cand, out))
            return 1;
        if (snprintf(cand, sizeof cand, "%s/__init__.cp", rel) < (int)sizeof cand &&
            try_candidate(root, cand, out))
            return 1;
    } else if (try_candidate(root, rel, out)) {
        return 1;
    }
    (void)mapped_ok;
    return 0;
}

static int resolve(const char *spec, char *out) {
    if (!spec[0]) return -1;

    /* path relatif ke file yang sedang jalan */
    if (strncmp(spec, "./", 2) == 0 || strncmp(spec, "../", 3) == 0) {
        const char *rel = spec;
        if (strncmp(rel, "./", 2) == 0) rel += 2;
        return resolve_in_root(g_cur_dir, rel, out);
    }

    /* nama polos: tidak boleh absolut / naik folder */
    if (!valid_plain_spec(spec)) return -1;

    /* tahap 1: library standar dulu (lihat daftar g_lib_dirs) */
    for (int i = 0; i < LIB_DIRS; i++) {
        if (!g_lib_dirs[i][0]) continue;
        if (resolve_in_root(g_lib_dirs[i], spec, out)) return 1;
    }

    /* tahap 2: modul proyek (modules/ di folder script utama) */
    {
        char root[PATH_MAX + 32];
        if (snprintf(root, sizeof root, "%s/modules", g_script_dir) <
                (int)sizeof root &&
            resolve_in_root(root, spec, out))
            return 1;
    }

    /* tahap 3: modul yang dipasang untuk pengguna ini */
    if (g_user_modules[0] && resolve_in_root(g_user_modules, spec, out))
        return 1;
    return 0;
}

static char *read_all(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc(size + 1);
    size_t got = fread(buf, 1, size, f);
    buf[got] = '\0';
    fclose(f);
    if (len_out) *len_out = got;
    return buf;
}

static void module_checkpoint_resume(void *unused) {
    (void)unused;
    cp_co_checkpoint_resume();
}

static void module_run(Node *prog, Env *env) {
    if (g_module_runner) g_module_runner(prog, env);
    else eval_program(prog, env);
}

void module_set_runner(ModuleRunner runner) {
    g_module_runner = runner;
}

/* nama modul = basename file tanpa folder & ekstensi ".cp".
 * Untuk paket, entry `__init__.cp` memakai nama folder induknya. */
static int module_base_name(const char *path, const char **base) {
    const char *slash = strrchr(path, '/');
    const char *b = slash ? slash + 1 : path;
    int blen = (int)strlen(b);
    if (blen > 3 && strcmp(b + blen - 3, ".cp") == 0) blen -= 3;
    if (blen == 8 && memcmp(b, "__init__", 8) == 0 && slash) {
        const char *end = slash;
        const char *start = end;
        while (start > path && start[-1] != '/') start--;
        if (end > start) {
            *base = start;
            return (int)(end - start);
        }
    }
    *base = b;
    return blen;
}

/* Daftarkan nama export modul dari AST ke env modul. Parser menjamin
 * `export` hanya muncul di level top-level. */
static void module_register_node_exports(Env *env, Node *prog) {
    if (!prog || prog->type != NODE_PROGRAM) return;
    for (int i = 0; i < prog->stmt_count; i++) {
        Node *st = prog->stmts[i];
        if (st && st->is_exported && st->name && st->name_len > 0)
            env_mark_export(env, st->name, st->name_len);
    }
}

/* Bytecode (termasuk hasil cache .cpc) menyimpan nama export di Program. */
static void module_register_program_exports(Env *env, Program *prog) {
    if (!prog) return;
    for (int i = 0; i < prog->export_count; i++)
        env_mark_export(env, prog->export_names[i], prog->export_lens[i]);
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
    char saved[PATH_MAX];
    snprintf(saved, sizeof(saved), "%s", g_cur_dir);
    dir_of(path, g_cur_dir, sizeof(g_cur_dir));
    /* Module cache/env are process-shared. Keep module initialization
     * atomic with respect to coroutine checkpoints, even though ordinary
     * script evaluation is cooperatively scheduled. */
    cp_co_checkpoint_suspend();
    cp_cleanup_push(module_checkpoint_resume, NULL);

    int vm_mode = (g_module_runner == vm_run_parsed);
    Program *cached = vm_mode ? cpc_cache_load(path) : NULL;
    if (cached) {
        cp_error_source_set(cached->source_path[0] ? cached->source_path : path,
                            cached->source_text ? cached->source_text : "");
        module_register_program_exports(g_mods[idx].env, cached);
        Value r = vm_run_program(cached, g_mods[idx].env);
        value_free(r);
        /* jangan free cached: closure modul bisa mereferensikannya */
    } else {
        size_t src_len = 0;
        char *src = read_all(path, &src_len);   /* sengaja tidak di-free: AST menunjuk ke sini */
        if (!src) {
            cp_report("Error line %d: failed to read %s\n", line, path);
            cp_abort();
        }
        cp_error_source_set(path, src);
        cp_source_check_nul(src, src_len);
        Node *prog = parse(src);
        if (vm_mode) {
            Program *bc = compile_program(prog);
            snprintf(bc->source_path, sizeof bc->source_path, "%s", path);
            bc->source_text = src;
            cpc_cache_store(path, bc);
            module_register_program_exports(g_mods[idx].env, bc);
            Value r = vm_run_program(bc, g_mods[idx].env);
            value_free(r);
            /* jangan free bc/src */
        } else {
            module_register_node_exports(g_mods[idx].env, prog);
            module_run(prog, g_mods[idx].env);
        }
    }

    cp_cleanup_pop(1);
    cp_error_source_restore(&previous_source);
    snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", saved);

    g_mods[idx].loading = 0;   /* cache modul menahan ref dari env_new */
    return idx;
}

static Env *module_env_resolved_line(int line, const char *spec) {
    Env *native = native_env_for(spec);
    if (native) return native;
    char path[PATH_MAX];
    int r = resolve(spec, path);
    if (r < 0) {
        cp_report("Error line %d: invalid import \"%s\" "
                  "(absolute paths and '..' path segments are not allowed)\n",
                  line, spec);
        cp_abort();
    }
    if (r == 0) {
        cp_report("Error line %d: module \"%s\" not found "
                  "(searched lib/, modules/, and the user modules directory; "
                  "packages use name/__init__.cp)\n", line, spec);
        cp_abort();
    }
    int idx = module_load_resolved(path, line);
    return g_mods[idx].env;
}



void module_import_spec(const char *spec_src, int spec_len,
                        const char *symbol, int symbol_len,
                        const char *alias, int alias_len,
                        Env *into, int line) {
    cur_dir_ensure();
    char spec[PATH_MAX];
    if (spec_len < 0) spec_len = (int)strlen(spec_src ? spec_src : "");
    if (spec_len <= 0 || spec_len >= (int)sizeof spec) {
        cp_report("Error line %d: import requires a non-empty module name\n", line);
        cp_abort();
    }
    memcpy(spec, spec_src, (size_t)spec_len);
    spec[spec_len] = '\0';

    if (symbol) {
        /* from "spec" use SYMBOL [as ALIAS]: hanya simbol yang diikat. */
        Env *mod = module_env_resolved_line(line, spec);
        Value *v = env_get(mod, symbol, symbol_len);
        if (!v) {
            cp_report("Error line %d: module \"%s\" has no symbol \"%.*s\"\n",
                      line, spec, symbol_len, symbol);
            cp_abort();
        }
        if (!env_is_exported(mod, symbol, symbol_len)) {
            cp_report("Error line %d: module \"%s\" does not export symbol \"%.*s\"\n",
                      line, spec, symbol_len, symbol);
            cp_abort();
        }
        const char *bind = alias ? alias : symbol;
        int bind_len = alias ? alias_len : symbol_len;
        env_define(into, bind, bind_len, value_copy(*v));
        return;
    }

    if (import_native(spec, into)) return;   /* modul bawaan didahulukan */

    char path[PATH_MAX];
    int r = resolve(spec, path);
    if (r < 0) {
        cp_report("Error line %d: invalid import \"%s\" "
                  "(absolute paths and '..' path segments are not allowed)\n",
                  line, spec);
        cp_abort();
    }
    if (r == 0) {
        cp_report("Error line %d: module \"%s\" not found "
                  "(searched lib/, modules/, and the user modules directory; "
                  "packages use name/__init__.cp)\n", line, spec);
        cp_abort();
    }
    int idx = module_load_resolved(path, line);

    const char *base = NULL;
    int blen = module_base_name(path, &base);
    env_define(into, base, blen, value_module(g_mods[idx].env));
}

void module_import(Node *n, Env *into) {
    if (n->symbol_count <= 0) {
        module_import_spec(n->start, n->length, NULL, 0, NULL, 0, into, n->line);
        return;
    }
    for (int i = 0; i < n->symbol_count; i++) {
        const char *alias = n->aliases ? n->aliases[i] : NULL;
        int alias_len = (n->alias_lens && alias) ? n->alias_lens[i] : 0;
        module_import_spec(n->start, n->length,
                           n->symbols[i], n->symbol_lens[i],
                           alias, alias_len,
                           into, n->line);
    }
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
