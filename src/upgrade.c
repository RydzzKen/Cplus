#define _XOPEN_SOURCE 700
#include "upgrade.h"
#include "download.h"
#include "sha256.h"
#include "sysutil.h"
#include "version.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef CPLUS_PREFIX
#define CPLUS_PREFIX "/usr/local"
#endif
#ifndef CPLUS_VERSION
#define CPLUS_VERSION "0.0.0"
#endif

#define REPO_SLUG "RydzzKen/Cplus"
#define RELEASE_LATEST "https://github.com/" REPO_SLUG "/releases/latest/download"
#define RELEASE_BASE "https://github.com/" REPO_SLUG "/releases/download/"
#define RAW_MASTER "https://raw.githubusercontent.com/" REPO_SLUG "/master"
#define SUMS_NAME "SHA256SUMS"

/* --- Tampilan terminal ---------------------------------------------------
 * Warna hanya dipakai bila stdout adalah terminal, NO_COLOR tidak diisi, dan
 * TERM bukan "dumb". Mode polos memakai penanda ASCII agar aman di pipe,
 * CI, dan terminal lama. */

typedef enum {
    COLOR_AUTO = 0,
    COLOR_ALWAYS,
    COLOR_NEVER
} ColorMode;

#define ANSI_RESET  "\033[0m"
#define ANSI_GREEN  "\033[32m"
#define ANSI_RED    "\033[31m"
#define ANSI_YELLOW "\033[33m"
#define ANSI_CYAN   "\033[36m"
#define ANSI_DIM    "\033[2m"

static int ui_color = 0;
static int ui_quiet = 0;
static int ui_step = 0;

static void trim(char *s);

static int want_color(ColorMode mode) {
    if (mode == COLOR_ALWAYS) return 1;
    if (mode == COLOR_NEVER) return 0;
    const char *no_color = getenv("NO_COLOR");
    if (no_color && *no_color) return 0;
    const char *term = getenv("TERM");
    if (term && strcmp(term, "dumb") == 0) return 0;
    return isatty(STDOUT_FILENO);
}

static const char *ansi(const char *code) {
    return ui_color ? code : "";
}

/* ✓/✗/→ menjadi OK/ERR/-> saat warna dimatikan. */
static const char *mark_ok(void) {
    return ui_color ? "\xE2\x9C\x93" : "OK";
}

static const char *mark_err(void) {
    return ui_color ? "\xE2\x9C\x97" : "ERR";
}

static const char *mark_arrow(void) {
    return ui_color ? "\xE2\x86\x92" : "->";
}

static void ui_step_begin(int total, const char *fmt, ...) {
    ui_step++;
    if (ui_quiet) return;
    printf("[%d/%d] ", ui_step, total);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("... ");
    fflush(stdout);
}

static void ui_step_done(const char *note) {
    if (ui_quiet) return;
    printf("%sdone%s", ansi(ANSI_GREEN), ansi(ANSI_RESET));
    if (note && *note)
        printf(" %s%s%s", ansi(ANSI_DIM), note, ansi(ANSI_RESET));
    putchar('\n');
    fflush(stdout);
}

static void ui_step_note(const char *text) {
    if (ui_quiet) return;
    printf("%s%s%s\n", ansi(ANSI_DIM), text, ansi(ANSI_RESET));
    fflush(stdout);
}

static void ui_step_failed(void) {
    if (ui_quiet) return;
    printf("%sFAILED%s\n", ansi(ANSI_RED), ansi(ANSI_RESET));
    fflush(stdout);
}

static void ui_up_to_date(const char *version) {
    printf("%s%s%s C+ is up to date (%s%s%s)\n",
           ansi(ANSI_GREEN), mark_ok(), ansi(ANSI_RESET),
           ansi(ANSI_CYAN), version, ansi(ANSI_RESET));
}

static void ui_update_available(const char *current, const char *remote) {
    printf("%s!%s Update available: %s%s %s %s%s\n",
           ansi(ANSI_YELLOW), ansi(ANSI_RESET),
           ansi(ANSI_CYAN), current, mark_arrow(), remote, ansi(ANSI_RESET));
    if (!ui_quiet)
        printf("    Run %s'cplus upgrade'%s to install.\n",
               ansi(ANSI_DIM), ansi(ANSI_RESET));
}

static void ui_already_current(const char *version) {
    printf("%s%s%s C+ %s is already up to date.\n",
           ansi(ANSI_GREEN), mark_ok(), ansi(ANSI_RESET), version);
}

static void ui_newer(const char *current, const char *remote) {
    printf("%s%s%s C+ %s is newer than the available release %s; nothing to do.\n",
           ansi(ANSI_GREEN), mark_ok(), ansi(ANSI_RESET), current, remote);
    printf("    Use --force or --downgrade to downgrade anyway (not recommended).\n");
}

/* Kata kerja ditentukan arah perubahan terhadap versi target yang diminta
 * (#11): naik = upgraded, turun = downgraded, sama = reinstalled. */
static void ui_installed(const char *from, const char *to,
                         const char *verb_target, const char *binary,
                         const char *libdir, const char *build) {
    int cmp = cp_version_cmp(from, verb_target && *verb_target ? verb_target : to);
    if (!ui_quiet) putchar('\n');
    if (cmp == 0)
        printf("%s%s%s C+ reinstalled: %s%s%s\n",
               ansi(ANSI_GREEN), mark_ok(), ansi(ANSI_RESET),
               ansi(ANSI_CYAN), to, ansi(ANSI_RESET));
    else
        printf("%s%s%s C+ %s: %s%s %s %s%s\n",
               ansi(ANSI_GREEN), mark_ok(), ansi(ANSI_RESET),
               cmp < 0 ? "upgraded" : "downgraded",
               ansi(ANSI_CYAN), from, mark_arrow(), to, ansi(ANSI_RESET));
    if (ui_quiet) return;
    printf("  Binary  : %s%s%s\n", ansi(ANSI_CYAN), binary, ansi(ANSI_RESET));
    printf("  Library : %s%s%s\n", ansi(ANSI_CYAN), libdir, ansi(ANSI_RESET));
    printf("  Build   : %s%s%s\n", ansi(ANSI_DIM), build, ansi(ANSI_RESET));
}

