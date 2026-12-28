#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "parser.h"
#include "eval.h"
#include "env.h"
#include "module.h"
#include "package.h"
#include "upgrade.h"
#include "error.h"
#include "coroutine.h"
#include "async_io.h"
#include "multiprocessing_native.h"
#include "process.h"
#include "compiler.h"
#include "vm.h"
#include <errno.h>
#include <unistd.h>

#ifndef CPLUS_VERSION
#define CPLUS_VERSION "0.0.0"
#endif

/* ============================================================
 * Baca seluruh isi file ke buffer (di-malloc, caller free)
 * ============================================================ */
static char *read_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cplus: cannot open '%s': %s\n", path, strerror(errno)); exit(1); }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc(size + 1);
    if (!buf) { perror("malloc"); exit(1); }
    size_t got = fread(buf, 1, size, f);
    buf[got] = '\0';
    fclose(f);
    if (len_out) *len_out = got;
    return buf;
}

static char *read_stdin(size_t *len_out) {
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { perror("malloc"); exit(1); }

    int c;
    while ((c = fgetc(stdin)) != EOF) {
        if (len + 1 >= cap) {
            if (cap > (size_t)-1 / 2) {
                free(buf);
                fprintf(stderr, "cplus: standard input is too large\n");
                exit(1);
            }
            size_t next = cap * 2;
            char *grown = realloc(buf, next);
            if (!grown) { free(buf); perror("realloc"); exit(1); }
            buf = grown;
            cap = next;
        }
        buf[len++] = (char)c;
    }
    if (ferror(stdin)) { free(buf); perror("cplus: read stdin"); exit(1); }
    buf[len] = '\0';
    if (len_out) *len_out = len;
    return buf;
}

/* ============================================================
 * REPL
 * ============================================================ */

/* true kalau baris (setelah di-trim) persis `word` */
static int line_is(const char *line, const char *word) {
    while (*line == ' ' || *line == '\t') line++;
    size_t n = strlen(word);
    if (strncmp(line, word, n) != 0) return 0;
    line += n;
    while (*line == ' ' || *line == '\t' || *line == '\r' || *line == '\n') line++;
    return *line == '\0';
}

/* pindai satu baris: kedalaman '{' dan kutip yang masih terbuka.
 * Isi string dan komentar diabaikan. Status kutip dibawa antar-baris supaya
 * string multi-baris bisa diketik di REPL. */
static void scan_line(const char *line, int *depth, char *quote) {
    for (const char *c = line; *c; c++) {
        if (*quote) {
            if (*c == '\\' && c[1]) { c++; continue; }   /* escape di dalam string */
            if (*c == *quote) *quote = 0;
            continue;
        }
        if (*c == '"' || *c == '\'') { *quote = *c; continue; }
        if (*c == '#') break;
        if (*c == '{') (*depth)++;
        else if (*c == '}') (*depth)--;
    }
}

static void repl(void) {
    printf("C+ v" CPLUS_VERSION " - type 'exit' or press Ctrl+D to quit\n");
    Env *env = env_new(NULL);
    char buf[8192];

    cp_error_arm(1);   /* error di REPL tidak mematikan sesi */

    while (1) {
        /* titik kembali kalau ada error saat parse / eval */
        if (setjmp(*cp_error_jmp()) != 0) {
            eval_reset();
            module_reset();
        }

        buf[0] = '\0';
        int depth = 0, first = 1, cancelled = 0;
        char quote = 0;

        /* baca baris; kalau '{' belum ditutup atau string belum selesai, minta baris lanjutan */
        do {
            if (first) printf("\033[36mc+>\033[0m ");
            else printf("... ");
            fflush(stdout);
            char line[1024];
            if (!fgets(line, sizeof(line), stdin)) {
                if (cp_sigint_take()) {           /* Ctrl+C di prompt: batalkan baris/blok ini */
                    printf("\n");
                    clearerr(stdin);
                    cancelled = 1;
                    break;
                }
                if (first) {                      /* Ctrl+D di prompt utama: keluar */
                    printf("\nbye!\n");
                    cp_error_arm(0);
                    cp_co_shutdown();
                    cp_io_shutdown();
                    cp_cleanup_thread_cleanup();
                    mp_process_shutdown();
                    process_shutdown();
                    env_force_free(env);
                    env_thread_cleanup();
                    return;
                }
                printf("\n");                     /* Ctrl+D saat blok: batalkan blok */
                cancelled = 1;
                break;
            }
            if (first && (line_is(line, "exit") || line_is(line, "quit"))) {
                printf("bye!\n");
                cp_error_arm(0);
                cp_co_shutdown();
                cp_io_shutdown();
                cp_cleanup_thread_cleanup();
                mp_process_shutdown();
                process_shutdown();
                env_force_free(env);
                env_thread_cleanup();
                return;
            }
            scan_line(line, &depth, &quote);
            if (strlen(buf) + strlen(line) < sizeof(buf)) strcat(buf, line);
            first = 0;
        } while (depth > 0 || quote != 0);

        if (cancelled) continue;

        /* baris kosong: skip */
        const char *p = buf;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p == '\0') continue;

        /* AST menunjuk ke teks sumber (nama, string, fungsi), jadi salin
         * dan biarkan hidup: fungsi dari baris lama masih bisa dipanggil */
        size_t blen = strlen(buf);
        char *keep = malloc(blen + 1);
        memcpy(keep, buf, blen + 1);

        cp_error_source_set("<repl>", keep);
        Node *prog = parse(keep);
        eval_repl(prog, env);
    }
}

