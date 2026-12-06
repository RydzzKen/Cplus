#define _XOPEN_SOURCE 700
#include "package.h"
#include "json.h"
#include "env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <dirent.h>
#include <limits.h>
#include <errno.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define REGISTRY_URL "https://github.com/RydzzKen/cplus-registry.git"

static int valid_name(const char *s) {
    if (!s || !*s || (!isalpha((unsigned char)s[0]) && s[0] != '_')) return 0;
    for (const unsigned char *p = (const unsigned char *)s + 1; *p; p++)
        if (!isalnum(*p) && *p != '_') return 0;
    return 1;
}

static int valid_commit(const char *s) {
    if (!s || strlen(s) != 40) return 0;
    for (int i = 0; i < 40; i++)
        if (!isxdigit((unsigned char)s[i])) return 0;
    return 1;
}

static int valid_version(const char *s) {
    if (!s || !*s) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (!isalnum(*p) && *p != '.' && *p != '-' && *p != '+') return 0;
    return 1;
}

static int valid_repo(const char *s) {
    const char *prefix = "https://github.com/";
    if (!s || strncmp(s, prefix, strlen(prefix)) != 0) return 0;
    const char *path = s + strlen(prefix);
    const char *slash = strchr(path, '/');
    if (!slash || slash == path || !slash[1] || strchr(slash + 1, '/')) return 0;
    size_t repo_len = strlen(slash + 1);
    if (repo_len <= 4 || strcmp(slash + 1 + repo_len - 4, ".git") != 0) return 0;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++)
        if (!isalnum(*p) && *p != '_' && *p != '-' && *p != '.' && *p != '/') return 0;
    return strstr(path, "..") == NULL;
}

static int valid_entry(const char *s) {
    if (!s || !*s || *s == '/' || s[strlen(s) - 1] == '/') return 0;
    size_t n = strlen(s);
    if (n <= 3 || strcmp(s + n - 3, ".cp") != 0) return 0;
    const char *part = s;
    for (const unsigned char *p = (const unsigned char *)s;; p++) {
        if (*p && *p != '/') {
            if (!isalnum(*p) && *p != '_' && *p != '-' && *p != '.') return 0;
            continue;
        }
        size_t len = (const char *)p - part;
        if (len == 0 || (len == 1 && part[0] == '.') ||
            (len == 2 && part[0] == '.' && part[1] == '.')) return 0;
        if (!*p) break;
        part = (const char *)p + 1;
    }
    return 1;
}

static int regular_entry_without_symlinks(const char *root, const char *entry) {
    char relative[PATH_MAX], path[PATH_MAX];
    if (strlen(entry) >= sizeof relative) return 0;
    snprintf(relative, sizeof relative, "%s", entry);
    snprintf(path, sizeof path, "%s", root);
    char *save = NULL;
    char *part = strtok_r(relative, "/", &save);
    while (part) {
        if (strlen(path) + strlen(part) + 2 >= sizeof path) return 0;
        strcat(path, "/");
        strcat(path, part);
        char *next = strtok_r(NULL, "/", &save);
        struct stat st;
        if (lstat(path, &st) != 0) return 0;
        if (next ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)) return 0;
        part = next;
    }
    return 1;
}

/* Run git without a shell, so registry data can never become shell syntax. */
static int run_git(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        execvp("git", argv);
        _exit(127);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 0;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }
    DIR *dir = opendir(path);
    if (!dir) return;
    struct dirent *item;
    while ((item = readdir(dir)) != NULL) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0) continue;
        char child[PATH_MAX];
        if (snprintf(child, sizeof child, "%s/%s", path, item->d_name) < (int)sizeof child)
            remove_tree(child);
    }
    closedir(dir);
    rmdir(path);
}