static void ui_error(const char *fmt, ...) {
    fprintf(stderr, "%s%s%s ", ansi(ANSI_RED), mark_err(), ansi(ANSI_RESET));
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static double now_seconds(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void format_size(long long bytes, char *out, size_t cap) {
    if (bytes >= 1024LL * 1024LL)
        snprintf(out, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024LL)
        snprintf(out, cap, "%.0f KB", (double)bytes / 1024.0);
    else
        snprintf(out, cap, "%lld B", bytes);
}

static void clean_version(char *version) {
    trim(version);
    if (strncmp(version, "C+ v", 4) == 0)
        memmove(version, version + 4, strlen(version + 4) + 1);
    else if (strncmp(version, "C+ ", 3) == 0)
        memmove(version, version + 3, strlen(version + 3) + 1);
    trim(version);
}

typedef struct {
    int check_only;
    int source;
    int force;
    int downgrade;
    int yes;
    int quiet;
    int color;
    const char *version;
    const char *prefix;
} Options;

typedef struct {
    char prefix[PATH_MAX];
    char bindir[PATH_MAX];
    char libdir[PATH_MAX];
} Target;

static void usage(FILE *out) {
    fprintf(out,
        "Usage: cplus upgrade [OPTIONS]\n"
        "\n"
        "Update the C+ interpreter (not registry modules; use `cplus update` for those).\n"
        "\n"
        "Options:\n"
        "  --check           report the available version without installing\n"
        "  --source          build and install from source (needs make and a C compiler)\n"
        "  --force           reinstall even if already up to date; allow dev builds\n"
        "                    and downgrades (asks to confirm a downgrade)\n"
        "  --downgrade       install an older release than the current one\n"
        "  --version TAG     install a specific release tag (e.g. v1.2)\n"
        "  --prefix PATH     install under PATH (default: the current prefix)\n"
        "  -y, --yes         do not ask for confirmation (automatic when not a terminal)\n"
        "  -q, --quiet       only print the final result line\n"
        "  --color=WHEN      colorize output: auto (default), always, or never\n"
        "  --no-color        same as --color=never\n"
        "  -h, --help        show this help\n");
}

static void trim(char *s) {
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

/* Konfirmasi hanya muncul di terminal; skrip/CI dianggap setuju. */
static int confirm_yes(const Options *opt, const char *question) {
    if (opt->yes || !isatty(STDIN_FILENO)) return 1;
    printf("%s [y/N] ", question);
    fflush(stdout);
    char answer[32];
    if (!fgets(answer, sizeof answer, stdin)) return 0;
    trim(answer);
    return answer[0] == 'y' || answer[0] == 'Y';
}

static void strip_trailing_slashes(char *path) {
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') path[--n] = '\0';
}

static void path_dir(const char *path, char *out, size_t cap) {
    const char *slash = strrchr(path, '/');
    if (!slash) {
        snprintf(out, cap, ".");
    } else if (slash == path) {
        snprintf(out, cap, "/");
    } else {
        snprintf(out, cap, "%.*s", (int)(slash - path), path);
    }
}

static const char *path_base(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static int normalize_tag(const char *input, char *out, size_t cap) {
    if (!input || !*input) return 0;
    for (const char *p = input; *p; p++) {
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-' && *p != '_')
            return 0;
    }
    if (input[0] == 'v' || input[0] == 'V')
        return snprintf(out, cap, "%s", input) < (int)cap;
    if (isdigit((unsigned char)input[0]))
        return snprintf(out, cap, "v%s", input) < (int)cap;
    return snprintf(out, cap, "%s", input) < (int)cap;
}

/* Tag yang berbentuk versi (1.2, v1.2, dst.) — hanya tag seperti ini yang
 * bisa dibandingkan untuk mendeteksi downgrade (#11). */
static int tag_is_version(const char *tag) {
    if (!tag || !*tag) return 0;
    if (tag[0] == 'v' || tag[0] == 'V') tag++;
    return isdigit((unsigned char)tag[0]) != 0;
}

static const char *tag_version_text(const char *tag) {
    if (tag && (tag[0] == 'v' || tag[0] == 'V') && isdigit((unsigned char)tag[1]))
        return tag + 1;
    return tag ? tag : "";
}

/* Peringatan downgrade selalu ditampilkan (kecuali --quiet) sebelum prompt,
 * termasuk saat -y, supaya pengguna sadar fitur versi baru akan hilang. */
static void warn_downgrade(const char *from, const char *to) {
    if (ui_quiet) return;
    printf("This will DOWNGRADE C+ from %s to %s.\n"
           "Features added in newer versions will be removed.\n", from, to);
}

static int base_url(char *out, size_t cap, const char *tag) {
    const char *env = getenv("CPLUS_UPGRADE_BASE_URL");
    if (env && *env) {
        if (snprintf(out, cap, "%s", env) >= (int)cap) return 0;
        strip_trailing_slashes(out);
        return 1;
    }
    if (tag && *tag)
        return snprintf(out, cap, "%s%s", RELEASE_BASE, tag) < (int)cap;
    return snprintf(out, cap, "%s", RELEASE_LATEST) < (int)cap;
}

static int self_path(const char *argv0, char *out, size_t cap) {
    char link[PATH_MAX];
    ssize_t got = readlink("/proc/self/exe", link, sizeof link - 1);
    if (got > 0) {
        link[got] = '\0';
        if (snprintf(out, cap, "%s", link) < (int)cap) return 1;
    }
    if (realpath(argv0, link) && snprintf(out, cap, "%s", link) < (int)cap)
        return 1;
    if (snprintf(out, cap, "%s", argv0) < (int)cap) return 1;
    return 0;
}

static int looks_like_development(const char *dir) {
    char path[PATH_MAX];
    if (sys_join_path(path, sizeof path, dir, ".git") && access(path, F_OK) == 0)
        return 1;
    if (sys_join_path(path, sizeof path, dir, "Makefile") && access(path, F_OK) == 0)
        return 1;
    if (sys_join_path(path, sizeof path, dir, "lib") && sys_is_dir(path))
        return 1;
    return 0;
}

static int resolve_target(const Options *opt, const char *exe, Target *target) {
    char exedir[PATH_MAX];
    path_dir(exe, exedir, sizeof exedir);

    if (opt->prefix && *opt->prefix) {
        if (snprintf(target->prefix, sizeof target->prefix, "%s", opt->prefix) >=
            (int)sizeof target->prefix)
            return 0;
    } else if (strcmp(path_base(exedir), "bin") == 0) {
        char parent[PATH_MAX];
        path_dir(exedir, parent, sizeof parent);
        if (snprintf(target->prefix, sizeof target->prefix, "%s", parent) >=
            (int)sizeof target->prefix)
            return 0;
    } else {
        if (snprintf(target->prefix, sizeof target->prefix, "%s", CPLUS_PREFIX) >=
            (int)sizeof target->prefix)
            return 0;
    }
    strip_trailing_slashes(target->prefix);
    if (!sys_join_path(target->bindir, sizeof target->bindir, target->prefix, "bin") ||
        !sys_join_path(target->libdir, sizeof target->libdir, target->prefix,
                       "share/cplus/lib"))
        return 0;
    return 1;
}

/* --force di checkout pengembangan: ganti binary dan library di tempat,
 * bukan menulis ke prefix hasil kompilasi (biasanya /usr/local). */
static int use_development_target(const char *exedir, Target *target) {
    if (snprintf(target->prefix, sizeof target->prefix, "%s", exedir) >=
        (int)sizeof target->prefix)
        return 0;
    if (snprintf(target->bindir, sizeof target->bindir, "%s", exedir) >=
        (int)sizeof target->bindir)
        return 0;
    return sys_join_path(target->libdir, sizeof target->libdir, exedir, "lib");
}

static int fetch_version(const char *base, const char *tmp, char *out, size_t cap,
                         char *err, size_t errcap) {
    char url[PATH_MAX * 2];
    char path[PATH_MAX];
    if (!sys_join_path(path, sizeof path, tmp, "VERSION") ||
        snprintf(url, sizeof url, "%s/VERSION", base) >= (int)sizeof url) {
        if (err) snprintf(err, errcap, "path is too long");
        return 0;
    }
    if (!cp_download(url, path, err, errcap)) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) snprintf(err, errcap, "cannot read downloaded VERSION");
        return 0;
    }
    size_t got = fread(out, 1, cap - 1, f);
    fclose(f);
    out[got] = '\0';
    trim(out);
    if (!*out || strlen(out) > 64) {
        if (err) snprintf(err, errcap, "downloaded VERSION is empty or invalid");
        return 0;
    }
    for (const char *p = out; *p; p++) {
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-' && *p != '+') {
            if (err) snprintf(err, errcap, "downloaded VERSION is invalid: %s", out);
            return 0;
        }
    }
    return 1;
}

/* Versi yang tersedia untuk tag tertentu, atau channel terbaru (rilis lalu
 * master bila belum ada rilis). base_url() menangani override pengujian. */
static int fetch_remote_version(const char *tmp, const char *tag,
                                char *out, size_t cap,
                                char *err, size_t errcap) {
    char base[PATH_MAX * 2];
    if (!base_url(base, sizeof base, tag && *tag ? tag : NULL)) {
        if (err) snprintf(err, errcap, "release URL is too long");
        return 0;
    }
    if (fetch_version(base, tmp, out, cap, err, errcap)) return 1;
    if (tag && *tag) return 0;
    const char *override = getenv("CPLUS_UPGRADE_BASE_URL");
    if (override && *override) return 0;
    return fetch_version(RAW_MASTER, tmp, out, cap, err, errcap);
}

#define TAGS_URL "https://api.github.com/repos/" REPO_SLUG "/tags?per_page=100"
#define MAX_TAGS 20

typedef struct {
    char names[MAX_TAGS][64];
    int count;
} TagList;

/* Daftar tag rilis dari GitHub API untuk pesan tag-tidak-ditemukan (#11).
 * Urutan API dipertahankan (terbaru lebih dulu); kegagalan apa pun berarti
 * daftar kosong, bukan error baru. */
static int fetch_available_tags(const char *tmp, TagList *out) {
    out->count = 0;
    const char *base_override = getenv("CPLUS_UPGRADE_BASE_URL");
    const char *tags_url = getenv("CPLUS_UPGRADE_TAGS_URL");
    if (base_override && *base_override) {
        if (!tags_url || !*tags_url) return 0;
    } else if (!tags_url || !*tags_url) {
        tags_url = TAGS_URL;
    }
    char path[PATH_MAX], err[256];
    if (!sys_join_path(path, sizeof path, tmp, "tags.json")) return 0;
    if (!cp_download(tags_url, path, err, sizeof err)) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char *doc = malloc(1 << 20);
    if (!doc) { fclose(f); return 0; }
    size_t got = fread(doc, 1, (1 << 20) - 1, f);
    fclose(f);
    doc[got] = '\0';
    int found = 0;
    for (char *p = doc; *p; ) {
        char *name = strstr(p, "\"name\"");
        if (!name) break;
        char *colon = strchr(name + 6, ':');
        if (!colon) break;
        char *open = strchr(colon, '"');
        if (!open) break;
        char *close = strchr(open + 1, '"');
        if (!close) break;
        size_t len = (size_t)(close - open - 1);
        if (len > 0 && len < sizeof out->names[0]) {
            memcpy(out->names[found], open + 1, len);
            out->names[found][len] = '\0';
            found++;
        }
        if (found >= MAX_TAGS) break;
        p = close + 1;
        if (!*p) break;
    }
    free(doc);
    out->count = found;
    return found > 0;
}

/* 404 / base override pada tag eksplisit: sebutkan tag-nya, sarankan tag
 * terdekat bila ada, dan tampilkan daftar tag yang valid, bukan error HTTP
 * mentah (#11). */
static void report_tag_not_found(const char *tag, const char *err,
                                 const char *tmp) {
    TagList list;
    int have_tags = fetch_available_tags(tmp, &list);
    const char *suggestion = NULL;
    if (have_tags) {
        const char *names[MAX_TAGS];
        for (int i = 0; i < list.count; i++) names[i] = list.names[i];
        suggestion = cp_suggest_tag(tag, names, list.count);
    }
    if (suggestion)
        ui_error("tag '%s' not found%s%s. Did you mean %s?", tag,
                 err && *err ? ": " : "", err ? err : "", suggestion);
    else
        ui_error("tag '%s' not found%s%s", tag,
                 err && *err ? ": " : "", err ? err : "");
    if (have_tags) {
        fprintf(stderr, "  Available tags: ");
        for (int i = 0; i < list.count; i++) {
            if (i > 0) fputs(", ", stderr);
            fputs(list.names[i], stderr);
            if (i == 0) fputs(" (latest)", stderr);
        }
        fputc('\n', stderr);
    } else {
        fprintf(stderr, "  See https://github.com/%s/releases for available tags;\n"
                        "  tags look like 'v1.2' (the leading 'v' is optional).\n",
                REPO_SLUG);
    }
}

static int tag_fetch_is_not_found(const char *err) {
    const char *override = getenv("CPLUS_UPGRADE_BASE_URL");
    if (override && *override) return 1;
    return err && strstr(err, "404") != NULL;
}

static int hex_digit(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int checksum_lookup(const char *path, const char *asset, char out[65],
                           char *err, size_t errcap) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) snprintf(err, errcap, "cannot read %s", SUMS_NAME);
        return 0;
    }
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        trim(line);
        if (strlen(line) < 66) continue;
        int valid = 1;
        for (int i = 0; i < 64; i++) {
            if (hex_digit((unsigned char)line[i]) < 0) { valid = 0; break; }
        }
        if (!valid) continue;
        char *name = line + 64;
        while (*name == ' ' || *name == '\t' || *name == '*') name++;
        if (strcmp(name, asset) != 0) continue;
        for (int i = 0; i < 64; i++)
            out[i] = (char)tolower((unsigned char)line[i]);
        out[64] = '\0';
        fclose(f);
        return 1;
    }
    fclose(f);
    if (err) snprintf(err, errcap, "%s does not list %s", SUMS_NAME, asset);
    return 0;
}