/* ============================================================
 * Entry point
 *   ./cplus                       -> REPL
 *   ./cplus file.cp [args...]     -> jalankan file (args dibaca lewat argc()/arg(i))
 *   ./cplus -e "kode" [args...]   -> jalankan kode langsung
 *   ./cplus --check file.cp       -> parse file tanpa menjalankannya
 *   ./cplus --check-stdin NAME    -> parse stdin tanpa menjalankannya
 *   ./cplus -h | --help           -> bantuan
 *   ./cplus -v | --version        -> versi
 * Opsi hanya dibaca SEBELUM nama file; semua sesudahnya milik skrip.
 * ============================================================ */
static void usage(FILE *out) {
    fprintf(out,
        "C+ v" CPLUS_VERSION "\n"
        "\n"
        "Usage:\n"
        "  cplus                      start the REPL\n"
        "  cplus install [--no-deps] MODULE [MODULE...]\n"
        "                             install modules from the C+ registry\n"
        "                             (app packages also add a command in ~/.local/bin)\n"
        "  cplus uninstall [--yes] MODULE [MODULE...] remove installed modules\n"
        "  cplus update [OPTIONS] [MODULE...] update installed modules (all tracked if omitted)\n"
        "  cplus list [--available]   list installed modules (or all registry modules)\n"
        "  cplus show MODULE [MODULE...] show details for installed modules\n"
        "  cplus search TERM          search registry modules by name or description\n"
        "  cplus upgrade [OPTIONS]    update the C+ interpreter itself\n"
        "  cplus FILE [ARGS...]       run a script (read ARGS with argc() / arg(i))\n"
        "  cplus -e CODE [ARGS...]    run CODE directly\n"
        "  cplus --check FILE         check syntax without running the script\n"
        "  cplus --check-stdin NAME   check stdin; NAME is used in diagnostics\n"
        "  cplus compile FILE -o OUT  compile source to .cpc bytecode\n"
        "  cplus execute FILE.cpc [ARGS...]  run a compiled .cpc file\n"
        "  cplus --ast FILE [ARGS...] run with AST interpreter fallback\n"
        "\n"
        "Options:\n"
        "  -y, --yes         skip confirmation (update/uninstall)\n"
        "  --force           overwrite modules with local modifications\n"
        "  --no-deps         do not install missing dependencies\n"
        "  -e, --eval CODE   run CODE instead of a file\n"
        "  --check FILE      parse a file without evaluating it\n"
        "  --check-stdin NAME  parse stdin without evaluating it\n"
        "  --vm              run with bytecode VM backend (default)\n"
        "  --ast             force AST interpreter fallback\n"
        "  --no-cache        disable .cpc cache read/write\n"
        "  --cache-dir DIR   override cache directory (or CPLUS_CACHE_DIR)\n"
        "  -h, --help        show this help\n"
        "  -v, --version     show the version\n"
        "\n"
        "`cplus update` updates registry modules. To update the interpreter, run\n"
        "`cplus upgrade` (see `cplus upgrade --help`).\n");
}

