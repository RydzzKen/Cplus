#define _XOPEN_SOURCE 700
#include "upgrade.h"
#include "download.h"
#include "sha256.h"
#include "sysutil.h"
#include "version.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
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
#define INSTALLER_URL RAW_MASTER "/install.sh"
#define SUMS_NAME "SHA256SUMS"

typedef struct {
    int check_only;
    int source;
    int force;
    int yes;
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
        "  --source          build and install from source via install.sh\n"
        "  --force           reinstall even if already up to date; allow dev builds\n"
        "  --version TAG     install a specific release tag (e.g. v0.10.0)\n"
        "  --prefix PATH     install under PATH (default: the current prefix)\n"
        "  -y, --yes         do not ask for confirmation (automatic when not a terminal)\n"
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
    char found[PATH_MAX];
    if (find_on_path("cplus", found, sizeof found)) {
        if (!same_file(found, installed))
            printf("Warning: 'cplus' in PATH is %s, not %s.\n"
                   "         Run 'hash -r' and put the install directory first in PATH.\n",
                   found, installed);
    } else {
        char dir[PATH_MAX];
        path_dir(installed, dir, sizeof dir);
        printf("Add this to your shell config: export PATH=\"%s:$PATH\"\n", dir);
    }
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
        } else if (!strcmp(a, "-y") || !strcmp(a, "--yes")) {
            opt->yes = 1;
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

static int install_from_source(const char *prefix, const char *tag,
                               const char *tmp) {
    const char *installer = getenv("CPLUS_INSTALLER_URL");
    if (!installer || !*installer) installer = INSTALLER_URL;

    char script[PATH_MAX];
    char url[PATH_MAX * 2];
    if (!sys_join_path(script, sizeof script, tmp, "install.sh") ||
        snprintf(url, sizeof url, "%s", installer) >= (int)sizeof url) {
        fprintf(stderr, "cplus: installer path is too long\n");
        return 1;
    }
    char err[512];
    printf("Downloading the C+ source installer...\n");
    if (!cp_download(url, script, err, sizeof err)) {
        fprintf(stderr, "cplus: could not download install.sh: %s\n", err);
        return 1;
    }

    char *args[7];
    int n = 0;
    args[n++] = "sh";
    args[n++] = script;
    args[n++] = "--prefix";
    args[n++] = (char *)prefix;
    if (tag && *tag) {
        args[n++] = "--tag";
        args[n++] = (char *)tag;
    }
    args[n] = NULL;
    if (!sys_run(args)) {
        fprintf(stderr, "cplus: source build failed\n");
        return 1;
    }

    char bindir[PATH_MAX], installed[PATH_MAX], version[256];
    if (!sys_join_path(bindir, sizeof bindir, prefix, "bin") ||
        !sys_join_path(installed, sizeof installed, bindir, "cplus") ||
        !sys_is_regular(installed) ||
        !run_version(installed, version, sizeof version)) {
        fprintf(stderr, "cplus: the source build did not install a working binary\n");
        return 1;
    }
    trim(version);
    printf("C+ installed: %s\n", version);
    printf("Binary      : %s\n", installed);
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
    const char *channel = "release";
    int default_channel = !*tag && (!getenv("CPLUS_UPGRADE_BASE_URL") ||
                                    !*getenv("CPLUS_UPGRADE_BASE_URL"));
    if (!ok && default_channel &&
        fetch_version(RAW_MASTER, tmp, remote, sizeof remote, err, sizeof err)) {
        ok = 1;
        channel = "master (unreleased)";
    }
    if (!ok) {
        fprintf(stderr, "cplus: could not determine the available version: %s\n", err);
        return 2;
    }

    printf("Current: C+ %s\n", CPLUS_VERSION);
    printf("Latest:  %s (%s)\n", remote, channel);
    if (cp_version_cmp(CPLUS_VERSION, remote) < 0) {
        printf("Update available: run 'cplus upgrade'.\n");
        return 1;
    }
    printf("C+ %s is up to date.\n", CPLUS_VERSION);
    return 0;
}

static int install_release(const Options *opt, const Target *target,
                           const char *tmp, const char *tag) {
    char base[PATH_MAX * 2];
    if (!base_url(base, sizeof base, tag && *tag ? tag : NULL)) {
        fprintf(stderr, "cplus: release URL is too long\n");
        return 1;
    }

    char err[512], remote[128];
    if (!fetch_version(base, tmp, remote, sizeof remote, err, sizeof err)) {
        fprintf(stderr, "cplus: no release metadata available: %s\n", err);
        return 1;
    }
    if (cp_version_cmp(CPLUS_VERSION, remote) > 0 && !opt->force) {
        printf("C+ %s is newer than the available release %s; nothing to do.\n",
               CPLUS_VERSION, remote);
        return 0;
    }
    if (cp_version_cmp(CPLUS_VERSION, remote) == 0 && !opt->force) {
        printf("C+ %s is already up to date.\n", CPLUS_VERSION);
        return 0;
    }

    char platform[128];
    if (!detect_platform(platform, sizeof platform)) {
        fprintf(stderr, "cplus: no prebuilt binary is available for this platform\n");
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
        fprintf(stderr, "cplus: download path is too long\n");
        return 1;
    }

    printf("Downloading C+ %s for %s...\n", remote, platform);
    if (!cp_download(archive_url, archive, err, sizeof err)) {
        fprintf(stderr, "cplus: download failed: %s\n", err);
        return 1;
    }
    if (!cp_download(sums_url, sums, err, sizeof err)) {
        fprintf(stderr, "cplus: checksum download failed: %s\n", err);
        return 1;
    }

    char expected[65], actual[65];
    if (!checksum_lookup(sums, asset, expected, err, sizeof err)) {
        fprintf(stderr, "cplus: %s\n", err);
        return 1;
    }
    if (!cp_sha256_file_hex(archive, actual)) {
        fprintf(stderr, "cplus: cannot hash the downloaded archive\n");
        return 1;
    }
    if (strcmp(expected, actual) != 0) {
        fprintf(stderr, "cplus: checksum mismatch for %s\n", asset);
        return 1;
    }

    if (!validate_tar(archive, err, sizeof err)) {
        fprintf(stderr, "cplus: %s\n", err);
        return 1;
    }

    char extract[PATH_MAX];
    if (!sys_join_path(extract, sizeof extract, tmp, "extract") ||
        !sys_mkdir_p(extract)) {
        fprintf(stderr, "cplus: cannot create the extraction directory\n");
        return 1;
    }
    {
        char *argv[] = { "tar", "-xzf", (char *)archive, "-C", extract, NULL };
        if (!sys_run(argv)) {
            fprintf(stderr, "cplus: could not extract the archive\n");
            return 1;
        }
    }

    char staged[PATH_MAX], staged_lib[PATH_MAX];
    if (!sys_join_path(staged, sizeof staged, extract, "cplus") ||
        !sys_join_path(staged_lib, sizeof staged_lib, extract, "lib") ||
        !sys_is_regular_nosymlink(staged) || !sys_is_dir(staged_lib)) {
        fprintf(stderr, "cplus: the archive does not contain cplus and lib/\n");
        return 1;
    }
    chmod(staged, 0755);

    char staged_version[256];
    if (!run_version(staged, staged_version, sizeof staged_version)) {
        fprintf(stderr, "cplus: the downloaded binary cannot run on this system\n");
        return 1;
    }
    trim(staged_version);

    if (!sys_mkdir_p(target->bindir) || !sys_mkdir_p(target->libdir)) {
        fprintf(stderr, "cplus: cannot create %s or %s\n", target->bindir, target->libdir);
        fprintf(stderr, "       Try sudo, or choose a writable prefix with --prefix \"$HOME/.local\".\n");
        return 1;
    }
    if (access(target->bindir, W_OK) != 0 || access(target->libdir, W_OK) != 0) {
        fprintf(stderr, "cplus: %s is not writable\n", target->prefix);
        fprintf(stderr, "       Try sudo, or choose a writable prefix with --prefix \"$HOME/.local\".\n");
        return 1;
    }

    char installed[PATH_MAX], backup[PATH_MAX], lib_backup[PATH_MAX];
    if (!sys_join_path(installed, sizeof installed, target->bindir, "cplus") ||
        !sys_join_path(backup, sizeof backup, target->bindir, "cplus.bak") ||
        !sys_join_path(lib_backup, sizeof lib_backup, tmp, "lib-backup")) {
        fprintf(stderr, "cplus: install path is too long\n");
        return 1;
    }
    if (!sys_mkdir_p(lib_backup)) {
        fprintf(stderr, "cplus: cannot create a library backup directory\n");
        return 1;
    }
    if (sys_is_dir(target->libdir)) {
        int old_libs = 0;
        if (!copy_libs(target->libdir, lib_backup, &old_libs, err, sizeof err)) {
            fprintf(stderr, "cplus: cannot back up the installed libraries: %s\n", err);
            return 1;
        }
    }

    int had_previous = sys_is_regular(installed);
    if (had_previous && !sys_copy_file_atomic(installed, backup, 0755)) {
        fprintf(stderr, "cplus: cannot back up the existing binary\n");
        return 1;
    }
    if (!sys_copy_file_atomic(staged, installed, 0755)) {
        if (had_previous) unlink(backup);
        fprintf(stderr, "cplus: cannot install the new binary\n");
        return 1;
    }

    int copied = 0;
    if (!copy_libs(staged_lib, target->libdir, &copied, err, sizeof err)) {
        rollback_install(installed, backup, had_previous, target->libdir, lib_backup);
        fprintf(stderr, "cplus: %s\n", err);
        return 1;
    }

    char installed_version[256];
    if (!run_version(installed, installed_version, sizeof installed_version)) {
        rollback_install(installed, backup, had_previous, target->libdir, lib_backup);
        fprintf(stderr, "cplus: the installed binary failed its self-test; rolled back\n");
        return 1;
    }
    trim(installed_version);

    if (had_previous) unlink(backup);

    printf("C+ upgraded: %s -> %s\n", CPLUS_VERSION, installed_version);
    printf("Binary  : %s\n", installed);
    printf("Library : %s (%d files)\n", target->libdir, copied);
    report_path(installed);
    return 0;
}

static int confirm_source_build(const Options *opt, const char *prefix,
                                const char *version) {
    char question[PATH_MAX + 256];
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
    else
        snprintf(question, sizeof question,
                 "C+ %s is newer than %s. Install %s anyway at %s?",
                 CPLUS_VERSION, remote, remote, target->prefix);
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

    char tmp[PATH_MAX];
    if (!sys_make_temp_dir(tmp, sizeof tmp, home, "cplus-upgrade-XXXXXX")) {
        fprintf(stderr, "cplus: cannot create a temporary directory\n");
        return 1;
    }

    char tag[128] = "";
    if (opt.version && !normalize_tag(opt.version, tag, sizeof tag)) {
        fprintf(stderr, "cplus: invalid version tag\n");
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
    path_dir(exe, exedir, sizeof exedir);
    if (opt.prefix && (!*opt.prefix || opt.prefix[0] != '/')) {
        fprintf(stderr, "cplus: --prefix must be an absolute path\n");
        sys_remove_tree(tmp);
        return 2;
    }
    Target target;
    if (!resolve_target(&opt, exe, &target)) {
        fprintf(stderr, "cplus: install path is too long\n");
        sys_remove_tree(tmp);
        return 1;
    }

    if (!opt.prefix && looks_like_development(exedir)) {
        if (!opt.force) {
            fprintf(stderr,
                    "cplus: refusing to overwrite a development build at %s\n"
                    "       Use `make install PREFIX=...` or `cplus upgrade --prefix \"$HOME/.local\"`.\n"
                    "       Pass --force to replace this binary anyway.\n",
                    exedir);
            sys_remove_tree(tmp);
            return 1;
        }
        if (!use_development_target(exedir, &target)) {
            fprintf(stderr, "cplus: install path is too long\n");
            sys_remove_tree(tmp);
            return 1;
        }
    }

    if (opt.source) {
        if (!confirm_source_build(&opt, target.prefix, tag[0] ? tag : NULL)) {
            sys_remove_tree(tmp);
            return 0;
        }
        int status = install_from_source(target.prefix, tag[0] ? tag : NULL, tmp);
        sys_remove_tree(tmp);
        return status;
    }

    char platform[128];
    if (!detect_platform(platform, sizeof platform)) {
        char remote[128], verr[512];
        int known = fetch_remote_version(tmp, tag[0] ? tag : NULL,
                                         remote, sizeof remote, verr, sizeof verr);
        if (known && !opt.force && cp_version_cmp(CPLUS_VERSION, remote) >= 0) {
            printf("C+ %s is already up to date.\n", CPLUS_VERSION);
            sys_remove_tree(tmp);
            return 0;
        }
        printf("No prebuilt binary for this platform; building from source instead.\n");
        const char *shown = known ? remote : (tag[0] ? tag : NULL);
        if (!confirm_source_build(&opt, target.prefix, shown)) {
            sys_remove_tree(tmp);
            return 0;
        }
        int status = install_from_source(target.prefix, tag[0] ? tag : NULL, tmp);
        sys_remove_tree(tmp);
        return status;
    }

    char base[PATH_MAX * 2];
    if (!base_url(base, sizeof base, tag[0] ? tag : NULL)) {
        fprintf(stderr, "cplus: release URL is too long\n");
        sys_remove_tree(tmp);
        return 1;
    }
    char remote[128], err[512];
    if (!fetch_version(base, tmp, remote, sizeof remote, err, sizeof err)) {
        if (!tag[0] && (!getenv("CPLUS_UPGRADE_BASE_URL") || !*getenv("CPLUS_UPGRADE_BASE_URL"))) {
            printf("No release metadata found; building from source instead.\n");
            if (!confirm_source_build(&opt, target.prefix, NULL)) {
                sys_remove_tree(tmp);
                return 0;
            }
            int status = install_from_source(target.prefix, NULL, tmp);
            sys_remove_tree(tmp);
            return status;
        }
        fprintf(stderr, "cplus: %s\n", err);
        sys_remove_tree(tmp);
        return 1;
    }

    if (cp_version_cmp(CPLUS_VERSION, remote) == 0 && !opt.force) {
        printf("C+ %s is already up to date.\n", CPLUS_VERSION);
        sys_remove_tree(tmp);
        return 0;
    }
    if (cp_version_cmp(CPLUS_VERSION, remote) > 0 && !opt.force) {
        printf("C+ %s is newer than the available release %s; nothing to do.\n",
               CPLUS_VERSION, remote);
        sys_remove_tree(tmp);
        return 0;
    }

    if (!confirm_release_install(&opt, &target, remote)) {
        sys_remove_tree(tmp);
        return 0;
    }

    int status = install_release(&opt, &target, tmp, tag[0] ? tag : NULL);
    sys_remove_tree(tmp);
    return status;
}