static int unsafe_tar_path(const char *path) {
    if (path[0] == '/') return 1;
    const char *part = path;
    for (;;) {
        const char *slash = strchr(part, '/');
        size_t len = slash ? (size_t)(slash - part) : strlen(part);
        if (len == 2 && part[0] == '.' && part[1] == '.') return 1;
        if (!slash) break;
        part = slash + 1;
    }
    return 0;
}

static int validate_tar(const char *archive, char *err, size_t errcap) {
    char *argv[] = { "tar", "-tzf", (char *)archive, NULL };
    size_t cap = 1 << 20;
    char *list = malloc(cap);
    if (!list) {
        if (err) snprintf(err, errcap, "out of memory reading archive listing");
        return 0;
    }
    if (!sys_run_capture(argv, list, cap)) {
        free(list);
        if (err) snprintf(err, errcap, "cannot read the downloaded archive");
        return 0;
    }
    int has_binary = 0, has_lib = 0;
    char *save = NULL;
    for (char *line = strtok_r(list, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        trim(line);
        if (strncmp(line, "./", 2) == 0) line += 2;
        if (!*line) continue;
        if (unsafe_tar_path(line)) {
            if (err) snprintf(err, errcap, "archive contains an unsafe path: %s", line);
            free(list);
            return 0;
        }
        if (strcmp(line, "cplus") == 0) {
            has_binary = 1;
        } else if (strcmp(line, "VERSION") == 0 || strcmp(line, "LICENSE") == 0) {
            /* metadata */
        } else if (strcmp(line, "lib") == 0 || strcmp(line, "lib/") == 0) {
            has_lib = 1;
        } else if (strncmp(line, "lib/", 4) == 0) {
            const char *name = line + 4;
            size_t len = strlen(name);
            if (len > 3 && !strchr(name, '/') &&
                strcmp(name + len - 3, ".cp") == 0) {
                has_lib = 1;
            } else {
                if (err) snprintf(err, errcap, "archive contains an unexpected file: %s", line);
                free(list);
                return 0;
            }
        } else {
            if (err) snprintf(err, errcap, "archive contains an unexpected file: %s", line);
            free(list);
            return 0;
        }
    }
    free(list);
    if (!has_binary || !has_lib) {
        if (err) snprintf(err, errcap, "archive is missing cplus or lib/");
        return 0;
    }
    return 1;
}

static int run_version(const char *binary, char *out, size_t cap) {
    char *argv[] = { (char *)binary, "--version", NULL };
    return sys_run_capture(argv, out, cap);
}

static int copy_libs(const char *from, const char *to, int *copied,
                     char *err, size_t errcap) {
    *copied = 0;
    DIR *dir = opendir(from);
    if (!dir) {
        if (err) snprintf(err, errcap, "cannot open %s", from);
        return 0;
    }
    struct dirent *item;
    int ok = 1;
    while ((item = readdir(dir)) != NULL) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0)
            continue;
        size_t len = strlen(item->d_name);
        if (len < 3 || strcmp(item->d_name + len - 3, ".cp") != 0) continue;
        char src[PATH_MAX], dst[PATH_MAX];
        if (!sys_join_path(src, sizeof src, from, item->d_name) ||
            !sys_join_path(dst, sizeof dst, to, item->d_name)) {
            if (err) snprintf(err, errcap, "library path is too long");
            ok = 0;
            break;
        }
        if (!sys_is_regular_nosymlink(src)) continue;
        if (!sys_copy_file_atomic(src, dst, 0644)) {
            if (err) snprintf(err, errcap, "cannot install %s", dst);
            ok = 0;
            break;
        }
        (*copied)++;
    }
    closedir(dir);
    return ok;
}