static int mkdir_p(const char *path) {
    char buf[PATH_MAX];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof buf) return 0;
    memcpy(buf, path, n + 1);
    for (char *p = buf + 1; ; p++) {
        if (*p != '/' && *p != '\0') continue;
        char saved = *p;
        *p = '\0';
        if (mkdir(buf, 0700) != 0 && errno != EEXIST) return 0;
        struct stat st;
        if (stat(buf, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
        *p = saved;
        if (!saved) break;
    }
    return 1;
}

static int make_temp_dir(char *out, size_t cap, const char *home) {
    const char *tmpdir = getenv("TMPDIR");
    if (tmpdir && tmpdir[0] == '/') {
        if (snprintf(out, cap, "%s/cplus-install-XXXXXX", tmpdir) < (int)cap &&
            mkdtemp(out))
            return 1;
    }

    char fallback[PATH_MAX];
    if (snprintf(fallback, sizeof fallback, "%s/.cache/cplus/tmp", home) >= (int)sizeof fallback ||
        !mkdir_p(fallback))
        return 0;
    return snprintf(out, cap, "%s/cplus-install-XXXXXX", fallback) < (int)cap &&
           mkdtemp(out) != NULL;
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long size = ftell(f);
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *buf = malloc((size_t)size + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)size, f);
    buf[got] = '\0';
    fclose(f);
    return buf;
}

static int join_path(char *out, size_t cap, const char *base, const char *leaf) {
    size_t a = strlen(base), b = strlen(leaf);
    if (a + b + 2 > cap) return 0;
    memcpy(out, base, a);
    out[a] = '/';
    memcpy(out + a + 1, leaf, b + 1);
    return 1;
}

static Value registry_field(const char *doc, const char *name, const char *field) {
    char path[512];
    snprintf(path, sizeof path, "modules.%s.%s", name, field);
    Value args[2];
    args[0] = value_string(doc, (int)strlen(doc));
    args[1] = value_string(path, (int)strlen(path));
    Value result = json_call(0, "get", 3, args, 2);
    value_free(args[0]);
    value_free(args[1]);
    return result;
}

static int copy_to_install(const char *source, const char *dest_dir, const char *name) {
    char dest[PATH_MAX], temp[PATH_MAX];
    if (snprintf(dest, sizeof dest, "%s/%s.cp", dest_dir, name) >= (int)sizeof dest ||
        snprintf(temp, sizeof temp, "%s/.%s.cp.tmpXXXXXX", dest_dir, name) >= (int)sizeof temp)
        return 0;
    if (access(dest, F_OK) == 0) {
        fprintf(stderr, "cplus: module '%s' is already installed\n", name);
        return 0;
    }
    FILE *in = fopen(source, "rb");
    if (!in) return 0;
    int fd = mkstemp(temp);
    if (fd < 0) { fclose(in); return 0; }
    FILE *out = fdopen(fd, "wb");
    if (!out) { close(fd); unlink(temp); fclose(in); return 0; }
    fchmod(fd, 0644);
    char buffer[8192];
    size_t n;
    int ok = 1;
    while ((n = fread(buffer, 1, sizeof buffer, in)) > 0)
        if (fwrite(buffer, 1, n, out) != n) { ok = 0; break; }
    if (ferror(in)) ok = 0;
    if (fclose(in) != 0) ok = 0;
    if (fclose(out) != 0) ok = 0;
    if (ok && rename(temp, dest) == 0) return 1;
    unlink(temp);
    return 0;
}