int main(int argc, char **argv) {
    mp_atfork_init();
    /* Worker internal untuk start method spawn/forkserver.
     * Format: cplus --mp-worker <fd>; job JSON dibaca dari fd. */
    if (argc >= 3 && strcmp(argv[1], "--mp-worker") == 0) {
        int fd = atoi(argv[2]);
        return mp_worker_run(argv[0], fd);
    }
    if (argc >= 2 && strcmp(argv[1], "upgrade") == 0)
        return upgrade_run(argc - 1, argv + 1, argv[0]);
    if (argc >= 2 && strcmp(argv[1], "install") == 0) {
        char **names = calloc((size_t)(argc > 2 ? argc - 2 : 1), sizeof *names);
        if (!names) {
            fprintf(stderr, "cplus: out of memory parsing install arguments\n");
            return 1;
        }
        int name_count = 0, no_deps = 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--no-deps") == 0) no_deps = 1;
            else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
                fprintf(stdout,
                        "Usage: cplus install [--no-deps] MODULE [MODULE...]\n"
                        "Install modules from the registry; missing dependencies are installed\n"
                        "automatically.\n"
                        "  --no-deps  do not install missing dependencies\n");
                free(names);
                return 0;
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "cplus: unknown install option '%s'\n", argv[i]);
                free(names);
                return 2;
            } else {
                names[name_count++] = argv[i];
            }
        }
        if (name_count == 0) {
            fprintf(stderr,
                    "cplus: usage: cplus install [--no-deps] MODULE [MODULE...]\n");
            free(names);
            return 2;
        }
        int result = 0;
        for (int i = 0; i < name_count; i++) {
            int status = package_install(names[i], no_deps);
            if (status != 0 && result == 0) result = status;
        }
        free(names);
        return result;
    }
    if (argc >= 2 && strcmp(argv[1], "uninstall") == 0) {
        char **names = calloc((size_t)(argc > 2 ? argc - 2 : 1), sizeof *names);
        if (!names) {
            fprintf(stderr, "cplus: out of memory parsing uninstall arguments\n");
            return 1;
        }
        int name_count = 0, yes = 0;
        for (int j = 2; j < argc; j++) {
            if (!strcmp(argv[j], "-y") || !strcmp(argv[j], "--yes")) yes = 1;
            else if (!strcmp(argv[j], "-h") || !strcmp(argv[j], "--help")) {
                fprintf(stdout,
                        "Usage: cplus uninstall [--yes] MODULE [MODULE...]\n"
                        "Remove installed modules and their manifest entries.\n"
                        "  -y, --yes  skip confirmation\n");
                free(names);
                return 0;
            } else if (argv[j][0] == '-') {
                fprintf(stderr, "cplus: unknown uninstall option '%s'\n", argv[j]);
                free(names);
                return 2;
            } else {
                names[name_count++] = argv[j];
            }
        }
        if (name_count == 0) {
            fprintf(stderr, "cplus: usage: cplus uninstall [--yes] MODULE [MODULE...]\n");
            free(names);
            return 2;
        }
        int status = package_uninstall(name_count, names, yes);
        free(names);
        return status;
    }
    if (argc >= 2 && strcmp(argv[1], "update") == 0) {
        char **names = calloc((size_t)(argc > 2 ? argc - 2 : 1), sizeof *names);
        if (!names) {
            fprintf(stderr, "cplus: out of memory parsing update arguments\n");
            return 1;
        }
        int name_count = 0, yes = 0, force = 0;
        for (int j = 2; j < argc; j++) {
            if (!strcmp(argv[j], "-y") || !strcmp(argv[j], "--yes")) yes = 1;
            else if (!strcmp(argv[j], "--force")) force = 1;
            else if (!strcmp(argv[j], "-h") || !strcmp(argv[j], "--help")) {
                fprintf(stdout,
                        "Usage: cplus update [--yes] [--force] [MODULE...]\n"
                        "Without MODULE, update all tracked registry modules.\n"
                        "  -y, --yes  skip confirmation\n"
                        "  --force    overwrite modules with local modifications\n"
                        "\n"
                        "This updates registry modules only. To update the interpreter,\n"
                        "run `cplus upgrade`.\n");
                free(names);
                return 0;
            } else if (argv[j][0] == '-') {
                fprintf(stderr, "cplus: unknown update option '%s'\n", argv[j]);
                free(names);
                return 2;
            } else {
                names[name_count++] = argv[j];
            }
        }
        int status = package_update(name_count, names, yes, force);
        free(names);
        return status;
    }
    if (argc >= 2 && strcmp(argv[1], "list") == 0) {
        int available = 0;
        for (int j = 2; j < argc; j++) {
            if (!strcmp(argv[j], "--available")) available = 1;
            else if (!strcmp(argv[j], "-h") || !strcmp(argv[j], "--help")) {
                fprintf(stdout,
                        "Usage: cplus list [--available]\n"
                        "Without options, list installed modules.\n"
                        "  --available  list all modules in the registry\n");
                return 0;
            } else {
                fprintf(stderr, "cplus: unknown list option '%s'\n", argv[j]);
                return 2;
            }
        }
        return package_list(available);
    }
    if (argc >= 2 && strcmp(argv[1], "show") == 0) {
        char **names = calloc((size_t)(argc > 2 ? argc - 2 : 1), sizeof *names);
        if (!names) {
            fprintf(stderr, "cplus: out of memory parsing show arguments\n");
            return 1;
        }
        int name_count = 0;
        for (int j = 2; j < argc; j++) {
            if (!strcmp(argv[j], "-h") || !strcmp(argv[j], "--help")) {
                fprintf(stdout,
                        "Usage: cplus show MODULE [MODULE...]\n"
                        "Show details for installed modules (offline).\n");
                free(names);
                return 0;
            } else if (argv[j][0] == '-') {
                fprintf(stderr, "cplus: unknown show option '%s'\n", argv[j]);
                free(names);
                return 2;
            } else {
                names[name_count++] = argv[j];
            }
        }
        if (name_count == 0) {
            fprintf(stderr, "cplus: usage: cplus show MODULE [MODULE...]\n");
            free(names);
            return 2;
        }
        int status = package_show(name_count, names);
        free(names);
        return status;
    }
    if (argc >= 2 && strcmp(argv[1], "search") == 0) {
        if (argc < 3) {
            fprintf(stderr, "cplus: usage: cplus search TERM\n");
            return 2;
        }
        size_t len = 0;
        for (int j = 2; j < argc; j++) len += strlen(argv[j]) + 1;
        char *term = malloc(len);
        if (!term) {
            fprintf(stderr, "cplus: out of memory parsing search term\n");
            return 1;
        }
        term[0] = '\0';
        for (int j = 2; j < argc; j++) {
            if (j > 2) strcat(term, " ");
            strcat(term, argv[j]);
        }
        int status = package_search(term);
        free(term);
        return status;
    }

    const char *code = NULL;
    const char *check_path = NULL;
    int check_from_stdin = 0;
    int use_vm = 1; /* default VM (Fase 5); --ast untuk fallback */
    const char *no_cache_env = getenv("CPLUS_NO_CACHE");
    int no_cache = (no_cache_env && no_cache_env[0] && strcmp(no_cache_env, "0") != 0);
    const char *cache_dir_opt = getenv("CPLUS_CACHE_DIR");
    if (cache_dir_opt && !cache_dir_opt[0]) cache_dir_opt = NULL;
    int i = 1;

    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        } else if (!strcmp(a, "-v") || !strcmp(a, "--version")) {
            printf("C+ v" CPLUS_VERSION "\n");
            return 0;
        } else if (!strcmp(a, "-e") || !strcmp(a, "--eval")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cplus: option '%s' requires code\n", a);
                return 2;
            }
            code = argv[i + 1];
            i += 2;
            break;
        } else if (!strcmp(a, "--vm")) {
            use_vm = 1;
            i++;
            continue;
        } else if (!strcmp(a, "--ast")) {
            use_vm = 0;
            i++;
            continue;
        } else if (!strcmp(a, "--no-cache")) {
            no_cache = 1;
            i++;
            continue;
        } else if (!strcmp(a, "--cache-dir")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cplus: option '--cache-dir' requires a directory\n");
                return 2;
            }
            cache_dir_opt = argv[i + 1];
            i += 2;
            continue;
        } else if (!strcmp(a, "--check") || !strcmp(a, "--check-stdin")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cplus: option '%s' requires a file name\n", a);
                return 2;
            }
            check_from_stdin = !strcmp(a, "--check-stdin");
            check_path = argv[i + 1];
            i += 2;
            if (i < argc) {
                fprintf(stderr, "cplus: %s does not accept script arguments\n", a);
                return 2;
            }
            break;
        } else {
            fprintf(stderr, "cplus: unknown option '%s' (try --help)\n", a);
            return 2;
        }
    }

    if (i < argc && strcmp(argv[i], "compile") == 0) {
        const char *in = NULL;
        const char *out = NULL;
        for (int j = i + 1; j < argc; j++) {
            if (strcmp(argv[j], "-o") == 0) {
                if (j + 1 >= argc) { fprintf(stderr, "cplus: compile -o requires a file\n"); return 2; }
                out = argv[++j];
            } else if (argv[j][0] == '-' && argv[j][1] != '\0') {
                fprintf(stderr, "cplus: unknown compile option '%s'\n", argv[j]); return 2;
            } else if (!in) {
                in = argv[j];
            } else {
                fprintf(stderr, "cplus: compile takes one input file\n"); return 2;
            }
        }
        if (!in || !out) { fprintf(stderr, "Usage: cplus compile <file.cp> -o <file.cpc>\n"); return 2; }
        module_init(argv[0], in);
        size_t src_len = 0;
        char *src = read_file(in, &src_len);
        cp_error_source_set(in, src);
        cp_source_check_nul(src, src_len);
        Node *prog = parse(src);
        Program *bc = compile_program(prog);
        snprintf(bc->source_path, sizeof bc->source_path, "%s", in);
        bc->source_text = src;
        char selfexe[4096] = "cplus";
        {
            ssize_t n = -1;
#if defined(__linux__)
            extern ssize_t readlink(const char *path, char *buf, size_t bufsiz);
            n = readlink("/proc/self/exe", selfexe, sizeof(selfexe) - 1);
#endif
            if (n > 0) selfexe[n] = '\0';
            else if (argv[0] && argv[0][0] == '/') snprintf(selfexe, sizeof selfexe, "%s", argv[0]);
            else if (argv[0]) snprintf(selfexe, sizeof selfexe, "%s", argv[0]);
        }
        if (program_save_cpc_executable(bc, out, selfexe) != 0) {
            fprintf(stderr, "cplus: cannot write '%s'\n", out);
            return 1;
        }
        return 0;
    }

    if (i < argc && strcmp(argv[i], "execute") == 0) {
        if (i + 1 >= argc) { fprintf(stderr, "cplus: execute requires a .cpc file\n"); return 2; }
        const char *path = argv[i + 1];
        char err[256] = {0};
        Program *bc = program_load_cpc(path, err, sizeof err);
        if (!bc) { fprintf(stderr, "cplus: cannot load '%s': %s\n", path, err[0] ? err : "invalid file"); return 1; }
        module_init(argv[0], path);
        if (bc->source_path[0]) module_init(argv[0], bc->source_path);
        cp_sigint_install();
        cp_error_source_set(bc->source_path[0] ? bc->source_path : path,
                            bc->source_text ? bc->source_text : "");
        eval_set_args(argc - (i + 2), argv + (i + 2));
        Env *env = env_new(NULL);
        Value r = vm_run_program(bc, env);
        value_free(r);
        cp_co_shutdown();
        cp_io_shutdown();
        cp_cleanup_thread_cleanup();
        mp_process_shutdown();
        process_shutdown();
        env_force_free(env);
        program_free(bc);
        env_thread_cleanup();
        return 0;
    }

    if (check_path) {
        module_init(argv[0], check_path);
        size_t src_len = 0;
        char *src = check_from_stdin ? read_stdin(&src_len) : read_file(check_path, &src_len);
        cp_error_source_set(check_path, src);
        cp_source_check_nul(src, src_len);
        (void)parse(src);             /* jangan eval: check harus bebas efek samping */
        free(src);
        return 0;
    }

    cpc_cache_config(no_cache, cache_dir_opt);

    cp_sigint_install();   /* hanya jalur run/REPL: Ctrl+C -> KeyboardInterrupt */

    if (code) {
        module_init(argv[0], NULL);
        if (use_vm) {
            module_set_runner(vm_run_parsed);
            static char vmflag[] = "CPLUS_VM=1";
            {
                extern int putenv(char *);
                putenv(vmflag);
            }
        }
        cp_error_source_set("<command line>", code);
        eval_set_args(argc - i, argv + i);
        Env *env = env_new(NULL);
        Node *prog = parse(code);
        Program *bc = NULL;
        if (use_vm) {
            bc = compile_program(prog);
            snprintf(bc->source_path, sizeof bc->source_path, "%s", "<command line>");
            bc->source_text = code;
            Value r = vm_run_program(bc, env);
            value_free(r);
        } else {
            eval_program(prog, env);
        }
        cp_co_shutdown();
        cp_io_shutdown();
        cp_cleanup_thread_cleanup();
        mp_process_shutdown();
        process_shutdown();
        env_force_free(env);
        if (bc) program_free(bc);
        env_thread_cleanup();
        return 0;
    }

    if (i < argc) {
        const char *path = argv[i];
        size_t plen = strlen(path);
        int is_cpc = (plen > 4 && strcmp(path + plen - 4, ".cpc") == 0);
        if (!is_cpc) {
            FILE *mf = fopen(path, "rb");
            if (mf) {
                unsigned char m[4] = {0};
                size_t nr = fread(m, 1, 4, mf);
                if (nr == 4 && m[0]=='C' && m[1]=='P' && m[2]=='C' && m[3]==0) is_cpc = 1;
                else {
                    /* shebang + CPC magic */
                    fseek(mf, 0, SEEK_SET);
                    char line[256];
                    if (fgets(line, sizeof line, mf) && line[0]=='#' && line[1]=='!') {
                        nr = fread(m, 1, 4, mf);
                        if (nr == 4 && m[0]=='C' && m[1]=='P' && m[2]=='C' && m[3]==0) is_cpc = 1;
                    }
                }
                fclose(mf);
            }
        }

        if (is_cpc) {
            char err[256] = {0};
            Program *bc = program_load_cpc(path, err, sizeof err);
            if (!bc) { fprintf(stderr, "cplus: cannot load '%s': %s\n", path, err[0] ? err : "invalid file"); return 1; }
            module_init(argv[0], bc->source_path[0] ? bc->source_path : path);
            cp_sigint_install();
            cp_error_source_set(bc->source_path[0] ? bc->source_path : path,
                                bc->source_text ? bc->source_text : "");
            eval_set_args(argc - i - 1, argv + i + 1);
            Env *env = env_new(NULL);
            Value r = vm_run_program(bc, env);
            value_free(r);
            cp_co_shutdown();
            cp_io_shutdown();
            cp_cleanup_thread_cleanup();
            mp_process_shutdown();
            process_shutdown();
            env_force_free(env);
            program_free(bc);
            env_thread_cleanup();
            return 0;
        }

        module_init(argv[0], path);
        if (use_vm) {
            module_set_runner(vm_run_parsed);
            static char vmflag[] = "CPLUS_VM=1";
            {
                extern int putenv(char *);
                putenv(vmflag);
            }
        }
        eval_set_args(argc - i - 1, argv + i + 1);
        char *src = NULL;
        size_t src_len = 0;
        Program *bc = NULL;
        Node *prog = NULL;
        Env *env = env_new(NULL);
        if (use_vm) {
            bc = cpc_cache_load(path);
            if (bc) {
                cp_error_source_set(bc->source_path[0] ? bc->source_path : path,
                                    bc->source_text ? bc->source_text : "");
                Value r = vm_run_program(bc, env);
                value_free(r);
            } else {
                src = read_file(path, &src_len);
                cp_error_source_set(path, src);
                cp_source_check_nul(src, src_len);
                prog = parse(src);
                bc = compile_program(prog);
                snprintf(bc->source_path, sizeof bc->source_path, "%s", path);
                bc->source_text = src;
                /* simpan cache bila aktif (gagal simpan tidak fatal) */
                cpc_cache_store(path, bc);
                Value r = vm_run_program(bc, env);
                value_free(r);
            }
        } else {
            src = read_file(path, &src_len);
            cp_error_source_set(path, src);
            cp_source_check_nul(src, src_len);
            prog = parse(src);
            eval_program(prog, env);
        }
        cp_co_shutdown();
        cp_io_shutdown();
        cp_cleanup_thread_cleanup();
        mp_process_shutdown();
        process_shutdown();
        env_force_free(env);
        env_thread_cleanup();
        if (bc) {
            if (bc->source_text == src) bc->source_text = NULL;
            program_free(bc);
        }
        free(src);
        return 0;
    }

    module_init(argv[0], NULL);
    repl();
    return 0;
}