/* Hapus library yang tidak ada di snapshot, supaya rollback tidak
 * meninggalkan file baru dari rilis yang gagal dipasang. */
static void remove_new_libs(const char *libdir, const char *backupdir) {
    DIR *dir = opendir(libdir);
    if (!dir) return;
    struct dirent *item;
    while ((item = readdir(dir)) != NULL) {
        size_t len = strlen(item->d_name);
        if (len < 3 || strcmp(item->d_name + len - 3, ".cp") != 0) continue;
        char candidate[PATH_MAX], backup[PATH_MAX];
        if (!sys_join_path(candidate, sizeof candidate, libdir, item->d_name) ||
            !sys_join_path(backup, sizeof backup, backupdir, item->d_name))
            continue;
        if (sys_is_regular_nosymlink(candidate) && access(backup, F_OK) != 0)
            unlink(candidate);
    }
    closedir(dir);
}

static void rollback_install(const char *installed, const char *binary_backup,
                             int had_previous, const char *libdir,
                             const char *lib_backup) {
    if (had_previous) {
        sys_copy_file_atomic(binary_backup, installed, 0755);
        unlink(binary_backup);
    } else {
        unlink(installed);
    }
    remove_new_libs(libdir, lib_backup);
    if (sys_is_dir(lib_backup)) {
        int ignored = 0;
        copy_libs(lib_backup, libdir, &ignored, NULL, 0);
    }
}

static int same_file(const char *a, const char *b) {
    struct stat sa, sb;
    if (stat(a, &sa) == 0 && stat(b, &sb) == 0)
        return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
    return strcmp(a, b) == 0;
}

static int find_on_path(const char *name, char *out, size_t cap) {
    const char *path = getenv("PATH");
    if (!path) return 0;
    char copy[PATH_MAX * 4];
    if (snprintf(copy, sizeof copy, "%s", path) >= (int)sizeof copy) return 0;
    char *save = NULL;
    for (char *part = strtok_r(copy, ":", &save); part;
         part = strtok_r(NULL, ":", &save)) {
        char candidate[PATH_MAX];
        if (!sys_join_path(candidate, sizeof candidate, *part ? part : ".", name))
            continue;
        if (access(candidate, X_OK) == 0) {
            char real[PATH_MAX];
            if (realpath(candidate, real))
                snprintf(out, cap, "%s", real);
            else
                snprintf(out, cap, "%s", candidate);
            return 1;
        }
    }
    return 0;
}

static void report_path(const char *installed) {
    if (ui_quiet) return;
    char found[PATH_MAX];
    if (find_on_path("cplus", found, sizeof found)) {
        if (!same_file(found, installed))
            printf("%s!%s Warning: 'cplus' in PATH is %s%s%s, not %s%s%s.\n"
                   "  Run 'hash -r' and put the install directory first in PATH.\n",
                   ansi(ANSI_YELLOW), ansi(ANSI_RESET),
                   ansi(ANSI_CYAN), found, ansi(ANSI_RESET),
                   ansi(ANSI_CYAN), installed, ansi(ANSI_RESET));
    } else {
        char dir[PATH_MAX];
        path_dir(installed, dir, sizeof dir);
        printf("%s!%s Add this to your shell config: export PATH=\"%s%s%s:$PATH\"\n",
               ansi(ANSI_YELLOW), ansi(ANSI_RESET),
               ansi(ANSI_CYAN), dir, ansi(ANSI_RESET));
    }
}

static char g_exe_path[PATH_MAX] = "";

/* Path bisa dibuat/diakses bila path itu sendiri atau nenek moyang terdekat
 * yang ada adalah direktori yang bisa ditulis. */
static int path_creatable_writable(const char *path) {
    char buf[PATH_MAX];
    if (snprintf(buf, sizeof buf, "%s", path) >= (int)sizeof buf) return 0;
    for (;;) {
        struct stat st;
        if (stat(buf, &st) == 0)
            return S_ISDIR(st.st_mode) && access(buf, W_OK | X_OK) == 0;
        char *slash = strrchr(buf, '/');
        if (!slash) return 0;
        if (slash == buf) slash[1] = '\0';
        else *slash = '\0';
    }
}

static int target_writable(const Target *target) {
    return path_creatable_writable(target->bindir) &&
           path_creatable_writable(target->libdir);
}

static void print_elevation_hint(const Options *opt, const char *exe) {
    fprintf(stderr, "  Try: sudo %s upgrade", exe);
    if (opt) {
        if (opt->source) fprintf(stderr, " --source");
        if (opt->force) fprintf(stderr, " --force");
        if (opt->downgrade) fprintf(stderr, " --downgrade");
        if (opt->yes) fprintf(stderr, " --yes");
        if (opt->quiet) fprintf(stderr, " --quiet");
        if (opt->version) fprintf(stderr, " --version %s", opt->version);
        if (opt->prefix) fprintf(stderr, " --prefix %s", opt->prefix);
        if (opt->color == COLOR_ALWAYS) fprintf(stderr, " --color=always");
        if (opt->color == COLOR_NEVER) fprintf(stderr, " --color=never");
    }
    fputc('\n', stderr);
}

/* Petunjuk setelah kegagalan tulis di langkah instalasi (jalur balap setelah
 * pemeriksaan awal lolos). Path absolut binary dipakai supaya perintah tidak
 * bergantung pada PATH milik sudo, yang sering tidak berisi /usr/local/bin
 * atau ~/.local/bin di desktop x86. */
static void report_not_writable(const Target *target) {
    (void)target;
    if (geteuid() != 0 && g_exe_path[0])
        print_elevation_hint(NULL, g_exe_path);
    fprintf(stderr, "  Or choose a writable prefix with --prefix \"$HOME/.local\".\n");
}

/* Pemeriksaan writability di awal, sebelum unduh/build apa pun: prefix
 * sistem seperti /usr/local pada desktop x86 umumnya milik root. Di terminal,
 * proses direstart dengan sudo memakai path absolut binary dan argumen asli;
 * CPLUS_UPGRADE_ELEVATED mencegah restart berulang. Di luar itu (pipe/CI,
 * tanpa sudo, sudah root), gagal di sini dengan perintah eksplisit. */