int package_install(const char *name) {
    if (!valid_name(name)) {
        fprintf(stderr, "cplus: invalid module name '%s' (use an identifier: letters, numbers, '_')\n",
                name ? name : "");
        return 2;
    }
    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "cplus: HOME is not set; cannot choose an install directory\n");
        return 1;
    }
    char module_dir[PATH_MAX], installed[PATH_MAX];
    if (snprintf(module_dir, sizeof module_dir, "%s/.local/share/cplus/modules", home) >= (int)sizeof module_dir ||
        snprintf(installed, sizeof installed, "%s/%s.cp", module_dir, name) >= (int)sizeof installed) {
        fprintf(stderr, "cplus: install path is too long\n");
        return 1;
    }
    if (access(installed, F_OK) == 0) {
        fprintf(stderr, "cplus: module '%s' is already installed\n", name);
        return 1;
    }
    char temp[PATH_MAX];
    if (!make_temp_dir(temp, sizeof temp, home)) {
        fprintf(stderr, "cplus: cannot create temporary directory: %s\n", strerror(errno));
        return 1;
    }
    char registry_dir[PATH_MAX], package_dir[PATH_MAX], index_path[PATH_MAX];
    if (!join_path(registry_dir, sizeof registry_dir, temp, "registry") ||
        !join_path(package_dir, sizeof package_dir, temp, "package") ||
        !join_path(index_path, sizeof index_path, registry_dir, "index.json")) {
        fprintf(stderr, "cplus: temporary path is too long\n");
        remove_tree(temp);
        return 1;
    }

    char *registry_clone[] = { "git", "clone", "--quiet", "--depth", "1",
                               REGISTRY_URL, registry_dir, NULL };
    if (!run_git(registry_clone)) {
        fprintf(stderr, "cplus: could not fetch the C+ module registry (check git and network)\n");
        remove_tree(temp);
        return 1;
    }
    char *doc = read_file(index_path);
    if (!doc) {
        fprintf(stderr, "cplus: registry has no readable index.json\n");
        remove_tree(temp);
        return 1;
    }

    Value git_url = registry_field(doc, name, "git");
    Value commit = registry_field(doc, name, "commit");
    Value entry = registry_field(doc, name, "entry");
    Value version = registry_field(doc, name, "version");
    free(doc);
    if (git_url.type != VAL_STRING || commit.type != VAL_STRING ||
        entry.type != VAL_STRING || version.type != VAL_STRING) {
        fprintf(stderr, "cplus: module '%s' is not listed in the C+ registry\n", name);
        value_free(git_url); value_free(commit); value_free(entry); value_free(version);
        remove_tree(temp);
        return 1;
    }
    if (!valid_repo(git_url.sval) || !valid_commit(commit.sval) ||
        !valid_entry(entry.sval) || !valid_version(version.sval)) {
        fprintf(stderr, "cplus: registry entry for '%s' is invalid\n", name);
        value_free(git_url); value_free(commit); value_free(entry); value_free(version);
        remove_tree(temp);
        return 1;
    }

    char *module_clone[] = { "git", "clone", "--quiet", "--no-checkout",
                             git_url.sval, package_dir, NULL };
    if (!run_git(module_clone)) {
        fprintf(stderr, "cplus: could not clone repository for module '%s'\n", name);
        value_free(git_url); value_free(commit); value_free(entry); value_free(version);
        remove_tree(temp);
        return 1;
    }
    char *fetch[] = { "git", "-C", package_dir, "fetch", "--quiet", "--depth", "1",
                      "origin", commit.sval, NULL };
    char *checkout[] = { "git", "-C", package_dir, "checkout", "--quiet", "--detach",
                         "FETCH_HEAD", NULL };
    if (!run_git(fetch) || !run_git(checkout)) {
        fprintf(stderr, "cplus: could not check out module '%s' at the registered commit\n", name);
        value_free(git_url); value_free(commit); value_free(entry); value_free(version);
        remove_tree(temp);
        return 1;
    }

    char entry_path[PATH_MAX];
    if (snprintf(entry_path, sizeof entry_path, "%s/%s", package_dir, entry.sval) >= (int)sizeof entry_path) {
        fprintf(stderr, "cplus: module entry path is too long\n");
        value_free(git_url); value_free(commit); value_free(entry); value_free(version);
        remove_tree(temp);
        return 1;
    }
    if (!regular_entry_without_symlinks(package_dir, entry.sval)) {
        fprintf(stderr, "cplus: module entry '%s' is not a regular file\n", entry.sval);
        value_free(git_url); value_free(commit); value_free(entry); value_free(version);
        remove_tree(temp);
        return 1;
    }
    if (!mkdir_p(module_dir)) {
        fprintf(stderr, "cplus: cannot create module directory '%s': %s\n", module_dir, strerror(errno));
        value_free(git_url); value_free(commit); value_free(entry); value_free(version);
        remove_tree(temp);
        return 1;
    }
    int ok = copy_to_install(entry_path, module_dir, name);
    if (ok)
        printf("Installed %s@%s to %s\n", name, version.sval, installed);
    else
        fprintf(stderr, "cplus: failed to install module '%s'\n", name);

    value_free(git_url); value_free(commit); value_free(entry); value_free(version);
    remove_tree(temp);
    return ok ? 0 : 1;
}