static int ensure_target_writable(const Options *opt, const Target *target,
                                  const char *exe, char **argv, int argc) {
    if (target_writable(target)) return 1;

    char sudo_path[PATH_MAX];
    int can_elevate = geteuid() != 0 &&
                      !getenv("CPLUS_UPGRADE_ELEVATED") &&
                      isatty(STDIN_FILENO) &&
                      find_on_path("sudo", sudo_path, sizeof sudo_path);
    if (can_elevate) {
        fprintf(stderr, "%s!%s %s is not writable; restarting with sudo...\n",
                ansi(ANSI_YELLOW), ansi(ANSI_RESET), target->prefix);
        char **sargv = calloc((size_t)argc + 6, sizeof *sargv);
        char base_env[PATH_MAX + 64], archive_env[PATH_MAX + 64];
        int n = 0;
        const char *base_url = getenv("CPLUS_UPGRADE_BASE_URL");
        const char *archive_url = getenv("CPLUS_ARCHIVE_URL");
        if (sargv) {
            sargv[n++] = "sudo";
            if (base_url && *base_url &&
                snprintf(base_env, sizeof base_env, "CPLUS_UPGRADE_BASE_URL=%s",
                         base_url) < (int)sizeof base_env)
                sargv[n++] = base_env;
            if (archive_url && *archive_url &&
                snprintf(archive_env, sizeof archive_env,
                         "CPLUS_ARCHIVE_URL=%s", archive_url) <
                    (int)sizeof archive_env)
                sargv[n++] = archive_env;
            sargv[n++] = (char *)exe;
            sargv[n++] = "upgrade";
            for (int i = 1; i < argc; i++) sargv[n++] = argv[i];
            sargv[n] = NULL;
            setenv("CPLUS_UPGRADE_ELEVATED", "1", 1);
            execvp(sudo_path, sargv);
            ui_error("could not restart with sudo: %s", strerror(errno));
            free(sargv);
        }
    }

    ui_error("%s is not writable", target->prefix);
    if (geteuid() != 0)
        print_elevation_hint(opt, exe);
    fprintf(stderr, "  Or choose a writable prefix with --prefix \"$HOME/.local\".\n");
    return 0;
}

static int detect_platform(char *out, size_t cap) {
    struct utsname u;
    if (uname(&u) != 0 || strcmp(u.sysname, "Linux") != 0) return 0;

    const char *arch = u.machine;
    if (strcmp(arch, "amd64") == 0) arch = "x86_64";
    if (strcmp(arch, "arm64") == 0) arch = "aarch64";
    if (strcmp(arch, "x86_64") != 0 && strcmp(arch, "aarch64") != 0)
        return 0;

    const char *termux = getenv("PREFIX");
    if ((termux && strstr(termux, "com.termux")) || getenv("TERMUX_VERSION")) {
        /* Belum ada asset Termux pada rilis pertama; pakai build dari source. */
        return 0;
    }

    int musl = 0;
    char ldd[4096];
    char *argv[] = { "ldd", "--version", NULL };
    if (sys_run_capture(argv, ldd, sizeof ldd) && strstr(ldd, "musl"))
        musl = 1;
    if (musl)
        return 0;                    /* asset musl menyusul */
    return snprintf(out, cap, "linux-%s", arch) < (int)cap;
}

static int parse_options(int argc, char **argv, Options *opt) {
    memset(opt, 0, sizeof *opt);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return 1;
        } else if (!strcmp(a, "--check")) {
            opt->check_only = 1;
        } else if (!strcmp(a, "--source")) {
            opt->source = 1;
        } else if (!strcmp(a, "--force")) {
            opt->force = 1;
        } else if (!strcmp(a, "--downgrade")) {
            opt->downgrade = 1;
        } else if (!strcmp(a, "-y") || !strcmp(a, "--yes")) {
            opt->yes = 1;
        } else if (!strcmp(a, "-q") || !strcmp(a, "--quiet")) {
            opt->quiet = 1;
        } else if (!strcmp(a, "--no-color")) {
            opt->color = COLOR_NEVER;
        } else if (!strcmp(a, "--color")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cplus: --color requires auto, always, or never\n");
                return 2;
            }
            const char *when = argv[++i];
            if (!strcmp(when, "auto")) opt->color = COLOR_AUTO;
            else if (!strcmp(when, "always")) opt->color = COLOR_ALWAYS;
            else if (!strcmp(when, "never")) opt->color = COLOR_NEVER;
            else {
                fprintf(stderr, "cplus: invalid --color value '%s'\n", when);
                return 2;
            }
        } else if (!strncmp(a, "--color=", 8)) {
            const char *when = a + 8;
            if (!strcmp(when, "auto")) opt->color = COLOR_AUTO;
            else if (!strcmp(when, "always")) opt->color = COLOR_ALWAYS;
            else if (!strcmp(when, "never")) opt->color = COLOR_NEVER;
            else {
                fprintf(stderr, "cplus: invalid --color value '%s'\n", when);
                return 2;
            }
        } else if (!strcmp(a, "--version")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cplus: --version requires a tag\n");
                return 2;
            }
            opt->version = argv[++i];
        } else if (!strcmp(a, "--prefix")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cplus: --prefix requires a path\n");
                return 2;
            }
            opt->prefix = argv[++i];
        } else {
            fprintf(stderr, "cplus: unknown upgrade option '%s' (try --help)\n", a);
            return 2;
        }
    }
    return 0;
}

static int dir_writable(const char *path) {
    return sys_is_dir(path) && access(path, W_OK) == 0;
}

static void build_log_path(char *out, size_t cap, const char *home) {
    const char *tmp = getenv("TMPDIR");
    if (tmp && tmp[0] == '/' && dir_writable(tmp)) {
        snprintf(out, cap, "%s/cplus-build.log", tmp);
        return;
    }

    /* Termux tidak punya /tmp yang bisa ditulis; $PREFIX/tmp adalah lokasi
     * standarnya bila TMPDIR tidak diwariskan ke proses ini. */
    const char *prefix = getenv("PREFIX");
    if (prefix && strstr(prefix, "com.termux")) {
        char termux_tmp[PATH_MAX];
        if (snprintf(termux_tmp, sizeof termux_tmp, "%s/tmp", prefix) <
                (int)sizeof termux_tmp &&
            dir_writable(termux_tmp)) {
            snprintf(out, cap, "%s/cplus-build.log", termux_tmp);
            return;
        }
    }

    if (dir_writable("/tmp")) {
        snprintf(out, cap, "/tmp/cplus-build.log");
        return;
    }

    char cache[PATH_MAX];
    if (snprintf(cache, sizeof cache, "%s/.cache/cplus", home) <
            (int)sizeof cache &&
        sys_mkdir_p(cache)) {
        snprintf(out, cap, "%s/cplus-build.log", cache);
        return;
    }
    snprintf(out, cap, "%s/cplus-build.log", home);
}

static long long file_size(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? (long long)st.st_size : 0;
}

static int source_url(const char *tag, char *out, size_t cap) {
    const char *override = getenv("CPLUS_ARCHIVE_URL");
    if (override && *override)
        return snprintf(out, cap, "%s", override) < (int)cap;
    if (tag && *tag)
        return snprintf(out, cap,
                        "https://codeload.github.com/%s/tar.gz/refs/tags/%s",
                        REPO_SLUG, tag) < (int)cap;
    return snprintf(out, cap,
                    "https://codeload.github.com/%s/tar.gz/refs/heads/master",
                    REPO_SLUG) < (int)cap;
}

static int find_source_dir(const char *root, char *out, size_t cap) {
    char makefile[PATH_MAX];
    if (sys_join_path(makefile, sizeof makefile, root, "Makefile") &&
        access(makefile, R_OK) == 0)
        return snprintf(out, cap, "%s", root) < (int)cap;

    DIR *dir = opendir(root);
    if (!dir) return 0;
    struct dirent *item;
    int found = 0;
    while ((item = readdir(dir)) != NULL) {
        if (item->d_name[0] == '.') continue;
        char child[PATH_MAX];
        if (!sys_join_path(child, sizeof child, root, item->d_name) ||
            !sys_is_dir_nosymlink(child) ||
            !sys_join_path(makefile, sizeof makefile, child, "Makefile"))
            continue;
        if (access(makefile, R_OK) == 0) {
            found = snprintf(out, cap, "%s", child) < (int)cap;
            break;
        }
    }
    closedir(dir);
    return found;
}

static void report_build_failure(const char *log, const char *what) {
    char lines[3][512];
    int total = 0;
    FILE *f = fopen(log, "r");
    if (f) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            if (!strstr(line, "error:") && !strstr(line, "Error:") &&
                !strstr(line, "undefined reference"))
                continue;
            total++;
            if (total <= 3) {
                trim(line);
                snprintf(lines[total - 1], sizeof lines[0], "%.511s", line);
            }
        }
        fclose(f);
    }
    fputc('\n', stderr);
    if (total > 0) {
        fprintf(stderr, "%sError:%s %s failed with %d error(s).\n",
                ansi(ANSI_RED), ansi(ANSI_RESET), what, total);
        for (int i = 0; i < 3 && i < total; i++)
            fprintf(stderr, "  %s\n", lines[i]);
    } else {
        fprintf(stderr, "%sError:%s %s failed.\n",
                ansi(ANSI_RED), ansi(ANSI_RESET), what);
    }
    fprintf(stderr, "\n%sFull log:%s %s\n",
            ansi(ANSI_YELLOW), ansi(ANSI_RESET), log);
}

static int install_from_source(const Target *target, const char *tag,
                               const char *tmp, const char *log) {
    char url[PATH_MAX * 2], archive[PATH_MAX], extract[PATH_MAX], srcdir[PATH_MAX];
    char err[512];

    if (!source_url(tag, url, sizeof url) ||
        !sys_join_path(archive, sizeof archive, tmp, "cplus-source.tar.gz") ||
        !sys_join_path(extract, sizeof extract, tmp, "source")) {
        ui_error("source download path is too long");
        return 1;
    }

    const char *kind = (tag && *tag) ? "tag" : "branch";
    const char *ref = (tag && *tag) ? tag : "master";
    ui_step_begin(4, "Downloading source (%s: %s)", kind, ref);
    if (!cp_download(url, archive, err, sizeof err)) {
        ui_step_failed();
        if (tag && *tag)
            ui_error("tag '%s' not found or could not be downloaded: %s", tag, err);
        else
            ui_error("source download failed: %s", err);
        return 1;
    }
    long long bytes = file_size(archive);
    if (!sys_mkdir_p(extract)) {
        ui_step_failed();
        ui_error("cannot create the source extraction directory");
        return 1;
    }
    {
        char *argv[] = { "tar", "-xzf", archive, "-C", extract, NULL };
        if (!sys_run(argv)) {
            ui_step_failed();
            ui_error("could not extract the source archive");
            return 1;
        }
    }
    if (!find_source_dir(extract, srcdir, sizeof srcdir)) {
        ui_step_failed();
        ui_error("the source archive has an unexpected layout");
        return 1;
    }
    {
        char note[128] = "";
        if (bytes > 0) {
            char size[64];
            format_size(bytes, size, sizeof size);
            snprintf(note, sizeof note, "(%s)", size);
        }
        ui_step_done(note);
    }

    char make_tool[PATH_MAX], compiler[PATH_MAX];
    if (!find_on_path("make", make_tool, sizeof make_tool)) {
        ui_error("required command 'make' was not found in PATH");
        return 1;
    }
    const char *names[] = { "gcc", "clang", "cc", NULL };
    const char *compiler_name = NULL;
    for (int i = 0; names[i]; i++) {
        if (find_on_path(names[i], compiler, sizeof compiler)) {
            compiler_name = names[i];
            break;
        }
    }
    if (!compiler_name) {
        ui_error("a C compiler (gcc, clang, or cc) is required");
        return 1;
    }

    char cc_arg[PATH_MAX + 8], prefix_arg[PATH_MAX + 16];
    if (snprintf(cc_arg, sizeof cc_arg, "CC=%s", compiler) >= (int)sizeof cc_arg ||
        snprintf(prefix_arg, sizeof prefix_arg, "PREFIX=%s", target->prefix) >=
            (int)sizeof prefix_arg) {
        ui_error("build arguments are too long");
        return 1;
    }

    ui_step_begin(4, "Building with %s", compiler_name);
    double started = now_seconds();
    {
        char *argv[] = { make_tool, "-C", srcdir, cc_arg, prefix_arg, NULL };
        if (!sys_run_log(argv, log, 0)) {
            ui_step_failed();
            report_build_failure(log, "compilation");
            return 1;
        }
    }
    double elapsed = now_seconds() - started;
    char note[PATH_MAX + 64];
    snprintf(note, sizeof note, "in %.1fs (log: %s)", elapsed, log);
    ui_step_done(note);

    ui_step_begin(4, "Installing binary and library");
    char built[PATH_MAX], built_lib[PATH_MAX], version[256];
    if (!sys_join_path(built, sizeof built, srcdir, "cplus") ||
        !sys_join_path(built_lib, sizeof built_lib, srcdir, "lib") ||
        !sys_is_regular(built) || !sys_is_dir(built_lib) ||
        !run_version(built, version, sizeof version)) {
        ui_step_failed();
        ui_error("the source build did not produce a working binary");
        return 1;
    }

    if (!sys_mkdir_p(target->bindir) || !sys_mkdir_p(target->libdir)) {
        ui_step_failed();
        ui_error("cannot create %s or %s", target->bindir, target->libdir);
        report_not_writable(target);
        return 1;
    }
    if (access(target->bindir, W_OK) != 0 || access(target->libdir, W_OK) != 0) {
        ui_step_failed();
        ui_error("%s is not writable", target->prefix);
        report_not_writable(target);
        return 1;
    }

    char installed[PATH_MAX], backup[PATH_MAX], lib_backup[PATH_MAX];
    if (!sys_join_path(installed, sizeof installed, target->bindir, "cplus") ||
        !sys_join_path(backup, sizeof backup, target->bindir, "cplus.bak") ||
        !sys_join_path(lib_backup, sizeof lib_backup, tmp, "lib-backup")) {
        ui_step_failed();
        ui_error("install path is too long");
        return 1;
    }
    if (!sys_mkdir_p(lib_backup)) {
        ui_step_failed();
        ui_error("cannot create a library backup directory");
        return 1;
    }
    if (sys_is_dir(target->libdir)) {
        int old_libs = 0;
        if (!copy_libs(target->libdir, lib_backup, &old_libs, err, sizeof err)) {
            ui_step_failed();
            ui_error("cannot back up the installed libraries: %s", err);
            return 1;
        }
    }

    int had_previous = sys_is_regular(installed);
    if (had_previous && !sys_copy_file_atomic(installed, backup, 0755)) {
        ui_step_failed();
        ui_error("cannot back up the existing binary");
        return 1;
    }
    int copied = 0;
    if (!copy_libs(built_lib, target->libdir, &copied, err, sizeof err)) {
        rollback_install(installed, backup, had_previous, target->libdir, lib_backup);
        ui_step_failed();
        ui_error("%s", err);
        return 1;
    }
    if (!sys_copy_file_atomic(built, installed, 0755)) {
        rollback_install(installed, backup, had_previous, target->libdir, lib_backup);
        ui_step_failed();
        ui_error("cannot install the new binary");
        return 1;
    }

    char installed_version[256];
    if (!run_version(installed, installed_version, sizeof installed_version)) {
        rollback_install(installed, backup, had_previous, target->libdir, lib_backup);
        ui_step_failed();
        ui_error("the installed binary failed its self-test; rolled back");
        return 1;
    }
    if (had_previous) unlink(backup);
    clean_version(installed_version);
    ui_step_done(NULL);

    char build[PATH_MAX + 64];
    snprintf(build, sizeof build, "source (log: %s)", log);
    ui_installed(CPLUS_VERSION, installed_version,
                 tag_is_version(tag) ? tag : installed_version,
                 installed, target->libdir, build);
    report_path(installed);
    return 0;
}

static int do_check(const Options *opt, const char *tmp) {
    char tag[128] = "";
    if (opt->version && !normalize_tag(opt->version, tag, sizeof tag)) {
        fprintf(stderr, "cplus: invalid version tag\n");
        return 2;
    }
    char base[PATH_MAX * 2];
    if (!base_url(base, sizeof base, tag[0] ? tag : NULL)) {
        fprintf(stderr, "cplus: release URL is too long\n");
        return 2;
    }

    char remote[128], err[512];
    int ok = fetch_version(base, tmp, remote, sizeof remote, err, sizeof err);
    int default_channel = !*tag && (!getenv("CPLUS_UPGRADE_BASE_URL") ||
                                    !*getenv("CPLUS_UPGRADE_BASE_URL"));
    if (!ok && default_channel &&
        fetch_version(RAW_MASTER, tmp, remote, sizeof remote, err, sizeof err))
        ok = 1;
    if (!ok) {
        if (tag[0] && tag_fetch_is_not_found(err))
            report_tag_not_found(tag, err, tmp);
        else if (tag[0])
            ui_error("could not fetch tag '%s': %s", tag, err);
        else
            ui_error("could not determine the available version: %s", err);
        return 2;
    }

    if (cp_version_cmp(CPLUS_VERSION, remote) < 0) {
        ui_update_available(CPLUS_VERSION, remote);
        return 1;
    }
    ui_up_to_date(CPLUS_VERSION);
    return 0;
}

static int install_release(const Target *target, const char *tmp, const char *tag,
                           const char *remote, const char *platform) {
    char base[PATH_MAX * 2];
    if (!base_url(base, sizeof base, tag && *tag ? tag : NULL)) {
        ui_error("release URL is too long");
        return 1;
    }

    char asset[256];
    snprintf(asset, sizeof asset, "cplus-%s.tar.gz", platform);

    char archive[PATH_MAX], sums[PATH_MAX];
    char archive_url[PATH_MAX * 3], sums_url[PATH_MAX * 3];
    if (!sys_join_path(archive, sizeof archive, tmp, asset) ||
        !sys_join_path(sums, sizeof sums, tmp, SUMS_NAME) ||
        snprintf(archive_url, sizeof archive_url, "%s/%s", base, asset) >=
            (int)sizeof archive_url ||
        snprintf(sums_url, sizeof sums_url, "%s/%s", base, SUMS_NAME) >=
            (int)sizeof sums_url) {
        ui_error("download path is too long");
        return 1;
    }

    char err[512];
    ui_step_begin(4, "Downloading C+ %s for %s", remote, platform);
    if (!cp_download(archive_url, archive, err, sizeof err)) {
        ui_step_failed();
        ui_error("download failed: %s", err);
        return 1;
    }
    long long bytes = file_size(archive);
    if (!cp_download(sums_url, sums, err, sizeof err)) {
        ui_step_failed();
        ui_error("checksum download failed: %s", err);
        return 1;
    }
    {
        char note[128] = "", size[64];
        if (bytes > 0) {
            format_size(bytes, size, sizeof size);
            snprintf(note, sizeof note, "(%s)", size);
        }
        ui_step_done(note);
    }

    ui_step_begin(4, "Verifying checksum");
    char expected[65], actual[65];
    if (!checksum_lookup(sums, asset, expected, err, sizeof err)) {
        ui_step_failed();
        ui_error("%s", err);
        return 1;
    }
    if (!cp_sha256_file_hex(archive, actual)) {
        ui_step_failed();
        ui_error("cannot hash the downloaded archive");
        return 1;
    }
    if (strcmp(expected, actual) != 0) {
        ui_step_failed();
        ui_error("checksum mismatch for %s", asset);
        return 1;
    }
    if (!validate_tar(archive, err, sizeof err)) {
        ui_step_failed();
        ui_error("%s", err);
        return 1;
    }

    char extract[PATH_MAX];
    if (!sys_join_path(extract, sizeof extract, tmp, "extract") ||
        !sys_mkdir_p(extract)) {
        ui_step_failed();
        ui_error("cannot create the extraction directory");
        return 1;
    }
    {
        char *argv[] = { "tar", "-xzf", (char *)archive, "-C", extract, NULL };
        if (!sys_run(argv)) {
            ui_step_failed();
            ui_error("could not extract the archive");
            return 1;
        }
    }

    char staged[PATH_MAX], staged_lib[PATH_MAX];
    if (!sys_join_path(staged, sizeof staged, extract, "cplus") ||
        !sys_join_path(staged_lib, sizeof staged_lib, extract, "lib") ||
        !sys_is_regular_nosymlink(staged) || !sys_is_dir(staged_lib)) {
        ui_step_failed();
        ui_error("the archive does not contain cplus and lib/");
        return 1;
    }
    chmod(staged, 0755);

    char staged_version[256];
    if (!run_version(staged, staged_version, sizeof staged_version)) {
        ui_step_failed();
        ui_error("the downloaded binary cannot run on this system");
        return 1;
    }
    ui_step_done(NULL);

    ui_step_begin(4, "Installing binary and library");
    if (!sys_mkdir_p(target->bindir) || !sys_mkdir_p(target->libdir)) {
        ui_step_failed();
        ui_error("cannot create %s or %s", target->bindir, target->libdir);
        report_not_writable(target);
        return 1;
    }
    if (access(target->bindir, W_OK) != 0 || access(target->libdir, W_OK) != 0) {
        ui_step_failed();
        ui_error("%s is not writable", target->prefix);
        report_not_writable(target);
        return 1;
    }

    char installed[PATH_MAX], backup[PATH_MAX], lib_backup[PATH_MAX];
    if (!sys_join_path(installed, sizeof installed, target->bindir, "cplus") ||
        !sys_join_path(backup, sizeof backup, target->bindir, "cplus.bak") ||
        !sys_join_path(lib_backup, sizeof lib_backup, tmp, "lib-backup")) {
        ui_step_failed();
        ui_error("install path is too long");
        return 1;
    }
    if (!sys_mkdir_p(lib_backup)) {
        ui_step_failed();
        ui_error("cannot create a library backup directory");
        return 1;
    }
    if (sys_is_dir(target->libdir)) {
        int old_libs = 0;
        if (!copy_libs(target->libdir, lib_backup, &old_libs, err, sizeof err)) {
            ui_step_failed();
            ui_error("cannot back up the installed libraries: %s", err);
            return 1;
        }
    }

    int had_previous = sys_is_regular(installed);
    if (had_previous && !sys_copy_file_atomic(installed, backup, 0755)) {
        ui_step_failed();
        ui_error("cannot back up the existing binary");
        return 1;
    }
    if (!sys_copy_file_atomic(staged, installed, 0755)) {
        if (had_previous) unlink(backup);
        ui_step_failed();
        ui_error("cannot install the new binary");
        return 1;
    }

    int copied = 0;
    if (!copy_libs(staged_lib, target->libdir, &copied, err, sizeof err)) {
        rollback_install(installed, backup, had_previous, target->libdir, lib_backup);
        ui_step_failed();
        ui_error("%s", err);
        return 1;
    }

    char installed_version[256];
    if (!run_version(installed, installed_version, sizeof installed_version)) {
        rollback_install(installed, backup, had_previous, target->libdir, lib_backup);
        ui_step_failed();
        ui_error("the installed binary failed its self-test; rolled back");
        return 1;
    }
    clean_version(installed_version);

    if (had_previous) unlink(backup);
    ui_step_done(NULL);

    char build[256];
    snprintf(build, sizeof build, "release (%s)", platform);
    ui_installed(CPLUS_VERSION, installed_version, remote,
                 installed, target->libdir, build);
    report_path(installed);
    return 0;
}

static int confirm_source_build(const Options *opt, const char *prefix,
                                const char *version) {
    char question[PATH_MAX + 256];
    int downgrade = tag_is_version(version) &&
                    cp_version_cmp(CPLUS_VERSION, version) > 0;
    if (downgrade) warn_downgrade(CPLUS_VERSION, tag_version_text(version));
    if (version && *version)
        snprintf(question, sizeof question,
                 "Build and install C+ %s from source into %s? (requires a compiler)",
                 version, prefix);
    else
        snprintf(question, sizeof question,
                 "Build and install C+ from source into %s? (requires a compiler)",
                 prefix);
    if (confirm_yes(opt, question)) return 1;
    printf("Upgrade cancelled.\n");
    return 0;
}

static int confirm_release_install(const Options *opt, const Target *target,
                                   const char *remote) {
    char question[PATH_MAX + 512];
    int cmp = cp_version_cmp(CPLUS_VERSION, remote);
    if (cmp == 0)
        snprintf(question, sizeof question,
                 "C+ %s is already installed at %s. Reinstall it?",
                 CPLUS_VERSION, target->prefix);
    else if (cmp < 0)
        snprintf(question, sizeof question, "Upgrade C+ %s -> %s at %s?",
                 CPLUS_VERSION, remote, target->prefix);
    else {
        warn_downgrade(CPLUS_VERSION, remote);
        snprintf(question, sizeof question,
                 "DOWNGRADE C+ %s -> %s at %s?",
                 CPLUS_VERSION, remote, target->prefix);
    }
    if (confirm_yes(opt, question)) return 1;
    printf("Upgrade cancelled.\n");
    return 0;
}

int upgrade_run(int argc, char **argv, const char *argv0) {
    Options opt;
    int parsed = parse_options(argc, argv, &opt);
    if (parsed != 0) return parsed == 1 ? 0 : 2;

    const char *home = getenv("HOME");
    if (!home || !*home) home = "/tmp";

    ui_color = want_color((ColorMode)opt.color);
    ui_quiet = opt.quiet;

    char tmp[PATH_MAX];
    if (!sys_make_temp_dir(tmp, sizeof tmp, home, "cplus-upgrade-XXXXXX")) {
        ui_error("cannot create a temporary directory");
        return 1;
    }

    char tag[128] = "";
    if (opt.version && !normalize_tag(opt.version, tag, sizeof tag)) {
        ui_error("invalid version tag");
        sys_remove_tree(tmp);
        return 2;
    }

    if (opt.check_only) {
        int status = do_check(&opt, tmp);
        sys_remove_tree(tmp);
        return status;
    }

    char exe[PATH_MAX], exedir[PATH_MAX];
    self_path(argv0, exe, sizeof exe);
    snprintf(g_exe_path, sizeof g_exe_path, "%s", exe);
    path_dir(exe, exedir, sizeof exedir);
    if (opt.prefix && (!*opt.prefix || opt.prefix[0] != '/')) {
        ui_error("--prefix must be an absolute path");
        sys_remove_tree(tmp);
        return 2;
    }
    Target target;
    if (!resolve_target(&opt, exe, &target)) {
        ui_error("install path is too long");
        sys_remove_tree(tmp);
        return 1;
    }

    if (!opt.prefix && looks_like_development(exedir)) {
        if (!opt.force) {
            ui_error("refusing to overwrite a development build at %s", exedir);
            fprintf(stderr,
                    "  Use `make install PREFIX=...` or `cplus upgrade --prefix \"$HOME/.local\"`.\n"
                    "  Pass --force to replace this binary anyway.\n");
            sys_remove_tree(tmp);
            return 1;
        }
        if (!use_development_target(exedir, &target)) {
            ui_error("install path is too long");
            sys_remove_tree(tmp);
            return 1;
        }
    }

    if (!ensure_target_writable(&opt, &target, exe, argv, argc)) {
        sys_remove_tree(tmp);
        return 1;
    }

    char log[PATH_MAX];
    build_log_path(log, sizeof log, home);

    if (opt.source) {
        /* Downgrade via source juga butuh --force/--downgrade (#11); tanpa
         * itu, jangan mulai build versi lama. */
        if (tag_is_version(tag) && cp_version_cmp(CPLUS_VERSION, tag) > 0 &&
            !opt.force && !opt.downgrade) {
            ui_newer(CPLUS_VERSION, tag_version_text(tag));
            sys_remove_tree(tmp);
            return 0;
        }
        if (!confirm_source_build(&opt, target.prefix, tag[0] ? tag : NULL)) {
            sys_remove_tree(tmp);
            return 0;
        }
        ui_step = 0;
        ui_step_begin(4, "Checking for prebuilt binary");
        ui_step_note("skipped (--source)");
        int status = install_from_source(&target, tag[0] ? tag : NULL,
                                         tmp, log);
        sys_remove_tree(tmp);
        return status;
    }

    char platform[128];
    int has_platform = detect_platform(platform, sizeof platform);
    char remote[128], err[512];
    int have_remote = fetch_remote_version(tmp, tag[0] ? tag : NULL,
                                           remote, sizeof remote, err, sizeof err);

    int default_channel = !tag[0] && (!getenv("CPLUS_UPGRADE_BASE_URL") ||
                                      !*getenv("CPLUS_UPGRADE_BASE_URL"));
    if (!have_remote) {
        if (!default_channel) {
            if (tag[0] && tag_fetch_is_not_found(err))
                report_tag_not_found(tag, err, tmp);
            else if (tag[0])
                ui_error("could not fetch tag '%s': %s", tag, err);
            else
                ui_error("%s", err);
            sys_remove_tree(tmp);
            return 1;
        }
        if (!confirm_source_build(&opt, target.prefix, tag[0] ? tag : NULL)) {
            sys_remove_tree(tmp);
            return 0;
        }
        ui_step = 0;
        ui_step_begin(4, "Checking for prebuilt binary");
        ui_step_note(has_platform ? "release metadata unavailable"
                                  : "not available for this platform");
        int status = install_from_source(&target, tag[0] ? tag : NULL,
                                         tmp, log);
        sys_remove_tree(tmp);
        return status;
    }

    int cmp = cp_version_cmp(CPLUS_VERSION, remote);
    if (cmp == 0 && !opt.force && !opt.downgrade) {
        ui_already_current(CPLUS_VERSION);
        sys_remove_tree(tmp);
        return 0;
    }
    if (cmp > 0 && !opt.force && !opt.downgrade) {
        ui_newer(CPLUS_VERSION, remote);
        sys_remove_tree(tmp);
        return 0;
    }

    if (!has_platform) {
        if (!confirm_source_build(&opt, target.prefix, remote)) {
            sys_remove_tree(tmp);
            return 0;
        }
        ui_step = 0;
        ui_step_begin(4, "Checking for prebuilt binary");
        ui_step_note("not available for this platform");
        int status = install_from_source(&target, tag[0] ? tag : NULL,
                                         tmp, log);
        sys_remove_tree(tmp);
        return status;
    }

    if (!confirm_release_install(&opt, &target, remote)) {
        sys_remove_tree(tmp);
        return 0;
    }
    ui_step = 0;
    ui_step_begin(4, "Checking for prebuilt binary");
    {
        char note[160];
        snprintf(note, sizeof note, "(%s)", platform);
        ui_step_done(note);
    }
    int status = install_release(&target, tmp, tag[0] ? tag : NULL,
                                 remote, platform);
    sys_remove_tree(tmp);
    return status;
}
