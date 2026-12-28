#define _XOPEN_SOURCE 700
#include "package.h"
#include "json.h"
#include "env.h"
#include "sysutil.h"
#include "version.h"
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
#include <stdint.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define REGISTRY_URL "https://github.com/RydzzKen/cplus-registry.git"
#define MODULE_NAME_MAX 255
#define MODULE_VERSION_MAX 127
#define MODULE_DESCRIPTION_MAX 511
#define MODULE_AUTHOR_MAX 127
#define MODULE_AUTHOR_EMAIL_MAX 255
#define MODULE_LICENSE_MAX 63
#define MODULE_MANIFEST ".cplus-manifest"
#define MODULE_MANIFEST_LINE_MAX 16384

typedef struct {
    char path[PATH_MAX];   /* relatif terhadap folder modules/ */
    char checksum[17];
} ModuleFile;

typedef struct {
    char name[MODULE_NAME_MAX + 1];
    char constraint[MODULE_VERSION_MAX + 1];
} ModuleDep;

typedef struct {
    char name[MODULE_NAME_MAX + 1];
    char version[MODULE_VERSION_MAX + 1];
    char commit[41];
    char checksum[17];
    char git[PATH_MAX];
    char entry[PATH_MAX];
    int app;
    char description[MODULE_DESCRIPTION_MAX + 1];
    char author[MODULE_AUTHOR_MAX + 1];
    char author_email[MODULE_AUTHOR_EMAIL_MAX + 1];
    char license[MODULE_LICENSE_MAX + 1];
    char requires_cplus[MODULE_VERSION_MAX + 1];
    ModuleDep *deps;       /* metadata dependency dari registry */
    int dep_count;
    ModuleFile *files;     /* NULL untuk manifest v1/v2 (satu file) */
    int file_count;
    int package;           /* 1 = direktori modules/<name>/ */
} InstalledModule;

typedef struct {
    InstalledModule *items;
    int count;
    int cap;
} InstalledModules;

typedef struct {
    char git[PATH_MAX];
    char version[MODULE_VERSION_MAX + 1];
    char commit[41];
    char entry[PATH_MAX];
    int app;   /* 1 = registry entry memasang launcher command */
    char description[MODULE_DESCRIPTION_MAX + 1];
    char author[MODULE_AUTHOR_MAX + 1];
    char author_email[MODULE_AUTHOR_EMAIL_MAX + 1];
    char license[MODULE_LICENSE_MAX + 1];
    char requires_cplus[MODULE_VERSION_MAX + 1];
    ModuleDep *deps;
    int dep_count;
    char **files;          /* relatif terhadap folder package (root entry) */
    int file_count;
    int package;           /* 1 = beberapa file / entry __init__.cp */
} RegistryModule;

typedef struct {
    char name[MODULE_NAME_MAX + 1];
    char old_version[MODULE_VERSION_MAX + 1];
    RegistryModule latest;
    char installed_path[PATH_MAX];
    int old_package;
    int local_clean;
} UpdatePlan;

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

/* Path file relatif yang aman untuk manifest/paket: tanpa leading '/',
 * tanpa segmen kosong/'.'/'..', dan hanya karakter aman. */
static int valid_relative_file(const char *s) {
    if (!s || !*s || *s == '/' || strlen(s) >= PATH_MAX) return 0;
    size_t n = strlen(s);
    if (s[n - 1] == '/') return 0;
    const char *part = s;
    for (const unsigned char *p = (const unsigned char *)s;; p++) {
        if (*p && *p != '/') {
            if (!isalnum(*p) && *p != '_' && *p != '-' && *p != '.') return 0;
            continue;
        }
        size_t len = (size_t)((const char *)p - part);
        if (len == 0 || (len == 1 && part[0] == '.') ||
            (len == 2 && part[0] == '.' && part[1] == '.')) return 0;
        if (!*p) break;
        part = (const char *)p + 1;
    }
    return 1;
}

/* Metadata teks (description/author/author_email/license) disimpan di manifest
 * dengan pemisah tab dan baris, jadi tolak karakter kontrol. */
static int valid_text_field(const char *s, size_t len, size_t max) {
    if (!s || len > max) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f) return 0;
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

static int copy_to_stage(const char *source, const char *dest_dir,
                         const char *name, char *stage, size_t stage_cap) {
    if (snprintf(stage, stage_cap, "%s/.%s.cp.tmpXXXXXX", dest_dir, name) >=
        (int)stage_cap)
        return 0;
    FILE *in = fopen(source, "rb");
    if (!in) return 0;
    int fd = mkstemp(stage);
    if (fd < 0) { fclose(in); return 0; }
    FILE *out = fdopen(fd, "wb");
    if (!out) { close(fd); unlink(stage); fclose(in); return 0; }
    fchmod(fd, 0644);
    char buffer[8192];
    size_t n;
    int ok = 1;
    while ((n = fread(buffer, 1, sizeof buffer, in)) > 0)
        if (fwrite(buffer, 1, n, out) != n) { ok = 0; break; }
    if (ferror(in)) ok = 0;
    if (fclose(in) != 0) ok = 0;
    if (fclose(out) != 0) ok = 0;
    if (ok) return 1;
    unlink(stage);
    return 0;
}

static int valid_checksum(const char *s) {
    if (!s || strlen(s) != 16) return 0;
    for (int i = 0; i < 16; i++)
        if (!isxdigit((unsigned char)s[i])) return 0;
    return 1;
}

static void installed_module_clear_files(InstalledModule *m) {
    free(m->files);
    m->files = NULL;
    m->file_count = 0;
    m->package = 0;
}

static void installed_module_clear_requires(InstalledModule *m) {
    free(m->deps);
    m->deps = NULL;
    m->dep_count = 0;
    m->requires_cplus[0] = '\0';
}

static void installed_modules_free(InstalledModules *modules) {
    if (!modules) return;
    for (int i = 0; i < modules->count; i++) {
        installed_module_clear_files(&modules->items[i]);
        installed_module_clear_requires(&modules->items[i]);
    }
    free(modules->items);
    modules->items = NULL;
    modules->count = modules->cap = 0;
}

static void registry_module_free_files(RegistryModule *m) {
    if (!m) return;
    for (int i = 0; i < m->file_count; i++) free(m->files[i]);
    free(m->files);
    m->files = NULL;
    m->file_count = 0;
    m->package = 0;
    free(m->deps);
    m->deps = NULL;
    m->dep_count = 0;
}

static InstalledModule *installed_find(InstalledModules *modules, const char *name) {
    for (int i = 0; i < modules->count; i++)
        if (strcmp(modules->items[i].name, name) == 0) return &modules->items[i];
    return NULL;
}

static int installed_set(InstalledModules *modules, const char *name,
                         const char *version, const char *commit,
                         const char *checksum, const RegistryModule *meta) {
    if (strlen(name) > MODULE_NAME_MAX ||
        strlen(version) > MODULE_VERSION_MAX ||
        !valid_commit(commit) || !valid_checksum(checksum))
        return 0;
    if (meta && (strlen(meta->git) >= PATH_MAX ||
                 strlen(meta->entry) >= PATH_MAX ||
                 strlen(meta->requires_cplus) > MODULE_VERSION_MAX ||
                 meta->dep_count < 0 ||
                 (meta->dep_count > 0 && !meta->deps)))
        return 0;
    ModuleDep *deps = NULL;
    if (meta && meta->dep_count > 0) {
        deps = malloc(sizeof *deps * (size_t)meta->dep_count);
        if (!deps) return 0;
        memcpy(deps, meta->deps, sizeof *deps * (size_t)meta->dep_count);
    }
    InstalledModule *item = installed_find(modules, name);
    int is_new = 0;
    if (!item) {
        if (modules->count == modules->cap) {
            int next = modules->cap ? modules->cap * 2 : 8;
            InstalledModule *grown = realloc(modules->items,
                                               sizeof(*grown) * (size_t)next);
            if (!grown) { free(deps); return 0; }
            modules->items = grown;
            modules->cap = next;
        }
        item = &modules->items[modules->count];
        memset(item, 0, sizeof *item);
        is_new = 1;
    }
    if (snprintf(item->name, sizeof item->name, "%s", name) >= (int)sizeof item->name ||
        snprintf(item->version, sizeof item->version, "%s", version) >= (int)sizeof item->version ||
        snprintf(item->commit, sizeof item->commit, "%s", commit) >= (int)sizeof item->commit ||
        snprintf(item->checksum, sizeof item->checksum, "%s", checksum) >= (int)sizeof item->checksum ||
        snprintf(item->git, sizeof item->git, "%s", meta ? meta->git : "") >= (int)sizeof item->git ||
        snprintf(item->entry, sizeof item->entry, "%s", meta ? meta->entry : "") >= (int)sizeof item->entry ||
        snprintf(item->description, sizeof item->description, "%s",
                 meta ? meta->description : "") >= (int)sizeof item->description ||
        snprintf(item->author, sizeof item->author, "%s",
                 meta ? meta->author : "") >= (int)sizeof item->author ||
        snprintf(item->author_email, sizeof item->author_email, "%s",
                 meta ? meta->author_email : "") >= (int)sizeof item->author_email ||
        snprintf(item->license, sizeof item->license, "%s",
                 meta ? meta->license : "") >= (int)sizeof item->license ||
        snprintf(item->requires_cplus, sizeof item->requires_cplus, "%s",
                 meta ? meta->requires_cplus : "") >= (int)sizeof item->requires_cplus) {
        free(deps);
        if (is_new) memset(item, 0, sizeof *item);
        return 0;
    }
    item->app = meta && meta->app ? 1 : 0;
    installed_module_clear_files(item);
    installed_module_clear_requires(item);
    item->requires_cplus[0] = '\0';
    if (meta && meta->requires_cplus[0])
        snprintf(item->requires_cplus, sizeof item->requires_cplus, "%s",
                 meta->requires_cplus);
    item->deps = deps;
    item->dep_count = meta ? meta->dep_count : 0;
    if (is_new) modules->count++;
    return 1;
}

static int installed_assign_files(InstalledModule *item,
                                  const ModuleFile *files, int count, int package) {
    if (count <= 0) return 1;
    ModuleFile *copy = malloc(sizeof *copy * (size_t)count);
    if (!copy) return 0;
    memcpy(copy, files, sizeof *copy * (size_t)count);
    installed_module_clear_files(item);
    item->files = copy;
    item->file_count = count;
    item->package = package ? 1 : 0;
    return 1;
}

static int installed_dep_lists_match(const ModuleDep *a, int a_count,
                                     const ModuleDep *b, int b_count) {
    if (a_count != b_count) return 0;
    for (int i = 0; i < a_count; i++) {
        int found = 0;
        for (int j = 0; j < b_count; j++) {
            if (strcmp(a[i].name, b[j].name) == 0 &&
                strcmp(a[i].constraint, b[j].constraint) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) return 0;
    }
    return 1;
}

static int installed_metadata_matches(const InstalledModule *m,
                                      const RegistryModule *meta) {
    return strcmp(m->git, meta->git) == 0 &&
           strcmp(m->entry, meta->entry) == 0 &&
           m->app == meta->app &&
           strcmp(m->description, meta->description) == 0 &&
           strcmp(m->author, meta->author) == 0 &&
           strcmp(m->author_email, meta->author_email) == 0 &&
           strcmp(m->license, meta->license) == 0 &&
           strcmp(m->requires_cplus, meta->requires_cplus) == 0 &&
           installed_dep_lists_match(m->deps, m->dep_count,
                                     meta->deps, meta->dep_count);
}

static int installed_copy(const InstalledModules *source, InstalledModules *copy) {
    memset(copy, 0, sizeof *copy);
    if (!source->count) return 1;
    copy->items = malloc(sizeof(*copy->items) * (size_t)source->count);
    if (!copy->items) return 0;
    memcpy(copy->items, source->items, sizeof(*copy->items) * (size_t)source->count);
    copy->count = copy->cap = source->count;
    for (int i = 0; i < copy->count; i++) {
        copy->items[i].files = NULL;
        copy->items[i].deps = NULL;
    }
    for (int i = 0; i < copy->count; i++) {
        InstalledModule *m = &copy->items[i];
        if (source->items[i].files && source->items[i].file_count > 0) {
            int n = source->items[i].file_count;
            m->files = malloc(sizeof *m->files * (size_t)n);
            if (!m->files) {
                copy->count = i;
                installed_modules_free(copy);
                return 0;
            }
            memcpy(m->files, source->items[i].files,
                   sizeof *m->files * (size_t)n);
        }
        if (source->items[i].deps && source->items[i].dep_count > 0) {
            int n = source->items[i].dep_count;
            m->deps = malloc(sizeof *m->deps * (size_t)n);
            if (!m->deps) {
                installed_module_clear_files(m);
                copy->count = i;
                installed_modules_free(copy);
                return 0;
            }
            memcpy(m->deps, source->items[i].deps,
                   sizeof *m->deps * (size_t)n);
        }
    }
    return 1;
}

static int manifest_file_is_module_path(const char *path, const char *name,
                                        int *is_package) {
    char single[PATH_MAX];
    char prefix[MODULE_NAME_MAX + 2];
    if (snprintf(single, sizeof single, "%s.cp", name) >= (int)sizeof single ||
        snprintf(prefix, sizeof prefix, "%s/", name) >= (int)sizeof prefix)
        return 0;
    if (strcmp(path, single) == 0) {
        *is_package = 0;
        return 1;
    }
    size_t plen = strlen(prefix);
    if (strncmp(path, prefix, plen) == 0 && valid_relative_file(path + plen)) {
        *is_package = 1;
        return 1;
    }
    return 0;
}

static int version_constraint_check(const char *constraint, const char *version,
                                    char *reason, size_t reason_cap);

/* Field ke-13 manifest v4: `nama:constraint;nama:constraint`. String
 * kosong berarti modul tanpa dependencies. */
static int parse_manifest_dependencies(char *text, ModuleDep **out,
                                       int *out_count) {
    *out = NULL;
    *out_count = 0;
    if (!text[0]) return 1;
    int cap = 4, count = 0;
    ModuleDep *items = malloc(sizeof *items * (size_t)cap);
    if (!items) return 0;
    char *p = text;
    for (;;) {
        char *semi = strchr(p, ';');
        if (semi) *semi = '\0';
        char *colon = strchr(p, ':');
        if (!colon || colon == p || !colon[1]) {
            free(items);
            return 0;
        }
        *colon = '\0';
        const char *name = p;
        const char *constraint = colon + 1;
        if (!valid_name(name) || strlen(name) > MODULE_NAME_MAX ||
            !valid_text_field(constraint, strlen(constraint),
                              MODULE_VERSION_MAX)) {
            free(items);
            return 0;
        }
        char reason[256];
        if (version_constraint_check(constraint, "0.0.0", reason,
                                     sizeof reason) == 0) {
            free(items);
            return 0;
        }
        for (int i = 0; i < count; i++) {
            if (strcmp(items[i].name, name) == 0) {
                free(items);
                return 0;
            }
        }
        if (count >= cap) {
            cap *= 2;
            ModuleDep *grown = realloc(items, sizeof *grown * (size_t)cap);
            if (!grown) { free(items); return 0; }
            items = grown;
        }
        snprintf(items[count].name, sizeof items[count].name, "%s", name);
        snprintf(items[count].constraint, sizeof items[count].constraint, "%s",
                 constraint);
        count++;
        if (!semi) break;
        p = semi + 1;
        if (!*p) {
            free(items);
            return 0;
        }
    }
    *out = items;
    *out_count = count;
    return 1;
}

/* Field ke-12 manifest v3 (dan ke-14 v4): `path=checksum;path=checksum`.
 * String kosong berarti modul satu file lama (<name>.cp). */
static int parse_manifest_files(char *text, const char *name,
                                ModuleFile **out, int *out_count,
                                int *out_package) {
    *out = NULL;
    *out_count = 0;
    *out_package = 0;
    if (!text[0]) return 1;
    int cap = 4, count = 0, package = -1;
    ModuleFile *items = malloc(sizeof *items * (size_t)cap);
    if (!items) return 0;
    char *save = NULL;
    for (char *tok = strtok_r(text, ";", &save); tok;
         tok = strtok_r(NULL, ";", &save)) {
        char *eq = strchr(tok, '=');
        if (!eq) { free(items); return 0; }
        *eq++ = '\0';
        const char *path = tok, *checksum = eq;
        if (!valid_checksum(checksum) || !valid_relative_file(path)) {
            free(items);
            return 0;
        }
        int is_package = 0;
        if (!manifest_file_is_module_path(path, name, &is_package)) {
            free(items);
            return 0;
        }
        if (package == -1) package = is_package;
        else if (package != is_package) { free(items); return 0; }
        if (!is_package && count > 0) { free(items); return 0; }
        for (int i = 0; i < count; i++)
            if (strcmp(items[i].path, path) == 0) { free(items); return 0; }
        if (count >= cap) {
            cap *= 2;
            ModuleFile *grown = realloc(items, sizeof *grown * (size_t)cap);
            if (!grown) { free(items); return 0; }
            items = grown;
        }
        if (snprintf(items[count].path, sizeof items[count].path, "%s", path) >=
                (int)sizeof items[count].path ||
            snprintf(items[count].checksum, sizeof items[count].checksum, "%s",
                     checksum) >= (int)sizeof items[count].checksum) {
            free(items);
            return 0;
        }
        count++;
    }
    if (count == 0) {
        free(items);
        return 0;
    }
    *out = items;
    *out_count = count;
    *out_package = package > 0;
    return 1;
}

static int installed_load(const char *path, InstalledModules *modules) {
    memset(modules, 0, sizeof *modules);
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno == ENOENT) return 1;
        fprintf(stderr, "cplus: cannot read module manifest '%s': %s\n",
                path, strerror(errno));
        return 0;
    }

    char line[MODULE_MANIFEST_LINE_MAX];
    if (!fgets(line, sizeof line, f)) {
        fprintf(stderr, "cplus: module manifest '%s' is empty or unreadable\n", path);
        fclose(f);
        return 0;
    }
    line[strcspn(line, "\r\n")] = '\0';
    int format = 0;
    if (strcmp(line, "CPLUS-MODULES\t1") == 0) format = 1;
    else if (strcmp(line, "CPLUS-MODULES\t2") == 0) format = 2;
    else if (strcmp(line, "CPLUS-MODULES\t3") == 0) format = 3;
    else if (strcmp(line, "CPLUS-MODULES\t4") == 0) format = 4;
    if (!format) {
        fprintf(stderr, "cplus: module manifest '%s' has an unsupported format\n", path);
        fclose(f);
        return 0;
    }

    while (fgets(line, sizeof line, f)) {
        size_t line_len = strlen(line);
        if (line_len == sizeof line - 1 && line[line_len - 1] != '\n') {
            fprintf(stderr, "cplus: module manifest '%s' contains an oversized entry\n", path);
            fclose(f);
            installed_modules_free(modules);
            return 0;
        }
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) continue;

        if (format == 1) {
            char *name = line;
            char *version = strchr(name, '\t');
            if (!version) goto invalid_entry;
            *version++ = '\0';
            char *commit = strchr(version, '\t');
            if (!commit) goto invalid_entry;
            *commit++ = '\0';
            char *checksum = strchr(commit, '\t');
            if (!checksum) goto invalid_entry;
            *checksum++ = '\0';
            if (strchr(checksum, '\t') || !valid_name(name) ||
                strlen(name) > MODULE_NAME_MAX ||
                !valid_version(version) || strlen(version) > MODULE_VERSION_MAX ||
                !valid_commit(commit) || !valid_checksum(checksum) ||
                installed_find(modules, name) ||
                !installed_set(modules, name, version, commit, checksum, NULL))
                goto invalid_entry;
            continue;
        }

        char *fields[16];
        int nf = 0;
        char *p = line;
        for (;;) {
            if (nf >= 16) break;
            fields[nf++] = p;
            char *tab = strchr(p, '\t');
            if (!tab) break;
            *tab = '\0';
            p = tab + 1;
        }
        if (nf != (format == 4 ? 14 : format == 3 ? 12 : 11)) goto invalid_entry;
        RegistryModule meta;
        memset(&meta, 0, sizeof meta);
        if (!valid_name(fields[0]) || strlen(fields[0]) > MODULE_NAME_MAX ||
            !valid_version(fields[1]) || strlen(fields[1]) > MODULE_VERSION_MAX ||
            !valid_commit(fields[2]) || !valid_checksum(fields[3]) ||
            (fields[4][0] && (!valid_repo(fields[4]) ||
                              strlen(fields[4]) >= sizeof meta.git)) ||
            (fields[5][0] && (!valid_entry(fields[5]) ||
                              strlen(fields[5]) >= sizeof meta.entry)) ||
            (strcmp(fields[6], "0") != 0 && strcmp(fields[6], "1") != 0) ||
            !valid_text_field(fields[7], strlen(fields[7]), MODULE_DESCRIPTION_MAX) ||
            !valid_text_field(fields[8], strlen(fields[8]), MODULE_AUTHOR_MAX) ||
            !valid_text_field(fields[9], strlen(fields[9]), MODULE_AUTHOR_EMAIL_MAX) ||
            !valid_text_field(fields[10], strlen(fields[10]), MODULE_LICENSE_MAX) ||
            installed_find(modules, fields[0]))
            goto invalid_entry;
        ModuleFile *files = NULL;
        int file_count = 0, package = 0;
        ModuleDep *deps = NULL;
        int dep_count = 0;
        if (format == 4) {
            if (!valid_text_field(fields[11], strlen(fields[11]),
                                  MODULE_VERSION_MAX)) {
                free(files);
                free(deps);
                goto invalid_entry;
            }
            if (fields[11][0]) {
                char reason[256];
                if (version_constraint_check(fields[11], "0.0.0", reason,
                                             sizeof reason) == 0) {
                    free(files);
                    free(deps);
                    goto invalid_entry;
                }
                snprintf(meta.requires_cplus, sizeof meta.requires_cplus, "%s",
                         fields[11]);
            }
            if (!parse_manifest_dependencies(fields[12], &deps, &dep_count)) {
                free(files);
                free(deps);
                goto invalid_entry;
            }
            meta.deps = deps;
            meta.dep_count = dep_count;
            if (!parse_manifest_files(fields[13], fields[0], &files,
                                      &file_count, &package)) {
                free(deps);
                goto invalid_entry;
            }
        } else if (format == 3 &&
                   !parse_manifest_files(fields[11], fields[0], &files,
                                         &file_count, &package)) {
            goto invalid_entry;
        }
        snprintf(meta.git, sizeof meta.git, "%s", fields[4]);
        snprintf(meta.entry, sizeof meta.entry, "%s", fields[5]);
        meta.app = fields[6][0] == '1';
        snprintf(meta.description, sizeof meta.description, "%s", fields[7]);
        snprintf(meta.author, sizeof meta.author, "%s", fields[8]);
        snprintf(meta.author_email, sizeof meta.author_email, "%s", fields[9]);
        snprintf(meta.license, sizeof meta.license, "%s", fields[10]);
        if (!installed_set(modules, fields[0], fields[1], fields[2], fields[3], &meta)) {
            free(files);
            free(deps);
            goto invalid_entry;
        }
        free(deps);
        InstalledModule *item = installed_find(modules, fields[0]);
        if (file_count > 0 &&
            (!item || !installed_assign_files(item, files, file_count, package))) {
            free(files);
            goto invalid_entry;
        }
        free(files);
        continue;

invalid_entry:
        fprintf(stderr, "cplus: module manifest '%s' contains an invalid entry\n", path);
        fclose(f);
        installed_modules_free(modules);
        return 0;
    }
    if (ferror(f)) {
        fprintf(stderr, "cplus: cannot read module manifest '%s'\n", path);
        fclose(f);
        installed_modules_free(modules);
        return 0;
    }
    fclose(f);
    return 1;
}

static int installed_stage(const char *path, const InstalledModules *modules,
                           char *stage, size_t stage_cap) {
    if (snprintf(stage, stage_cap, "%s.tmpXXXXXX", path) >= (int)stage_cap) return 0;
    int fd = mkstemp(stage);
    if (fd < 0) return 0;
    (void)fchmod(fd, 0600);
    FILE *f = fdopen(fd, "wb");
    if (!f) { close(fd); unlink(stage); return 0; }
    int has_files = 0, has_requires = 0;
    for (int i = 0; i < modules->count; i++) {
        if (modules->items[i].files && modules->items[i].file_count > 0)
            has_files = 1;
        if (modules->items[i].requires_cplus[0] ||
            modules->items[i].dep_count > 0)
            has_requires = 1;
    }
    const char *header = has_requires ? "CPLUS-MODULES\t4\n" :
                         has_files ? "CPLUS-MODULES\t3\n" :
                                      "CPLUS-MODULES\t2\n";
    int ok = fputs(header, f) >= 0;
    for (int i = 0; ok && i < modules->count; i++) {
        const InstalledModule *m = &modules->items[i];
        if (fprintf(f, "%s\t%s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\t%s\t%s",
                    m->name, m->version, m->commit, m->checksum,
                    m->git, m->entry, m->app ? 1 : 0,
                    m->description, m->author, m->author_email, m->license) < 0)
            ok = 0;
        if (ok && has_requires) {
            if (fprintf(f, "\t%s\t%s", m->requires_cplus, "") < 0)
                ok = 0;
            for (int j = 0; ok && m->deps && j < m->dep_count; j++) {
                if (fprintf(f, "%s%s:%s", j ? ";" : "",
                            m->deps[j].name, m->deps[j].constraint) < 0)
                    ok = 0;
            }
        }
        if (ok && (has_requires || has_files)) {
            if (fputc('\t', f) == EOF) ok = 0;
            for (int j = 0; ok && m->files && j < m->file_count; j++) {
                if (fprintf(f, "%s%s=%s", j ? ";" : "",
                            m->files[j].path, m->files[j].checksum) < 0)
                    ok = 0;
            }
        }
        if (ok && fputc('\n', f) == EOF) ok = 0;
    }
    if (ok && fflush(f) != 0) ok = 0;
    if (ok && fsync(fileno(f)) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (ok) return 1;
    unlink(stage);
    return 0;
}

static int checksum_file(const char *path, char out[17]) {
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint64_t hash = UINT64_C(14695981039346656037);
    unsigned char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        for (size_t i = 0; i < n; i++) {
            hash ^= buf[i];
            hash *= UINT64_C(1099511628211);
        }
    }
    int ok = !ferror(f);
    if (fclose(f) != 0) ok = 0;
    if (!ok) return 0;
    snprintf(out, 17, "%016llx", (unsigned long long)hash);
    return 1;
}

static void hash_bytes(uint64_t *hash, const void *data, size_t n) {
    const unsigned char *p = data;
    for (size_t i = 0; i < n; i++) {
        *hash ^= p[i];
        *hash *= UINT64_C(1099511628211);
    }
}

/* Checksum gabungan untuk paket multi-file: urutan file di manifest tetap. */
static void files_aggregate(const ModuleFile *files, int count, char out[17]) {
    uint64_t hash = UINT64_C(14695981039346656037);
    for (int i = 0; i < count; i++) {
        hash_bytes(&hash, files[i].path, strlen(files[i].path));
        hash_bytes(&hash, "=", 1);
        hash_bytes(&hash, files[i].checksum, strlen(files[i].checksum));
        hash_bytes(&hash, "\n", 1);
    }
    snprintf(out, 17, "%016llx", (unsigned long long)hash);
}

static int module_file_join(const char *module_dir, const char *rel,
                            char *out, size_t cap) {
    int n = snprintf(out, cap, "%s/%s", module_dir, rel);
    return n > 0 && n < (int)cap;
}

/* Verifikasi file-file modul terhadap manifest. actual berisi checksum
 * gabungan (paket) atau checksum file (single-file). */
static int installed_module_actual(const char *module_dir,
                                   const InstalledModule *m,
                                   char actual[17]) {
    if (!m->package) {
        const char *rel = (m->files && m->file_count == 1) ?
            m->files[0].path : NULL;
        char fallback[PATH_MAX], path[PATH_MAX];
        if (!rel) {
            if (snprintf(fallback, sizeof fallback, "%s.cp", m->name) >=
                (int)sizeof fallback)
                return 0;
            rel = fallback;
        }
        if (!module_file_join(module_dir, rel, path, sizeof path))
            return 0;
        return checksum_file(path, actual);
    }
    if (!m->files || m->file_count <= 0) return 0;
    ModuleFile *now = calloc((size_t)m->file_count, sizeof *now);
    if (!now) return 0;
    int ok = 1;
    for (int i = 0; i < m->file_count; i++) {
        snprintf(now[i].path, sizeof now[i].path, "%s", m->files[i].path);
        char path[PATH_MAX];
        if (!module_file_join(module_dir, m->files[i].path, path, sizeof path) ||
            !checksum_file(path, now[i].checksum)) {
            ok = 0;
            break;
        }
    }
    if (ok) files_aggregate(now, m->file_count, actual);
    free(now);
    return ok;
}

static int installed_module_clean(const char *module_dir,
                                  const InstalledModule *m) {
    char actual[17];
    return installed_module_actual(module_dir, m, actual) &&
           strcmp(actual, m->checksum) == 0;
}

static int installed_root_path(const char *module_dir, const char *name,
                               int is_package, char *out, size_t cap) {
    if (is_package)
        return snprintf(out, cap, "%s/%s", module_dir, name) < (int)cap;
    return snprintf(out, cap, "%s/%s.cp", module_dir, name) < (int)cap;
}

/* return 1 kalau ada file <name>.cp atau paket <name>/__init__.cp;
 * *is_package diisi sesuai bentuk yang ditemukan. */
static int installed_root_present(const char *module_dir, const char *name,
                                  int *is_package) {
    char path[PATH_MAX];
    struct stat st;
    if (installed_root_path(module_dir, name, 0, path, sizeof path) &&
        lstat(path, &st) == 0) {
        *is_package = 0;
        return 1;
    }
    if (installed_root_path(module_dir, name, 1, path, sizeof path) &&
        lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        char init[PATH_MAX];
        if (snprintf(init, sizeof init, "%s/__init__.cp", path) < (int)sizeof init &&
            lstat(init, &st) == 0 && S_ISREG(st.st_mode)) {
            *is_package = 1;
            return 1;
        }
    }
    return 0;
}

static int make_backup_path(const char *module_dir, const char *name,
                            char *backup, size_t backup_cap) {
    if (snprintf(backup, backup_cap, "%s/.%s.cp.backupXXXXXX",
                 module_dir, name) >= (int)backup_cap)
        return 0;
    int fd = mkstemp(backup);
    if (fd < 0) return 0;
    close(fd);
    return unlink(backup) == 0;
}

/* ---- launcher untuk paket "app" -------------------------------------- */

#define APP_LAUNCHER_MARKER "# cplus-app-launcher: "

/* Direktori command pengguna. CPLUS_BIN_DIR dipakai untuk testing/prefix
 * khusus; default-nya ~/.local/bin seperti `make install PREFIX=~/.local`. */
static int app_bin_dir(char *out, size_t cap) {
    const char *override = getenv("CPLUS_BIN_DIR");
    if (override && *override)
        return snprintf(out, cap, "%s", override) < (int)cap;
    /* Termux tidak memasukkan ~/.local/bin ke PATH; command dipasang di
     * $PREFIX/bin bersama binary cplus. */
    const char *prefix = getenv("PREFIX");
    if (((prefix && strstr(prefix, "com.termux")) || getenv("TERMUX_VERSION")) &&
        prefix && *prefix)
        return snprintf(out, cap, "%s/bin", prefix) < (int)cap;
    const char *home = getenv("HOME");
    if (!home || !*home) return 0;
    return snprintf(out, cap, "%s/.local/bin", home) < (int)cap;
}

static int launcher_path(const char *name, char *out, size_t cap) {
    char dir[PATH_MAX];
    if (!app_bin_dir(dir, sizeof dir)) return 0;
    return snprintf(out, cap, "%s/%s", dir, name) < (int)cap;
}

static int launcher_content(const char *name, char *out, size_t cap) {
    int n = snprintf(out, cap,
                     "#!/usr/bin/env cplus\n"
                     APP_LAUNCHER_MARKER "%s\n"
                     "import \"%s\"\n",
                     name, name);
    return n > 0 && n < (int)cap;
}

/* 0 = belum ada, 1 = launcher milik cplus, 2 = file asing/tidak aman. */
static int launcher_state(const char *path, const char *name) {
    struct stat st;
    if (lstat(path, &st) != 0)
        return errno == ENOENT ? 0 : 2;
    if (!S_ISREG(st.st_mode)) return 2;
    char expected[2 * MODULE_NAME_MAX + 128];
    if (!launcher_content(name, expected, sizeof expected)) return 2;
    size_t want = strlen(expected);
    FILE *f = fopen(path, "rb");
    if (!f) return 2;
    char *buf = malloc(want + 1);
    if (!buf) { fclose(f); return 2; }
    size_t got = fread(buf, 1, want, f);
    int extra = fgetc(f);
    int ok = !ferror(f) && got == want && extra == EOF &&
             memcmp(buf, expected, want) == 0;
    free(buf);
    fclose(f);
    return ok ? 1 : 2;
}

static int launcher_write(const char *path, const char *name) {
    char content[2 * MODULE_NAME_MAX + 128];
    if (!launcher_content(name, content, sizeof content)) return 0;
    char dir[PATH_MAX];
    if (snprintf(dir, sizeof dir, "%s", path) >= (int)sizeof dir) return 0;
    char *slash = strrchr(dir, '/');
    if (!slash) return 0;
    if (slash == dir) slash[1] = '\0';
    else *slash = '\0';
    if (!sys_mkdir_p(dir)) {
        fprintf(stderr, "cplus: cannot create launcher directory '%s': %s\n",
                dir, strerror(errno));
        return 0;
    }
    char tmp[PATH_MAX];
    if (snprintf(tmp, sizeof tmp, "%s/.%s.tmpXXXXXX", dir, name) >=
        (int)sizeof tmp) {
        fprintf(stderr, "cplus: launcher path is too long\n");
        return 0;
    }
    int fd = mkstemp(tmp);
    if (fd < 0) {
        fprintf(stderr, "cplus: cannot create launcher: %s\n", strerror(errno));
        return 0;
    }
    int ok = fchmod(fd, 0755) == 0;
    if (!ok)
        fprintf(stderr, "cplus: cannot set launcher mode: %s\n", strerror(errno));
    size_t len = strlen(content), done = 0;
    while (ok && done < len) {
        ssize_t n = write(fd, content + done, len - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (n == 0) errno = EIO;
            fprintf(stderr, "cplus: cannot write launcher: %s\n", strerror(errno));
            ok = 0;
        } else {
            done += (size_t)n;
        }
    }
    if (ok && fsync(fd) != 0) {
        fprintf(stderr, "cplus: cannot sync launcher: %s\n", strerror(errno));
        ok = 0;
    }
    if (close(fd) != 0 && ok) {
        fprintf(stderr, "cplus: cannot close launcher: %s\n", strerror(errno));
        ok = 0;
    }
    if (ok && rename(tmp, path) != 0) {
        fprintf(stderr, "cplus: cannot install launcher '%s': %s\n",
                path, strerror(errno));
        ok = 0;
    }
    if (!ok) unlink(tmp);
    return ok;
}

static void launcher_remove_if_ours(const char *path, const char *name) {
    if (launcher_state(path, name) != 1) return;
    if (unlink(path) != 0)
        fprintf(stderr, "cplus: cannot remove launcher '%s': %s\n",
                path, strerror(errno));
}

static int path_lists_dir(const char *dir) {
    const char *path = getenv("PATH");
    if (!path || !*path) return 0;
    size_t want = strlen(dir);
    const char *part = path;
    while (*part) {
        const char *colon = strchr(part, ':');
        size_t len = colon ? (size_t)(colon - part) : strlen(part);
        if (len == want && strncmp(part, dir, len) == 0) return 1;
        if (!colon) break;
        part = colon + 1;
    }
    return 0;
}

/* Preflight: command tidak boleh menimpa file yang bukan launcher cplus. */
static int launcher_preflight(const char *name, char *path, size_t cap) {
    if (!launcher_path(name, path, cap)) {
        fprintf(stderr, "cplus: cannot choose a launcher directory for '%s'\n", name);
        return 0;
    }
    int state = launcher_state(path, name);
    if (state == 2) {
        fprintf(stderr,
                "cplus: '%s' already exists and was not created by cplus; "
                "remove or rename it, then retry\n", path);
        return 0;
    }
    return 1;
}

static int registry_optional_text(const char *doc, const char *name,
                                  const char *field, char *dest, size_t cap,
                                  size_t max) {
    Value v = registry_field(doc, name, field);
    dest[0] = '\0';
    int ok = 1;
    if (v.type == VAL_NIL) {
        ok = 1;
    } else if (v.type == VAL_STRING && v.sval && v.slen >= 0 &&
               (size_t)v.slen <= max && (size_t)v.slen < cap &&
               strlen(v.sval) == (size_t)v.slen &&
               valid_text_field(v.sval, (size_t)v.slen, max)) {
        memcpy(dest, v.sval, (size_t)v.slen);
        dest[v.slen] = '\0';
    } else {
        ok = 0;
    }
    value_free(v);
    return ok;
}

static char *dup_range(const char *s, size_t len);

static const char *path_base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* Muat field opsional `files` registry: array path relatif terhadap folder
 * paket (folder entry). Tanpa field ini, paket dianggap satu file (basename
 * entry). Entry multi-file wajib bernama __init__.cp. */
static int registry_module_files(const char *doc, const char *name,
                                 RegistryModule *module) {
    const char *entry_base = path_base_name(module->entry);
    Value raw = registry_field(doc, name, "files");
    if (raw.type == VAL_NIL) {
        value_free(raw);
        char *one = dup_range(entry_base, strlen(entry_base));
        if (!one) return 0;
        module->files = malloc(sizeof *module->files);
        if (!module->files) { free(one); return 0; }
        module->files[0] = one;
        module->file_count = 1;
        module->package = strcmp(entry_base, "__init__.cp") == 0;
        return 1;
    }
    if (raw.type != VAL_STRING || !raw.sval || raw.slen <= 0) {
        value_free(raw);
        fprintf(stderr, "cplus: registry entry for '%s' has an invalid 'files' field\n", name);
        return 0;
    }
    Value arg = value_string(raw.sval, raw.slen);
    Value arr = json_call(0, "parse", 5, &arg, 1);
    value_free(arg);
    value_free(raw);
    if (arr.type != VAL_ARRAY) {
        fprintf(stderr, "cplus: registry entry for '%s' field 'files' must be an array\n", name);
        value_free(arr);
        return 0;
    }
    int count = value_collection_length(arr);
    if (count <= 0) {
        fprintf(stderr, "cplus: registry entry for '%s' field 'files' must not be empty\n", name);
        value_free(arr);
        return 0;
    }
    int entry_found = 0;
    char **files = calloc((size_t)count, sizeof *files);
    if (!files) { value_free(arr); return 0; }
    for (int i = 0; i < count; i++) {
        Value *v = value_collection_at(arr, i);
        if (!v || v->type != VAL_STRING || !v->sval || v->slen <= 0 ||
            strlen(v->sval) != (size_t)v->slen ||
            !valid_relative_file(v->sval)) {
            fprintf(stderr, "cplus: registry entry for '%s' has an invalid file path in 'files'\n",
                    name);
            for (int j = 0; j < i; j++) free(files[j]);
            free(files);
            value_free(arr);
            return 0;
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(files[j], v->sval) == 0) {
                fprintf(stderr, "cplus: registry entry for '%s' lists file '%s' twice\n",
                        name, v->sval);
                for (int k = 0; k < i; k++) free(files[k]);
                free(files);
                value_free(arr);
                return 0;
            }
        }
        files[i] = dup_range(v->sval, (size_t)v->slen);
        if (!files[i]) {
            for (int j = 0; j < i; j++) free(files[j]);
            free(files);
            value_free(arr);
            return 0;
        }
        if (strcmp(files[i], entry_base) == 0) entry_found = 1;
    }
    value_free(arr);
    if (!entry_found) {
        fprintf(stderr, "cplus: registry entry for '%s' field 'files' must include the entry '%s'\n",
                name, entry_base);
        for (int i = 0; i < count; i++) free(files[i]);
        free(files);
        return 0;
    }
    if (count > 1 && strcmp(entry_base, "__init__.cp") != 0) {
        fprintf(stderr,
                "cplus: multi-file registry entry for '%s' must use an '__init__.cp' entry "
                "(found '%s')\n", name, entry_base);
        for (int i = 0; i < count; i++) free(files[i]);
        free(files);
        return 0;
    }
    module->files = files;
    module->file_count = count;
    module->package = count > 1 || strcmp(entry_base, "__init__.cp") == 0;
    return 1;
}

typedef enum {
    VCMP_EQ = 0,
    VCMP_GT,
    VCMP_GE,
    VCMP_LT,
    VCMP_LE
} VersionCmpOp;

static int version_token_valid(const char *s, size_t len) {
    if (!s || len == 0 || len > MODULE_VERSION_MAX) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '.' && c != '-' && c != '+') return 0;
    }
    return 1;
}

static int version_constraint_eval(const char *version, VersionCmpOp op,
                                   const char *want) {
    int cmp = cp_version_cmp(version, want);
    switch (op) {
        case VCMP_EQ: return cmp == 0;
        case VCMP_GT: return cmp > 0;
        case VCMP_GE: return cmp >= 0;
        case VCMP_LT: return cmp < 0;
        case VCMP_LE: return cmp <= 0;
    }
    return 0;
}

static const char *version_cmp_op_name(VersionCmpOp op) {
    switch (op) {
        case VCMP_EQ: return "=";
        case VCMP_GT: return ">";
        case VCMP_GE: return ">=";
        case VCMP_LT: return "<";
        case VCMP_LE: return "<=";
    }
    return "?";
}

/* Validasi/satisfy constraint versi: satu atau lebih comparator dipisah
 * spasi/koma, digabung AND. Contoh: ">=2.0.0", ">=1.2.0 <2.0.0". */
static int version_constraint_check(const char *constraint, const char *version,
                                    char *reason, size_t reason_cap) {
    if (reason && reason_cap) reason[0] = '\0';
    if (!constraint || !*constraint) return 1;
    const char *p = constraint;
    int saw = 0;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        VersionCmpOp op;
        if (p[0] == '>' && p[1] == '=') { op = VCMP_GE; p += 2; }
        else if (p[0] == '<' && p[1] == '=') { op = VCMP_LE; p += 2; }
        else if (p[0] == '>') { op = VCMP_GT; p += 1; }
        else if (p[0] == '<') { op = VCMP_LT; p += 1; }
        else if (p[0] == '=') { op = VCMP_EQ; p += 1; }
        else {
            if (reason) snprintf(reason, reason_cap,
                "invalid version constraint '%s'", constraint);
            return 0;
        }
        while (*p == ' ' || *p == '\t') p++;
        const char *vstart = p;
        while (*p && *p != ' ' && *p != '\t' && *p != ',') p++;
        size_t vlen = (size_t)(p - vstart);
        if (!version_token_valid(vstart, vlen)) {
            if (reason) snprintf(reason, reason_cap,
                "invalid version constraint '%s'", constraint);
            return 0;
        }
        char want[MODULE_VERSION_MAX + 1];
        memcpy(want, vstart, vlen);
        want[vlen] = '\0';
        saw = 1;
        if (!version_constraint_eval(version, op, want)) {
            if (reason) snprintf(reason, reason_cap,
                "version %s does not satisfy %s%s", version,
                version_cmp_op_name(op), want);
            return -1;
        }
    }
    if (!saw) {
        if (reason) snprintf(reason, reason_cap,
            "invalid version constraint '%s'", constraint);
        return 0;
    }
    return 1;
}

static int registry_module_check_cplus(const char *name,
                                       const RegistryModule *module) {
#ifdef CPLUS_VERSION
    const char *current = CPLUS_VERSION;
#else
    const char *current = "0.0.0";
#endif
    if (module->requires_cplus[0]) {
        char reason[256];
        int ok = version_constraint_check(module->requires_cplus, current, reason, sizeof reason);
        if (ok != 1) {
            fprintf(stderr,
                "cplus: module '%s@%s' requires C+ %s (current %s)\n",
                name, module->version, module->requires_cplus, current);
            return 0;
        }
    }
    return 1;
}

static int registry_module_check_requires(const char *name, const RegistryModule *module,
                                          InstalledModules *installed_modules) {
    if (!registry_module_check_cplus(name, module)) return 0;
    for (int i = 0; i < module->dep_count; i++) {
        const ModuleDep *dep = &module->deps[i];
        InstalledModule *inst = installed_find(installed_modules, dep->name);
        if (!inst) {
            fprintf(stderr,
                "cplus: module '%s@%s' requires dependency '%s' %s, but it is not installed\n"
                "  Run 'cplus install %s' to install it.\n",
                name, module->version, dep->name, dep->constraint, dep->name);
            return 0;
        }
        char reason[256];
        int ok = version_constraint_check(dep->constraint, inst->version, reason, sizeof reason);
        if (ok != 1) {
            fprintf(stderr,
                "cplus: module '%s@%s' requires dependency '%s' %s, but installed version is %s\n"
                "  Run 'cplus update %s' to update it.\n",
                name, module->version, dep->name, dep->constraint, inst->version,
                dep->name);
            return 0;
        }
    }
    return 1;
}

static int registry_parse_dependencies(const char *doc, const char *name,
                                       RegistryModule *module) {
    module->deps = NULL;
    module->dep_count = 0;
    Value raw = registry_field(doc, name, "dependencies");
    if (raw.type == VAL_NIL) {
        value_free(raw);
        return 1;
    }
    if (raw.type != VAL_STRING || !raw.sval || raw.slen <= 0) {
        value_free(raw);
        fprintf(stderr, "cplus: registry entry for '%s' has an invalid 'dependencies' field\n", name);
        return 0;
    }
    Value arg = value_string(raw.sval, raw.slen);
    Value obj = json_call(0, "parse", 5, &arg, 1);
    value_free(arg);
    value_free(raw);
    if (obj.type != VAL_DICT) {
        value_free(obj);
        fprintf(stderr, "cplus: registry entry for '%s' has an invalid 'dependencies' field\n", name);
        return 0;
    }
    int n = value_collection_length(obj);
    if (n < 0) n = 0;
    if (n > 0) {
        module->deps = calloc((size_t)n, sizeof *module->deps);
        if (!module->deps) { value_free(obj); return 0; }
    }
    int kept = 0;
    for (int i = 0; i < n; i++) {
        const char *key = value_collection_key(obj, i);
        int klen = value_collection_key_length(obj, i);
        Value *v = value_collection_at(obj, i);
        if (!key || klen <= 0 || klen > MODULE_NAME_MAX || !v || v->type != VAL_STRING ||
            !v->sval || v->slen <= 0 || v->slen > MODULE_VERSION_MAX ||
            !valid_text_field(v->sval, (size_t)v->slen, MODULE_VERSION_MAX)) {
            fprintf(stderr, "cplus: registry entry for '%s' has an invalid dependency entry\n", name);
            free(module->deps); module->deps = NULL; module->dep_count = 0;
            value_free(obj);
            return 0;
        }
        char depname[MODULE_NAME_MAX + 1];
        memcpy(depname, key, (size_t)klen);
        depname[klen] = '\0';
        if (!valid_name(depname)) {
            fprintf(stderr, "cplus: registry entry for '%s' has an invalid dependency name '%s'\n", name, depname);
            free(module->deps); module->deps = NULL; module->dep_count = 0;
            value_free(obj);
            return 0;
        }
        /* duplicate check */
        for (int j = 0; j < kept; j++) {
            if (strcmp(module->deps[j].name, depname) == 0) {
                fprintf(stderr, "cplus: registry entry for '%s' declares dependency '%s' more than once\n", name, depname);
                free(module->deps); module->deps = NULL; module->dep_count = 0;
                value_free(obj);
                return 0;
            }
        }
        char constraint[MODULE_VERSION_MAX + 1];
        memcpy(constraint, v->sval, (size_t)v->slen);
        constraint[v->slen] = '\0';
        char reason[256];
        int ok = version_constraint_check(constraint, "0.0.0", reason, sizeof reason);
        if (ok == 0) { /* syntax invalid */
            fprintf(stderr, "cplus: registry entry for '%s' has an invalid version constraint '%s' for dependency '%s'\n",
                    name, constraint, depname);
            free(module->deps); module->deps = NULL; module->dep_count = 0;
            value_free(obj);
            return 0;
        }
        snprintf(module->deps[kept].name, sizeof module->deps[kept].name, "%s", depname);
        snprintf(module->deps[kept].constraint, sizeof module->deps[kept].constraint, "%s", constraint);
        kept++;
    }
    module->dep_count = kept;
    value_free(obj);
    return 1;
}

static int registry_parse_requires_cplus(const char *doc, const char *name,
                                         RegistryModule *module) {
    module->requires_cplus[0] = '\0';
    Value raw = registry_field(doc, name, "requires_cplus");
    if (raw.type == VAL_NIL) {
        value_free(raw);
        return 1;
    }
    if (raw.type != VAL_STRING || !raw.sval || raw.slen <= 0 ||
        raw.slen > MODULE_VERSION_MAX ||
        !valid_text_field(raw.sval, (size_t)raw.slen, MODULE_VERSION_MAX)) {
        value_free(raw);
        fprintf(stderr, "cplus: registry entry for '%s' has an invalid 'requires_cplus' field\n", name);
        return 0;
    }
    memcpy(module->requires_cplus, raw.sval, (size_t)raw.slen);
    module->requires_cplus[raw.slen] = '\0';
    value_free(raw);
    char reason[256];
    int ok = version_constraint_check(module->requires_cplus, "0.0.0", reason, sizeof reason);
    if (ok == 0) {
        fprintf(stderr, "cplus: registry entry for '%s' has an invalid 'requires_cplus' constraint '%s'\n",
                name, module->requires_cplus);
        module->requires_cplus[0] = '\0';
        return 0;
    }
    return 1;
}

static int registry_module_lookup(const char *doc, const char *name,
                                  RegistryModule *module) {
    Value git = registry_field(doc, name, "git");
    Value commit = registry_field(doc, name, "commit");
    Value entry = registry_field(doc, name, "entry");
    Value version = registry_field(doc, name, "version");
    Value app = registry_field(doc, name, "app");
    int valid = git.type == VAL_STRING && commit.type == VAL_STRING &&
                entry.type == VAL_STRING && version.type == VAL_STRING &&
                (app.type == VAL_NIL || app.type == VAL_BOOL) &&
                git.slen < (int)sizeof module->git &&
                entry.slen < (int)sizeof module->entry &&
                version.slen <= MODULE_VERSION_MAX &&
                strlen(git.sval ? git.sval : "") == (size_t)git.slen &&
                strlen(commit.sval ? commit.sval : "") == (size_t)commit.slen &&
                strlen(entry.sval ? entry.sval : "") == (size_t)entry.slen &&
                strlen(version.sval ? version.sval : "") == (size_t)version.slen &&
                valid_repo(git.sval) && valid_commit(commit.sval) &&
                valid_entry(entry.sval) && valid_version(version.sval);
    memset(module, 0, sizeof *module);
    if (valid) {
        memcpy(module->git, git.sval, (size_t)git.slen);
        module->git[git.slen] = '\0';
        memcpy(module->commit, commit.sval, (size_t)commit.slen);
        module->commit[commit.slen] = '\0';
        memcpy(module->entry, entry.sval, (size_t)entry.slen);
        module->entry[entry.slen] = '\0';
        memcpy(module->version, version.sval, (size_t)version.slen);
        module->version[version.slen] = '\0';
        module->app = app.type == VAL_BOOL && app.ival != 0;
        valid = registry_optional_text(doc, name, "description",
                                       module->description,
                                       sizeof module->description,
                                       MODULE_DESCRIPTION_MAX) &&
                registry_optional_text(doc, name, "author",
                                       module->author,
                                       sizeof module->author,
                                       MODULE_AUTHOR_MAX) &&
                registry_optional_text(doc, name, "author_email",
                                       module->author_email,
                                       sizeof module->author_email,
                                       MODULE_AUTHOR_EMAIL_MAX) &&
                registry_optional_text(doc, name, "license",
                                       module->license,
                                       sizeof module->license,
                                       MODULE_LICENSE_MAX);
    }
    value_free(git);
    value_free(commit);
    value_free(entry);
    value_free(version);
    value_free(app);
    int reported = 0;
    if (valid && !registry_parse_requires_cplus(doc, name, module)) {
        valid = 0;
        reported = 1;
    }
    if (valid && !registry_parse_dependencies(doc, name, module)) {
        valid = 0;
        reported = 1;
    }
    if (valid && !registry_module_files(doc, name, module)) {
        valid = 0;
        reported = 1; /* registry_module_files prints its own error */
    }
    if (!valid) {
        registry_module_free_files(module);
        if (!reported)
            fprintf(stderr, "cplus: registry entry for '%s' is missing or invalid\n", name);
    }
    return valid;
}

/* ---- enumeration registry & kandidat "did you mean" (#8, #9) ---- */

typedef struct {
    char name[MODULE_NAME_MAX + 1];
    char version[MODULE_VERSION_MAX + 1];
    char description[512];
    int app;
} RegistryEntryInfo;

typedef struct {
    char name[MODULE_NAME_MAX + 1];
    int installed;
} Candidate;

typedef struct {
    Candidate *items;
    int count;
    int cap;
} Candidates;

static char *dup_range(const char *s, size_t len) {
    char *out = malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

static void copy_trunc(char *dest, size_t cap, const char *s, int len) {
    if (!s || len < 0) { dest[0] = '\0'; return; }
    size_t n = (size_t)len < cap - 1 ? (size_t)len : cap - 1;
    memcpy(dest, s, n);
    dest[n] = '\0';
}

static int cmp_registry_entry(const void *a, const void *b) {
    return strcmp(((const RegistryEntryInfo *)a)->name,
                  ((const RegistryEntryInfo *)b)->name);
}

static int cmp_candidate(const void *a, const void *b) {
    return strcmp(((const Candidate *)a)->name, ((const Candidate *)b)->name);
}

/* Baca seluruh modul dari index registry (objek "modules") sebagai daftar
 * terurut nama. Entri tanpa nama identifier valid dilewati. version dan
 * description kosong bila tidak ada/tidak berbentuk string; description
 * belum disediakan registry saat ini, tapi dipakai bila muncul. */
static int registry_entries(const char *doc, RegistryEntryInfo **out, int *count) {
    *out = NULL;
    *count = 0;
    Value args[2];
    args[0] = value_string(doc, (int)strlen(doc));
    args[1] = value_string("modules", 7);
    Value raw = json_call(0, "get", 3, args, 2);
    value_free(args[0]);
    value_free(args[1]);
    if (raw.type != VAL_STRING || !raw.sval) {
        value_free(raw);
        return 0;
    }
    Value arg = value_string(raw.sval, raw.slen);
    /* json.get(objek) mengembalikan teks JSON mentah yang valid, jadi parse
     * ulang ini tidak bisa gagal untuk index yang lolos get di atas. */
    Value modules = json_call(0, "parse", 5, &arg, 1);
    value_free(arg);
    value_free(raw);
    if (modules.type != VAL_DICT) {
        value_free(modules);
        return 0;
    }
    int n = value_collection_length(modules);
    RegistryEntryInfo *items = calloc((size_t)(n > 0 ? n : 1), sizeof *items);
    if (!items) {
        value_free(modules);
        return 0;
    }
    int kept = 0;
    for (int i = 0; i < n; i++) {
        const char *key = value_collection_key(modules, i);
        int klen = value_collection_key_length(modules, i);
        if (!key || klen <= 0 || klen > MODULE_NAME_MAX) continue;
        char *name = dup_range(key, (size_t)klen);
        if (!name || !valid_name(name)) { free(name); continue; }
        RegistryEntryInfo *e = &items[kept];
        snprintf(e->name, sizeof e->name, "%s", name);
        free(name);
        Value *entry = value_collection_at(modules, i);
        if (entry && entry->type == VAL_DICT) {
            Value *v = value_dict_get(*entry, "version", 7);
            if (v && v->type == VAL_STRING)
                copy_trunc(e->version, sizeof e->version, v->sval, v->slen);
            Value *d = value_dict_get(*entry, "description", 11);
            if (d && d->type == VAL_STRING)
                copy_trunc(e->description, sizeof e->description, d->sval, d->slen);
            Value *a = value_dict_get(*entry, "app", 3);
            if (a && a->type == VAL_BOOL && a->ival) e->app = 1;
        }
        kept++;
    }
    value_free(modules);
    qsort(items, (size_t)kept, sizeof *items, cmp_registry_entry);
    *out = items;
    *count = kept;
    return 1;
}

static void candidates_add(Candidates *c, const char *name, int installed) {
    if (!name || !valid_name(name) || strlen(name) > MODULE_NAME_MAX) return;
    for (int i = 0; i < c->count; i++) {
        if (strcmp(c->items[i].name, name) == 0) {
            if (installed) c->items[i].installed = 1;
            return;
        }
    }
    if (c->count == c->cap) {
        int next = c->cap ? c->cap * 2 : 8;
        Candidate *grown = realloc(c->items, sizeof *grown * (size_t)next);
        if (!grown) return;
        c->items = grown;
        c->cap = next;
    }
    Candidate *item = &c->items[c->count++];
    memset(item, 0, sizeof *item);
    snprintf(item->name, sizeof item->name, "%s", name);
    item->installed = installed;
}

static void candidates_free(Candidates *c) {
    free(c->items);
    c->items = NULL;
    c->count = c->cap = 0;
}

/* Tambahkan nama (tanpa ekstensi .cp) dari setiap file *.cp di dir, dan
 * setiap subfolder paket yang memiliki __init__.cp. */
static void scan_cp_dir(Candidates *c, const char *dir, int installed) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        char path[PATH_MAX];
        if (snprintf(path, sizeof path, "%s/%s", dir, ent->d_name) >=
            (int)sizeof path)
            continue;
        struct stat st;
        if (lstat(path, &st) != 0) continue;
        if (S_ISREG(st.st_mode)) {
            size_t len = strlen(ent->d_name);
            if (len <= 3 || strcmp(ent->d_name + len - 3, ".cp") != 0) continue;
            char *name = dup_range(ent->d_name, len - 3);
            if (name) candidates_add(c, name, installed);
            free(name);
        } else if (S_ISDIR(st.st_mode)) {
            char init[PATH_MAX];
            if (snprintf(init, sizeof init, "%s/__init__.cp", path) >=
                (int)sizeof init)
                continue;
            struct stat ist;
            if (lstat(init, &ist) == 0 && S_ISREG(ist.st_mode))
                candidates_add(c, ent->d_name, installed);
        }
    }
    closedir(d);
}

static int levenshtein(const char *a, const char *b) {
    size_t na = strlen(a), nb = strlen(b);
    int *prev = malloc((nb + 1) * sizeof *prev);
    int *cur = malloc((nb + 1) * sizeof *cur);
    if (!prev || !cur) { free(prev); free(cur); return INT_MAX / 2; }
    for (size_t j = 0; j <= nb; j++) prev[j] = (int)j;
    for (size_t i = 1; i <= na; i++) {
        cur[0] = (int)i;
        for (size_t j = 1; j <= nb; j++) {
            int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            int del = prev[j] + 1;
            int ins = cur[j - 1] + 1;
            int sub = prev[j - 1] + cost;
            int best = del < ins ? del : ins;
            cur[j] = best < sub ? best : sub;
        }
        int *swap = prev; prev = cur; cur = swap;
    }
    int result = prev[nb];
    free(prev);
    free(cur);
    return result;
}

/* Setelah kegagalan nama modul: sarankan nama terdekat (jarak <= 2), atau
 * daftar semua kandidat yang dikenal bila tidak ada yang dekat (#8). */
static void print_suggestions(const char *requested, Candidates *c) {
    if (c->count > 1)
        qsort(c->items, (size_t)c->count, sizeof *c->items, cmp_candidate);
    const Candidate *best = NULL;
    int best_dist = 3;   /* hanya jarak <= 2 yang disarankan */
    for (int i = 0; i < c->count; i++) {
        if (strcmp(c->items[i].name, requested) == 0) continue;
        int dist = levenshtein(requested, c->items[i].name);
        if (!best || dist < best_dist ||
            (dist == best_dist && c->items[i].installed && !best->installed)) {
            best = &c->items[i];
            best_dist = dist;
        }
    }
    if (best && best_dist <= 2) {
        if (best->installed)
            fprintf(stderr, "Did you mean '%s'? ('%s' is already installed.)\n",
                    best->name, best->name);
        else
            fprintf(stderr, "Did you mean '%s'?\n", best->name);
        return;
    }
    if (c->count == 0) {
        fprintf(stderr, "Run 'cplus list --available' to see modules in the registry.\n");
        return;
    }
    size_t width = 0;
    for (int i = 0; i < c->count; i++) {
        size_t len = strlen(c->items[i].name);
        if (len > width) width = len;
    }
    fprintf(stderr, "\nKnown modules:\n");
    for (int i = 0; i < c->count; i++) {
        fprintf(stderr, "  - %s", c->items[i].name);
        if (c->items[i].installed) {
            for (size_t k = strlen(c->items[i].name); k < width; k++)
                fputc(' ', stderr);
            fprintf(stderr, " (installed)");
        }
        fputc('\n', stderr);
    }
}

static int contains_ci(const char *haystack, const char *needle) {
    size_t nl = strlen(needle);
    if (nl == 0) return 1;
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == nl) return 1;
    }
    return 0;
}

/* "Terpasang" selalu berarti file modul ada di disk (#10) — sama seperti
 * `cplus list` — bukan sekadar tercatat di manifest. */
static int module_file_present(const char *module_dir, const char *name) {
    char path[PATH_MAX];
    struct stat st;
    if (snprintf(path, sizeof path, "%s/%s.cp", module_dir, name) <
            (int)sizeof path &&
        lstat(path, &st) == 0 && S_ISREG(st.st_mode))
        return 1;
    if (snprintf(path, sizeof path, "%s/%s/__init__.cp", module_dir, name) <
            (int)sizeof path &&
        lstat(path, &st) == 0 && S_ISREG(st.st_mode))
        return 1;
    return 0;
}

/* Kumpulkan kandidat nama modul dari registry (bila doc ada), manifest
 * instalasi, direktori modul pengguna, dan modules/ di direktori berjalan. */
static void collect_candidates(Candidates *c, const char *doc,
                               const InstalledModules *manifest,
                               const char *module_dir) {
    memset(c, 0, sizeof *c);
    if (doc) {
        RegistryEntryInfo *entries = NULL;
        int count = 0;
        if (registry_entries(doc, &entries, &count)) {
            for (int i = 0; i < count; i++)
                candidates_add(c, entries[i].name, 0);
            free(entries);
        }
    }
    if (manifest)
        for (int i = 0; i < manifest->count; i++)
            candidates_add(c, manifest->items[i].name,
                           module_dir && *module_dir &&
                           module_file_present(module_dir, manifest->items[i].name));
    if (module_dir && *module_dir)
        scan_cp_dir(c, module_dir, 1);
    scan_cp_dir(c, "modules", 0);
}

static int fetch_registry_index(const char *temp, char registry_dir[PATH_MAX],
                                char index_path[PATH_MAX], char **doc);

static int fetch_registry_doc(char *doc_out[1], char temp[PATH_MAX]) {
    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "cplus: HOME is not set; cannot choose a temporary directory\n");
        return 0;
    }
    if (!sys_make_temp_dir(temp, PATH_MAX, home, "cplus-install-XXXXXX")) {
        fprintf(stderr, "cplus: cannot create temporary directory: %s\n", strerror(errno));
        return 0;
    }
    char registry_dir[PATH_MAX], index_path[PATH_MAX];
    if (!fetch_registry_index(temp, registry_dir, index_path, doc_out)) {
        sys_remove_tree(temp);
        return 0;
    }
    return 1;
}

static int fetch_registry_index(const char *temp, char registry_dir[PATH_MAX],
                                char index_path[PATH_MAX], char **doc) {
    if (!sys_join_path(registry_dir, PATH_MAX, temp, "registry") ||
        !sys_join_path(index_path, PATH_MAX, registry_dir, "index.json")) {
        fprintf(stderr, "cplus: temporary registry path is too long\n");
        return 0;
    }
    const char *registry_url = getenv("CPLUS_REGISTRY_URL");
    if (!registry_url || !*registry_url) registry_url = REGISTRY_URL;
    char *clone[] = { "git", "clone", "--quiet", "--depth", "1",
                      (char *)registry_url, registry_dir, NULL };
    if (!sys_run(clone)) {
        fprintf(stderr, "cplus: could not fetch the C+ module registry (check git and network)\n");
        return 0;
    }
    *doc = read_file(index_path);
    if (!*doc) {
        fprintf(stderr, "cplus: registry has no readable index.json\n");
        return 0;
    }
    return 1;
}

static int fetch_module_entry(const char *temp, const char *name,
                              const RegistryModule *module, int sequence,
                              char package_root[PATH_MAX],
                              char entry_path[PATH_MAX]) {
    char package_dir[PATH_MAX];
    char suffix[32];
    snprintf(suffix, sizeof suffix, "package-%d", sequence);
    if (!sys_join_path(package_dir, sizeof package_dir, temp, suffix) ||
        snprintf(entry_path, PATH_MAX, "%s/%s", package_dir, module->entry) >= PATH_MAX) {
        fprintf(stderr, "cplus: module entry path is too long\n");
        return 0;
    }
    const char *base = path_base_name(module->entry);
    size_t dirlen = (size_t)(base - module->entry);
    if (dirlen == 0) {
        if (snprintf(package_root, PATH_MAX, "%s", package_dir) >= PATH_MAX) {
            fprintf(stderr, "cplus: module entry path is too long\n");
            return 0;
        }
    } else {
        while (dirlen > 0 && module->entry[dirlen - 1] == '/') dirlen--;
        if (snprintf(package_root, PATH_MAX, "%s/%.*s", package_dir,
                     (int)dirlen, module->entry) >= PATH_MAX) {
            fprintf(stderr, "cplus: module entry path is too long\n");
            return 0;
        }
    }
    char *clone[] = { "git", "clone", "--quiet", "--no-checkout",
                      (char *)module->git, package_dir, NULL };
    if (!sys_run(clone)) {
        fprintf(stderr, "cplus: could not clone repository for module '%s'\n", name);
        return 0;
    }
    char *fetch[] = { "git", "-C", package_dir, "fetch", "--quiet", "--depth", "1",
                      "origin", (char *)module->commit, NULL };
    char *checkout[] = { "git", "-C", package_dir, "checkout", "--quiet", "--detach",
                         "FETCH_HEAD", NULL };
    if (!sys_run(fetch) || !sys_run(checkout)) {
        fprintf(stderr, "cplus: could not check out module '%s' at the registered commit\n", name);
        return 0;
    }
    if (!regular_entry_without_symlinks(package_dir, module->entry)) {
        fprintf(stderr, "cplus: module entry '%s' is not a regular file\n", module->entry);
        return 0;
    }
    for (int i = 0; i < module->file_count; i++) {
        if (!regular_entry_without_symlinks(package_root, module->files[i])) {
            fprintf(stderr, "cplus: module file '%s' is missing or not a regular file\n",
                    module->files[i]);
            return 0;
        }
    }
    return 1;
}

/* Fallback for platforms where hard links are unavailable (e.g. Android/
   Termux, where SELinux denies link() with EACCES): copies the staged file
   to dest created with O_EXCL, so an existing module is never overwritten. */
static int install_file_exclusive(const char *source, const char *dest) {
    int fd = open(dest, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return 0; /* errno from open (EEXIST if dest already present) */
    FILE *in = fopen(source, "rb");
    FILE *out = in ? fdopen(fd, "wb") : NULL;
    if (!out) {
        int saved = errno;
        if (in) fclose(in);
        close(fd);
        unlink(dest);
        errno = saved;
        return 0;
    }
    char buffer[8192];
    size_t n;
    int ok = 1;
    while ((n = fread(buffer, 1, sizeof buffer, in)) > 0)
        if (fwrite(buffer, 1, n, out) != n) { ok = 0; break; }
    if (ferror(in)) ok = 0;
    if (fclose(in) != 0) ok = 0;
    if (fclose(out) != 0) ok = 0;
    if (!ok) {
        int saved = errno;
        unlink(dest);
        errno = saved;
    }
    return ok;
}

/* Salin file ke path staging (parent dibuat bila perlu). */
static int copy_file_to_path(const char *source, const char *dest) {
    char parent[PATH_MAX];
    if (strlen(dest) >= sizeof parent) return 0;
    snprintf(parent, sizeof parent, "%s", dest);
    char *slash = strrchr(parent, '/');
    if (slash) {
        if (slash == parent) parent[1] = '\0';
        else *slash = '\0';
        if (!sys_mkdir_p(parent)) return 0;
    }
    FILE *in = fopen(source, "rb");
    if (!in) return 0;
    int fd = open(dest, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) { fclose(in); return 0; }
    FILE *out = fdopen(fd, "wb");
    if (!out) { close(fd); unlink(dest); fclose(in); return 0; }
    char buffer[8192];
    size_t n;
    int ok = 1;
    while ((n = fread(buffer, 1, sizeof buffer, in)) > 0)
        if (fwrite(buffer, 1, n, out) != n) { ok = 0; break; }
    if (ferror(in)) ok = 0;
    if (fclose(in) != 0) ok = 0;
    if (fclose(out) != 0) ok = 0;
    if (!ok) unlink(dest);
    return ok;
}

static int stage_package_files(const char *package_root,
                               const RegistryModule *module, const char *name,
                               const char *module_dir, char stage[PATH_MAX],
                               ModuleFile **out_files, int *out_count,
                               char checksum[17]) {
    *out_files = NULL;
    *out_count = 0;
    if (snprintf(stage, PATH_MAX, "%s/.%s.pkg.tmpXXXXXX", module_dir, name) >=
        PATH_MAX)
        return 0;
    if (!mkdtemp(stage)) return 0;
    ModuleFile *files = calloc((size_t)module->file_count, sizeof *files);
    if (!files) { sys_remove_tree(stage); return 0; }
    for (int i = 0; i < module->file_count; i++) {
        char source[PATH_MAX], dest[PATH_MAX];
        if (snprintf(source, sizeof source, "%s/%s", package_root,
                     module->files[i]) >= (int)sizeof source ||
            snprintf(dest, sizeof dest, "%s/%s", stage, module->files[i]) >=
                (int)sizeof dest ||
            snprintf(files[i].path, sizeof files[i].path, "%s/%s", name,
                     module->files[i]) >= (int)sizeof files[i].path ||
            !copy_file_to_path(source, dest) ||
            !checksum_file(dest, files[i].checksum)) {
            fprintf(stderr, "cplus: failed to stage module file '%s'\n",
                    module->files[i]);
            free(files);
            sys_remove_tree(stage);
            return 0;
        }
    }
    files_aggregate(files, module->file_count, checksum);
    *out_files = files;
    *out_count = module->file_count;
    return 1;
}

static int install_staged_package(const char *stage, const char *dest,
                                  const char *manifest_path,
                                  const InstalledModules *modules) {
    char manifest_stage[PATH_MAX];
    struct stat st;
    if (lstat(dest, &st) == 0) {
        fprintf(stderr, "cplus: failed to install module directory '%s': already exists\n",
                dest);
        return 0;
    }
    if (!installed_stage(manifest_path, modules, manifest_stage, sizeof manifest_stage)) {
        fprintf(stderr, "cplus: could not stage module manifest: %s\n", strerror(errno));
        return 0;
    }
    if (rename(stage, dest) != 0) {
        fprintf(stderr, "cplus: failed to install module directory '%s': %s\n",
                dest, strerror(errno));
        unlink(manifest_stage);
        return 0;
    }
    if (rename(manifest_stage, manifest_path) != 0) {
        int saved = errno;
        sys_remove_tree(dest);
        unlink(manifest_stage);
        fprintf(stderr, "cplus: could not save module manifest: %s\n", strerror(saved));
        return 0;
    }
    return 1;
}

static int install_staged_module(const char *stage, const char *dest,
                                 const char *manifest_path,
                                 const InstalledModules *modules) {
    char manifest_stage[PATH_MAX];
    if (!installed_stage(manifest_path, modules, manifest_stage, sizeof manifest_stage)) {
        fprintf(stderr, "cplus: could not stage module manifest: %s\n", strerror(errno));
        unlink(stage);
        return 0;
    }
    if (link(stage, dest) != 0) {
        int link_err = errno;
        /* Hard links unavailable/restricted on this platform: fall back to
           an exclusive-create copy (still never clobbers an existing file). */
        int hard_link_unavailable = link_err == EACCES || link_err == EPERM ||
            link_err == EXDEV || link_err == EMLINK || link_err == ENOSYS ||
            link_err == EOPNOTSUPP;
        int ok = hard_link_unavailable && install_file_exclusive(stage, dest);
        if (!ok) {
            int err = hard_link_unavailable ? errno : link_err;
            fprintf(stderr, "cplus: failed to install module file '%s': %s\n",
                    dest, err == EEXIST ? "already exists" : strerror(err));
            unlink(stage);
            unlink(manifest_stage);
            return 0;
        }
    }
    unlink(stage);
    if (rename(manifest_stage, manifest_path) != 0) {
        int saved = errno;
        unlink(dest);
        unlink(manifest_stage);
        fprintf(stderr, "cplus: could not save module manifest: %s\n", strerror(saved));
        return 0;
    }
    return 1;
}

/* Ganti modul lama (file atau direktori) dengan stage baru secara atomik.
 * Mendukung perubahan layout single-file <-> paket. */
static int update_staged_module(const char *stage, int stage_is_dir,
                                const char *old_dest, int old_is_dir,
                                const char *new_dest, int new_is_dir,
                                const char *manifest_path,
                                const InstalledModules *modules,
                                const char *module_dir, const char *name) {
    char manifest_stage[PATH_MAX], backup[PATH_MAX];
    if (!installed_stage(manifest_path, modules, manifest_stage, sizeof manifest_stage)) {
        fprintf(stderr, "cplus: could not stage module manifest: %s\n", strerror(errno));
        if (stage_is_dir) sys_remove_tree(stage); else unlink(stage);
        return 0;
    }
    if (!make_backup_path(module_dir, name, backup, sizeof backup)) {
        fprintf(stderr, "cplus: could not prepare module backup: %s\n", strerror(errno));
        if (stage_is_dir) sys_remove_tree(stage); else unlink(stage);
        unlink(manifest_stage);
        return 0;
    }
    if (rename(old_dest, backup) != 0) {
        int saved = errno;
        fprintf(stderr, "cplus: could not preserve installed module '%s': %s\n",
                name, strerror(saved));
        if (stage_is_dir) sys_remove_tree(stage); else unlink(stage);
        unlink(manifest_stage);
        return 0;
    }
    if (rename(stage, new_dest) != 0) {
        int saved = errno;
        (void)rename(backup, old_dest);
        fprintf(stderr, "cplus: could not replace installed module '%s': %s\n",
                name, strerror(saved));
        if (stage_is_dir) sys_remove_tree(stage); else unlink(stage);
        unlink(manifest_stage);
        return 0;
    }
    if (rename(manifest_stage, manifest_path) != 0) {
        int saved = errno;
        if (new_is_dir) sys_remove_tree(new_dest); else unlink(new_dest);
        (void)rename(backup, old_dest);
        unlink(manifest_stage);
        fprintf(stderr, "cplus: could not save module manifest: %s\n", strerror(saved));
        return 0;
    }
    if (old_is_dir) sys_remove_tree(backup); else unlink(backup);
    return 1;
}

static int install_module_recursive(const char *name, int no_deps, int top_level,
                                    const char *doc, const char *temp,
                                    const char *home,
                                    const char *module_dir,
                                    const char *manifest_path,
                                    InstalledModules *installed_modules,
                                    const char *required_by,
                                    const char *required_constraint,
                                    const char **stack, int depth,
                                    int *clone_seq) {
    if (depth >= 64) {
        fprintf(stderr, "cplus: dependency chain is too deep while installing '%s'\n", name);
        return 0;
    }
    for (int i = 0; i < depth; i++) {
        if (strcmp(stack[i], name) == 0) {
            fprintf(stderr, "cplus: dependency cycle detected:");
            for (int j = 0; j < depth; j++)
                fprintf(stderr, " %s ->", stack[j]);
            fprintf(stderr, " %s\n", name);
            return 0;
        }
    }
    char installed[PATH_MAX], installed_pkg[PATH_MAX];
    if (snprintf(installed, sizeof installed, "%s/%s.cp", module_dir, name) >=
            (int)sizeof installed ||
        snprintf(installed_pkg, sizeof installed_pkg, "%s/%s", module_dir, name) >=
            (int)sizeof installed_pkg) {
        fprintf(stderr, "cplus: install path is too long\n");
        return 0;
    }
    struct stat existing;
    if (lstat(installed, &existing) == 0 || lstat(installed_pkg, &existing) == 0) {
        fprintf(stderr, "cplus: module '%s' is already installed\n", name);
        return 0;
    }

    RegistryModule module;
    memset(&module, 0, sizeof module);
    if (!registry_module_lookup(doc, name, &module)) {
        if (top_level) {
            Candidates candidates;
            collect_candidates(&candidates, doc, installed_modules, module_dir);
            print_suggestions(name, &candidates);
            candidates_free(&candidates);
        } else if (required_by) {
            fprintf(stderr, "cplus: module '%s' requires dependency '%s', "
                            "but the registry has no valid entry for it\n",
                    required_by, name);
        }
        registry_module_free_files(&module);
        return 0;
    }
    if (required_by && required_constraint) {
        char reason[256];
        int ok = version_constraint_check(required_constraint, module.version,
                                          reason, sizeof reason);
        if (ok != 1) {
            fprintf(stderr,
                    "cplus: module '%s' requires dependency '%s' %s, "
                    "but the registry provides version %s\n",
                    required_by, name, required_constraint, module.version);
            registry_module_free_files(&module);
            return 0;
        }
    }
    if (!registry_module_check_cplus(name, &module)) {
        registry_module_free_files(&module);
        return 0;
    }
    stack[depth] = name;

    for (int i = 0; i < module.dep_count; i++) {
        const ModuleDep *dep = &module.deps[i];
        InstalledModule *inst = installed_find(installed_modules, dep->name);
        if (inst) {
            char reason[256];
            int ok = version_constraint_check(dep->constraint, inst->version,
                                              reason, sizeof reason);
            if (ok != 1) {
                fprintf(stderr,
                        "cplus: module '%s@%s' requires dependency '%s' %s, "
                        "but installed version is %s\n"
                        "  Run 'cplus update %s' to update it.\n",
                        name, module.version, dep->name, dep->constraint,
                        inst->version, dep->name);
                registry_module_free_files(&module);
                return 0;
            }
            continue;
        }
        if (no_deps) {
            fprintf(stderr,
                    "cplus: module '%s@%s' requires dependency '%s' %s, "
                    "but it is not installed\n",
                    name, module.version, dep->name, dep->constraint);
            registry_module_free_files(&module);
            return 0;
        }
        printf("Installing dependency %s (required by %s@%s)\n",
               dep->name, name, module.version);
        if (!install_module_recursive(dep->name, no_deps, 0, doc, temp, home,
                                      module_dir, manifest_path,
                                      installed_modules, name, dep->constraint,
                                      stack, depth + 1, clone_seq)) {
            registry_module_free_files(&module);
            return 0;
        }
        inst = installed_find(installed_modules, dep->name);
        char reason[256];
        if (!inst || version_constraint_check(dep->constraint, inst->version,
                                              reason, sizeof reason) != 1) {
            fprintf(stderr,
                    "cplus: module '%s@%s' requires dependency '%s' %s, "
                    "but installation did not provide a matching version\n",
                    name, module.version, dep->name, dep->constraint);
            registry_module_free_files(&module);
            return 0;
        }
    }

    char app_path[PATH_MAX];
    app_path[0] = '\0';
    int app = 0;
    if (module.app) {
        app = 1;
        if (!launcher_preflight(name, app_path, sizeof app_path)) {
            registry_module_free_files(&module);
            return 0;
        }
    }
    int sequence = (*clone_seq)++;
    char package_root[PATH_MAX], entry_path[PATH_MAX];
    if (!fetch_module_entry(temp, name, &module, sequence, package_root, entry_path)) {
        registry_module_free_files(&module);
        return 0;
    }

    char stage[PATH_MAX], checksum[17];
    stage[0] = '\0';
    ModuleFile *staged_files = NULL;
    int staged_count = 0, is_package = module.package;
    int ok = 1;
    if (ok && is_package) {
        if (!stage_package_files(package_root, &module, name, module_dir, stage,
                                 &staged_files, &staged_count, checksum)) {
            fprintf(stderr, "cplus: failed to stage files for package '%s'\n", name);
            ok = 0;
        }
    } else if (ok && !copy_to_stage(entry_path, module_dir, name, stage, sizeof stage)) {
        fprintf(stderr, "cplus: failed to stage module '%s'\n", name);
        ok = 0;
    }
    if (ok && !is_package && !checksum_file(stage, checksum)) {
        fprintf(stderr, "cplus: could not checksum staged module '%s'\n", name);
        unlink(stage);
        ok = 0;
    }
    if (ok && !installed_set(installed_modules, name, module.version,
                             module.commit, checksum, &module)) {
        fprintf(stderr, "cplus: could not update module manifest in memory\n");
        if (is_package) sys_remove_tree(stage); else unlink(stage);
        ok = 0;
    }
    if (ok && is_package) {
        InstalledModule *item = installed_find(installed_modules, name);
        if (!item || !installed_assign_files(item, staged_files, staged_count, 1)) {
            fprintf(stderr, "cplus: could not store package file list in manifest\n");
            if (stage[0]) sys_remove_tree(stage);
            ok = 0;
        }
    }
    if (ok) {
        int installed_ok = is_package ?
            install_staged_package(stage, installed_pkg, manifest_path,
                                   installed_modules) :
            install_staged_module(stage, installed, manifest_path,
                                  installed_modules);
        if (!installed_ok) ok = 0;
    }
    if (ok) {
        printf("Installed %s@%s to %s\n", name, module.version,
               is_package ? installed_pkg : installed);
        if (app) {
            if (!launcher_write(app_path, name)) {
                fprintf(stderr,
                        "cplus: module '%s' is installed, but its command launcher "
                        "could not be created\n", name);
                ok = 0;
            } else {
                char bin_dir[PATH_MAX];
                printf("Launcher: %s\n", app_path);
                if (app_bin_dir(bin_dir, sizeof bin_dir) &&
                    !path_lists_dir(bin_dir))
                    fprintf(stderr,
                            "cplus: warning: '%s' is not in PATH; add it to run '%s' directly\n",
                            bin_dir, name);
            }
        }
    }
    free(staged_files);
    registry_module_free_files(&module);
    return ok;
}

int package_install(const char *name, int no_deps) {
    if (!valid_name(name) || strlen(name) > MODULE_NAME_MAX) {
        fprintf(stderr, "cplus: invalid module name '%s' (use an identifier: letters, numbers, '_')\n",
                name ? name : "");
        return 2;
    }
    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "cplus: HOME is not set; cannot choose an install directory\n");
        return 1;
    }
    char module_dir[PATH_MAX], installed[PATH_MAX], installed_pkg[PATH_MAX];
    if (snprintf(module_dir, sizeof module_dir, "%s/.local/share/cplus/modules", home) >= (int)sizeof module_dir ||
        snprintf(installed, sizeof installed, "%s/%s.cp", module_dir, name) >= (int)sizeof installed ||
        snprintf(installed_pkg, sizeof installed_pkg, "%s/%s", module_dir, name) >= (int)sizeof installed_pkg) {
        fprintf(stderr, "cplus: install path is too long\n");
        return 1;
    }
    struct stat existing;
    if (lstat(installed, &existing) == 0 || lstat(installed_pkg, &existing) == 0) {
        fprintf(stderr, "cplus: module '%s' is already installed\n", name);
        return 1;
    }
    if (!sys_mkdir_p(module_dir)) {
        fprintf(stderr, "cplus: cannot create module directory '%s': %s\n",
                module_dir, strerror(errno));
        return 1;
    }
    char manifest_path[PATH_MAX];
    if (snprintf(manifest_path, sizeof manifest_path, "%s/%s", module_dir,
                 MODULE_MANIFEST) >= (int)sizeof manifest_path) {
        fprintf(stderr, "cplus: module manifest path is too long\n");
        return 1;
    }
    InstalledModules installed_modules;
    if (!installed_load(manifest_path, &installed_modules)) return 1;

    char temp[PATH_MAX];
    if (!sys_make_temp_dir(temp, sizeof temp, home, "cplus-install-XXXXXX")) {
        fprintf(stderr, "cplus: cannot create temporary directory: %s\n", strerror(errno));
        installed_modules_free(&installed_modules);
        return 1;
    }
    char registry_dir[PATH_MAX], index_path[PATH_MAX];
    char *doc = NULL;
    int ok = fetch_registry_index(temp, registry_dir, index_path, &doc);
    if (ok) {
        const char *stack[64];
        int clone_seq = 0;
        ok = install_module_recursive(name, no_deps, 1, doc, temp, home,
                                      module_dir, manifest_path,
                                      &installed_modules, NULL, NULL,
                                      stack, 0, &clone_seq);
    }
    free(doc);
    sys_remove_tree(temp);
    installed_modules_free(&installed_modules);
    return ok ? 0 : 1;
}

static void installed_remove(InstalledModules *modules, const char *name) {
    for (int i = 0; i < modules->count; i++) {
        if (strcmp(modules->items[i].name, name) == 0) {
            memmove(&modules->items[i], &modules->items[i + 1],
                    (size_t)(modules->count - i - 1) * sizeof(InstalledModule));
            modules->count--;
            return;
        }
    }
}

static int installed_save(const char *path, const InstalledModules *modules) {
    char stage[PATH_MAX];
    if (!installed_stage(path, modules, stage, sizeof stage)) return 0;
    if (rename(stage, path) != 0) {
        unlink(stage);
        return 0;
    }
    return 1;
}

/* `cplus uninstall MODUL`: hapus file modul dan entrinya dari manifest.
 * File ada tapi tak tercatat (instalasi lama/lokal) cukup dihapus filenya;
 * file hilang tapi tercatat adalah entri manifest basi (#10) yang
 * dibersihkan dari manifest saja. */
static int uninstall_one_module(const char *name, const char *module_dir,
                                const char *manifest_path,
                                InstalledModules *modules, int in_manifest,
                                int stale_only, int is_package) {
    char installed_path[PATH_MAX];
    if (!installed_root_path(module_dir, name, is_package,
                             installed_path, sizeof installed_path)) {
        fprintf(stderr, "cplus: module install path is too long\n");
        return 1;
    }

    if (stale_only) {
        installed_remove(modules, name);
        if (!installed_save(manifest_path, modules)) {
            fprintf(stderr, "cplus: could not save module manifest: %s\n",
                    strerror(errno));
            return 1;
        }
        printf("Removed stale manifest entry for '%s' (module files were already missing)\n",
               name);
        return 0;
    }
    if (in_manifest) {
        char stage[PATH_MAX], backup[PATH_MAX];
        installed_remove(modules, name);
        if (!installed_stage(manifest_path, modules, stage, sizeof stage)) {
            fprintf(stderr, "cplus: could not stage module manifest: %s\n",
                    strerror(errno));
            return 1;
        }
        if (!make_backup_path(module_dir, name, backup, sizeof backup)) {
            fprintf(stderr, "cplus: could not prepare module backup: %s\n",
                    strerror(errno));
            unlink(stage);
            return 1;
        }
        if (rename(installed_path, backup) != 0) {
            int saved = errno;
            fprintf(stderr, "cplus: could not remove module '%s': %s\n",
                    name, strerror(saved));
            unlink(stage);
            return 1;
        }
        if (rename(stage, manifest_path) != 0) {
            int saved = errno;
            (void)rename(backup, installed_path);
            unlink(stage);
            fprintf(stderr, "cplus: could not save module manifest: %s\n",
                    strerror(saved));
            return 1;
        }
        if (is_package) sys_remove_tree(backup); else unlink(backup);
    } else if (is_package) {
        char backup[PATH_MAX];
        if (!make_backup_path(module_dir, name, backup, sizeof backup)) {
            fprintf(stderr, "cplus: could not prepare module backup: %s\n",
                    strerror(errno));
            return 1;
        }
        if (rename(installed_path, backup) != 0) {
            fprintf(stderr, "cplus: could not remove module '%s': %s\n",
                    name, strerror(errno));
            return 1;
        }
        sys_remove_tree(backup);
    } else if (unlink(installed_path) != 0) {
        fprintf(stderr, "cplus: could not remove module '%s': %s\n",
                name, strerror(errno));
        return 1;
    }
    printf("Removed module '%s' (%s)\n", name, installed_path);
    return 0;
}

typedef struct {
    char name[MODULE_NAME_MAX + 1];
    int in_manifest;
    int stale_only;
    int is_package;
} UninstallPlan;

/* Konfirmasi uninstall seperti update: daftar modul dulu, prompt
 * [y/N] di terminal; tanpa terminal wajib --yes. */
static int uninstall_confirm(const UninstallPlan *plans, int count, int yes) {
    if (yes) return 1;
    if (!isatty(STDIN_FILENO)) {
        fprintf(stderr, "cplus: uninstall requires confirmation in a terminal; rerun with --yes\n");
        return -1;
    }
    fprintf(stderr, "The following modules will be removed:\n");
    for (int i = 0; i < count; i++)
        fprintf(stderr, "  %s%s\n", plans[i].name,
                plans[i].stale_only ? " (stale manifest entry)" : "");
    fprintf(stderr, "Continue? [y/N] ");
    fflush(stderr);
    char answer[32];
    if (!fgets(answer, sizeof answer, stdin) ||
        !(answer[0] == 'y' || answer[0] == 'Y')) {
        fprintf(stderr, "Uninstall canceled.\n");
        return 0;
    }
    return 1;
}

int package_uninstall(int name_count, char *const names[], int yes) {
    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "cplus: HOME is not set; cannot find the module directory\n");
        return 1;
    }
    char module_dir[PATH_MAX], manifest_path[PATH_MAX];
    if (snprintf(module_dir, sizeof module_dir, "%s/.local/share/cplus/modules", home) >=
            (int)sizeof module_dir ||
        snprintf(manifest_path, sizeof manifest_path, "%s/%s", module_dir,
                 MODULE_MANIFEST) >= (int)sizeof manifest_path) {
        fprintf(stderr, "cplus: module install path is too long\n");
        return 1;
    }
    InstalledModules modules;
    if (!installed_load(manifest_path, &modules)) return 1;

    UninstallPlan *plans = calloc((size_t)(name_count > 0 ? name_count : 1),
                                  sizeof *plans);
    if (!plans) {
        fprintf(stderr, "cplus: out of memory preparing module uninstall\n");
        installed_modules_free(&modules);
        return 1;
    }
    int plan_count = 0, result = 0;
    for (int i = 0; i < name_count; i++) {
        const char *name = names[i];
        if (!valid_name(name) || strlen(name) > MODULE_NAME_MAX) {
            fprintf(stderr, "cplus: invalid module name '%s' (use an identifier: letters, numbers, '_')\n",
                    name ? name : "");
            if (!result) result = 2;
            continue;
        }
        int duplicate = 0;
        for (int j = 0; j < plan_count; j++)
            if (strcmp(plans[j].name, name) == 0) { duplicate = 1; break; }
        if (duplicate) continue;

        InstalledModule *manifest_item = installed_find(&modules, name);
        int in_manifest = manifest_item != NULL;
        int is_package = in_manifest ? manifest_item->package : 0;
        struct stat st;
        char installed_path[PATH_MAX];
        int present = 0;
        if (!in_manifest)
            present = installed_root_present(module_dir, name, &is_package);
        if (!installed_root_path(module_dir, name, is_package,
                                 installed_path, sizeof installed_path)) {
            fprintf(stderr, "cplus: module path is too long for '%s'\n", name);
            if (!result) result = 1;
            continue;
        }
        if (!in_manifest && present)
            present = lstat(installed_path, &st) == 0;
        else if (in_manifest)
            present = lstat(installed_path, &st) == 0;
        int stale_only = 0;
        if (present) {
            if (is_package) {
                if (!S_ISDIR(st.st_mode)) {
                    fprintf(stderr,
                            "cplus: installed package '%s' is not a directory (symlinks are not allowed)\n",
                            name);
                    if (!result) result = 1;
                    continue;
                }
            } else if (!S_ISREG(st.st_mode)) {
                fprintf(stderr, "cplus: installed module '%s' is not a regular file\n", name);
                if (!result) result = 1;
                continue;
            }
        } else if (in_manifest) {
            stale_only = 1;
        } else {
            fprintf(stderr, "cplus: module '%s' is not installed\n", name);
            Candidates candidates;
            collect_candidates(&candidates, NULL, &modules, module_dir);
            print_suggestions(name, &candidates);
            candidates_free(&candidates);
            if (!result) result = 1;
            continue;
        }
        snprintf(plans[plan_count].name, sizeof plans[plan_count].name, "%s", name);
        plans[plan_count].in_manifest = in_manifest;
        plans[plan_count].stale_only = stale_only;
        plans[plan_count].is_package = is_package;
        plan_count++;
    }
    if (plan_count == 0) {
        free(plans);
        installed_modules_free(&modules);
        return result;
    }

    int confirmed = uninstall_confirm(plans, plan_count, yes);
    if (confirmed <= 0) {
        free(plans);
        installed_modules_free(&modules);
        return confirmed == 0 ? result : 2;
    }
    for (int i = 0; i < plan_count; i++) {
        int status = uninstall_one_module(plans[i].name, module_dir, manifest_path,
                                          &modules, plans[i].in_manifest,
                                          plans[i].stale_only,
                                          plans[i].is_package);
        if (status != 0 && !result) result = status;
        if (status == 0) {
            char app_path[PATH_MAX];
            if (launcher_path(plans[i].name, app_path, sizeof app_path))
                launcher_remove_if_ours(app_path, plans[i].name);
        }
    }
    free(plans);
    installed_modules_free(&modules);
    return result;
}

static void update_plans_free(UpdatePlan *plans, int count) {
    if (!plans) return;
    for (int i = 0; i < count; i++)
        registry_module_free_files(&plans[i].latest);
    free(plans);
}

static int update_plan_add(UpdatePlan *plan, const char *name,
                           const char *version, int local_clean) {
    if (snprintf(plan->name, sizeof plan->name, "%s", name) >= (int)sizeof plan->name ||
        snprintf(plan->old_version, sizeof plan->old_version, "%s", version) >=
            (int)sizeof plan->old_version)
        return 0;
    plan->local_clean = local_clean;
    return 1;
}

static int update_confirm(const UpdatePlan *plans, int count, int yes) {
    if (yes) return 1;
    if (!isatty(STDIN_FILENO)) {
        fprintf(stderr, "cplus: update requires confirmation in a terminal; rerun with --yes\n");
        return -1;
    }
    fprintf(stderr, "The following modules will be updated:\n");
    for (int i = 0; i < count; i++)
        fprintf(stderr, "  %s %s -> %s\n", plans[i].name,
                plans[i].old_version[0] ? plans[i].old_version : "unknown",
                plans[i].latest.version);
    fprintf(stderr, "Continue? [y/N] ");
    fflush(stderr);
    char answer[32];
    if (!fgets(answer, sizeof answer, stdin) ||
        !(answer[0] == 'y' || answer[0] == 'Y')) {
        fprintf(stderr, "Update canceled.\n");
        return 0;
    }
    return 1;
}

int package_update(int name_count, char *const names[], int yes, int force) {
    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "cplus: HOME is not set; cannot choose an install directory\n");
        return 1;
    }
    char module_dir[PATH_MAX], manifest_path[PATH_MAX];
    if (snprintf(module_dir, sizeof module_dir, "%s/.local/share/cplus/modules", home) >=
            (int)sizeof module_dir ||
        snprintf(manifest_path, sizeof manifest_path, "%s/%s", module_dir,
                 MODULE_MANIFEST) >= (int)sizeof manifest_path) {
        fprintf(stderr, "cplus: module install path is too long\n");
        return 1;
    }

    InstalledModules installed;
    if (!installed_load(manifest_path, &installed)) return 1;
    int all = name_count == 0;
    int capacity = all ? installed.count : name_count;
    if (capacity == 0) {
        printf("No registry-installed modules are tracked.\n");
        printf("To update the C+ interpreter, run 'cplus upgrade'.\n");
        installed_modules_free(&installed);
        return 0;
    }
    UpdatePlan *plans = calloc((size_t)capacity, sizeof *plans);
    if (!plans) {
        fprintf(stderr, "cplus: out of memory preparing module updates\n");
        installed_modules_free(&installed);
        return 1;
    }

    int plan_count = 0, result = 0;
    for (int i = 0; i < capacity; i++) {
        const char *name = all ? installed.items[i].name : names[i];
        if (!valid_name(name) || strlen(name) > MODULE_NAME_MAX) {
            fprintf(stderr, "cplus: invalid module name '%s' (use an identifier: letters, numbers, '_')\n",
                    name ? name : "");
            result = 2;
            continue;
        }
        int duplicate = 0;
        for (int j = 0; j < plan_count; j++)
            if (strcmp(plans[j].name, name) == 0) { duplicate = 1; break; }
        if (duplicate) continue;

        InstalledModule *old = installed_find(&installed, name);
        int is_package = old ? old->package : 0;
        int present = old ? 0 : installed_root_present(module_dir, name, &is_package);
        char installed_path[PATH_MAX];
        if (!installed_root_path(module_dir, name, is_package,
                                 installed_path, sizeof installed_path)) {
            fprintf(stderr, "cplus: module path is too long for '%s'\n", name);
            result = 1;
            continue;
        }
        struct stat st;
        present = lstat(installed_path, &st) == 0;
        if (!present) {
            if (old) {
                /* Di manifest tapi file hilang: bukan typo, jangan sarankan
                 * modul lain (#10). `cplus install` memulihkannya. */
                fprintf(stderr,
                        "cplus: module '%s' is listed as installed but its files are missing.\n"
                        "  Run 'cplus install %s' to restore it, or 'cplus uninstall %s' to drop the stale entry.\n",
                        name, name, name);
            } else {
                fprintf(stderr, "cplus: module '%s' is not installed (use cplus install)\n", name);
                Candidates candidates;
                collect_candidates(&candidates, NULL, &installed, module_dir);
                print_suggestions(name, &candidates);
                candidates_free(&candidates);
            }
            result = 1;
            continue;
        }
        if (is_package) {
            if (lstat(installed_path, &st) != 0 || !S_ISDIR(st.st_mode)) {
                fprintf(stderr,
                        "cplus: installed package '%s' is not a directory (symlinks are not allowed)\n",
                        name);
                result = 1;
                continue;
            }
        } else if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) {
            fprintf(stderr, "cplus: installed module '%s' is not a regular file\n", name);
            result = 1;
            continue;
        }

        int checksum_ok = old && installed_module_clean(module_dir, old);
        if (!force && !checksum_ok) {
            if (old)
                printf("Skipped %s (local modifications detected; use --force to overwrite)\n",
                       name);
            else
                printf("Skipped %s (install metadata missing; use --force to overwrite)\n",
                       name);
            continue;
        }

        if (!update_plan_add(&plans[plan_count], name,
                             old ? old->version : "unknown", checksum_ok)) {
            fprintf(stderr, "cplus: module metadata is too long for '%s'\n", name);
            result = 1;
            continue;
        }
        snprintf(plans[plan_count].installed_path,
                 sizeof plans[plan_count].installed_path, "%s", installed_path);
        plans[plan_count].old_package = is_package;
        plan_count++;
    }
    if (plan_count == 0) {
        update_plans_free(plans, plan_count);
        installed_modules_free(&installed);
        return result;
    }

    char temp[PATH_MAX], registry_dir[PATH_MAX], index_path[PATH_MAX];
    if (!sys_make_temp_dir(temp, sizeof temp, home, "cplus-install-XXXXXX")) {
        fprintf(stderr, "cplus: cannot create temporary directory: %s\n", strerror(errno));
        update_plans_free(plans, plan_count);
        installed_modules_free(&installed);
        return 1;
    }
    char *doc = NULL;
    if (!fetch_registry_index(temp, registry_dir, index_path, &doc)) {
        sys_remove_tree(temp);
        update_plans_free(plans, plan_count);
        installed_modules_free(&installed);
        return 1;
    }

    int fetch_errors = 0;
    for (int i = 0; i < plan_count; i++) {
        if (!registry_module_lookup(doc, plans[i].name, &plans[i].latest)) {
            /* Nama dari manifest bukan typo; registry_module_lookup sudah
             * melaporkan entri yang hilang/tidak valid (#10). */
            if (!installed_find(&installed, plans[i].name)) {
                Candidates candidates;
                collect_candidates(&candidates, doc, &installed, module_dir);
                print_suggestions(plans[i].name, &candidates);
                candidates_free(&candidates);
            }
            fetch_errors = 1;
            plans[i].name[0] = '\0';
            registry_module_free_files(&plans[i].latest);
            continue;
        }
        InstalledModule *old = installed_find(&installed, plans[i].name);
        if (old && plans[i].local_clean &&
            strcmp(old->version, plans[i].latest.version) == 0 &&
            strcmp(old->commit, plans[i].latest.commit) == 0 &&
            installed_metadata_matches(old, &plans[i].latest)) {
            printf("Already up to date: %s@%s\n",
                   plans[i].name, plans[i].latest.version);
            plans[i].name[0] = '\0';
            registry_module_free_files(&plans[i].latest);
        }
    }
    if (fetch_errors) result = 1;

    int active_count = 0;
    for (int i = 0; i < plan_count; i++)
        if (plans[i].name[0]) {
            if (active_count != i) {
                plans[active_count] = plans[i];
                memset(&plans[i], 0, sizeof plans[i]);
            }
            active_count++;
        }
    plan_count = active_count;
    if (plan_count == 0) {
        free(doc);
        sys_remove_tree(temp);
        update_plans_free(plans, plan_count);
        installed_modules_free(&installed);
        return result;
    }

    int confirmed = update_confirm(plans, plan_count, yes);
    if (confirmed <= 0) {
        free(doc);
        sys_remove_tree(temp);
        update_plans_free(plans, plan_count);
        installed_modules_free(&installed);
        return confirmed == 0 ? result : 2;
    }

    for (int i = 0; i < plan_count; i++) {
        UpdatePlan *plan = &plans[i];
        char package_root[PATH_MAX], entry_path[PATH_MAX], stage[PATH_MAX];
        char new_checksum[17];
        if (!registry_module_check_requires(plan->name, &plan->latest, &installed)) {
            result = 1;
            continue;
        }
        if (!fetch_module_entry(temp, plan->name, &plan->latest, i + 1,
                                package_root, entry_path)) {
            result = 1;
            continue;
        }
        int is_package = plan->latest.package;
        ModuleFile *staged_files = NULL;
        int staged_count = 0;
        if (is_package) {
            if (!stage_package_files(package_root, &plan->latest, plan->name,
                                     module_dir, stage, &staged_files,
                                     &staged_count, new_checksum)) {
                fprintf(stderr, "cplus: failed to stage files for package '%s'\n",
                        plan->name);
                result = 1;
                continue;
            }
        } else {
            if (!copy_to_stage(entry_path, module_dir, plan->name, stage, sizeof stage)) {
                fprintf(stderr, "cplus: failed to stage module '%s'\n", plan->name);
                result = 1;
                continue;
            }
            if (!checksum_file(stage, new_checksum)) {
                fprintf(stderr, "cplus: could not checksum staged module '%s'\n", plan->name);
                unlink(stage);
                result = 1;
                continue;
            }
        }

        InstalledModule *old = installed_find(&installed, plan->name);
        if (!force) {
            if (!old || !installed_module_clean(module_dir, old)) {
                printf("Skipped %s (local modifications detected; use --force to overwrite)\n",
                       plan->name);
                if (is_package) sys_remove_tree(stage); else unlink(stage);
                free(staged_files);
                continue;
            }
        }
        int same_release = old &&
            strcmp(old->version, plan->latest.version) == 0 &&
            strcmp(old->commit, plan->latest.commit) == 0;
        InstalledModules next;
        memset(&next, 0, sizeof next);
        if (!installed_copy(&installed, &next) ||
            !installed_set(&next, plan->name, plan->latest.version,
                           plan->latest.commit, new_checksum, &plan->latest)) {
            fprintf(stderr, "cplus: could not update module manifest in memory\n");
            installed_modules_free(&next);
            if (is_package) sys_remove_tree(stage); else unlink(stage);
            free(staged_files);
            result = 1;
            continue;
        }
        if (is_package) {
            InstalledModule *item = installed_find(&next, plan->name);
            if (!item || !installed_assign_files(item, staged_files,
                                                 staged_count, 1)) {
                fprintf(stderr, "cplus: could not store package file list in manifest\n");
                installed_modules_free(&next);
                sys_remove_tree(stage);
                free(staged_files);
                result = 1;
                continue;
            }
        }
        char new_dest[PATH_MAX];
        if (!installed_root_path(module_dir, plan->name, is_package,
                                 new_dest, sizeof new_dest)) {
            fprintf(stderr, "cplus: module path is too long for '%s'\n", plan->name);
            installed_modules_free(&next);
            if (is_package) sys_remove_tree(stage); else unlink(stage);
            free(staged_files);
            result = 1;
            continue;
        }
        if (update_staged_module(stage, is_package,
                                 plan->installed_path, plan->old_package,
                                 new_dest, is_package,
                                 manifest_path, &next, module_dir, plan->name)) {
            installed_modules_free(&installed);
            installed = next;
            if (same_release)
                printf("Updated metadata for %s %s\n", plan->name,
                       plan->latest.version);
            else
                printf("Updated %s %s -> %s\n", plan->name,
                       plan->old_version, plan->latest.version);
            char app_path[PATH_MAX];
            if (launcher_path(plan->name, app_path, sizeof app_path)) {
                if (plan->latest.app) {
                    int state = launcher_state(app_path, plan->name);
                    if (state == 2) {
                        fprintf(stderr,
                                "cplus: '%s' exists but is not a cplus launcher; "
                                "left unchanged\n", app_path);
                    } else if (!launcher_write(app_path, plan->name)) {
                        fprintf(stderr,
                                "cplus: module '%s' was updated, but its launcher "
                                "could not be refreshed\n", plan->name);
                        result = 1;
                    }
                } else {
                    launcher_remove_if_ours(app_path, plan->name);
                }
            }
        } else {
            installed_modules_free(&next);
            result = 1;
        }
        free(staged_files);
    }

    free(doc);
    sys_remove_tree(temp);
    update_plans_free(plans, plan_count);
    installed_modules_free(&installed);
    return result;
}

/* cplus list [--available]: tanpa flag, tampilkan modul terpasang pengguna
 * (versi dari manifest bila tersedia); dengan --available, tampilkan semua
 * modul registry dan tandai yang sudah terpasang. */
int package_list(int available) {
    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "cplus: HOME is not set; cannot find the user modules directory\n");
        return 1;
    }
    char module_dir[PATH_MAX];
    if (snprintf(module_dir, sizeof module_dir, "%s/.local/share/cplus/modules",
                 home) >= (int)sizeof module_dir) {
        fprintf(stderr, "cplus: module install path is too long\n");
        return 1;
    }

    if (!available) {
        Candidates candidates;
        memset(&candidates, 0, sizeof candidates);
        scan_cp_dir(&candidates, module_dir, 1);
        if (candidates.count == 0) {
            printf("No modules are installed.\n");
            candidates_free(&candidates);
            return 0;
        }
        qsort(candidates.items, (size_t)candidates.count,
              sizeof *candidates.items, cmp_candidate);

        char manifest_path[PATH_MAX];
        InstalledModules manifest;
        int have_manifest = 0;
        if (snprintf(manifest_path, sizeof manifest_path, "%s/%s", module_dir,
                     MODULE_MANIFEST) < (int)sizeof manifest_path &&
            installed_load(manifest_path, &manifest))
            have_manifest = 1;

        printf("Installed modules:\n");
        for (int i = 0; i < candidates.count; i++) {
            printf("  - %s", candidates.items[i].name);
            if (have_manifest) {
                InstalledModule *m = installed_find(&manifest, candidates.items[i].name);
                if (m) printf(" %s", m->version);
            }
            char app_path[PATH_MAX];
            if (launcher_path(candidates.items[i].name, app_path, sizeof app_path) &&
                launcher_state(app_path, candidates.items[i].name) == 1)
                printf(" (app)");
            printf("\n");
        }
        if (have_manifest) installed_modules_free(&manifest);
        candidates_free(&candidates);
        return 0;
    }

    char temp[PATH_MAX];
    char *doc = NULL;
    if (!fetch_registry_doc(&doc, temp)) return 1;
    RegistryEntryInfo *entries = NULL;
    int count = 0;
    if (!registry_entries(doc, &entries, &count)) {
        fprintf(stderr, "cplus: registry index has no readable modules list\n");
        free(doc);
        sys_remove_tree(temp);
        return 1;
    }
    printf("Available modules:\n");
    for (int i = 0; i < count; i++) {
        printf("  - %s", entries[i].name);
        if (entries[i].version[0]) printf(" %s", entries[i].version);
        if (entries[i].app) printf(" (app)");
        if (module_file_present(module_dir, entries[i].name))
            printf(" (installed)");
        printf("\n");
    }
    free(entries);
    free(doc);
    sys_remove_tree(temp);
    return 0;
}

/* cplus search TERM: cari modul registry berdasarkan nama atau deskripsi
 * (substring, tidak peka huruf besar/kecil). Field description dipakai bila
 * registry menyediakannya. */
int package_search(const char *term) {
    char temp[PATH_MAX];
    char *doc = NULL;
    if (!fetch_registry_doc(&doc, temp)) return 1;
    RegistryEntryInfo *entries = NULL;
    int count = 0;
    if (!registry_entries(doc, &entries, &count)) {
        fprintf(stderr, "cplus: registry index has no readable modules list\n");
        free(doc);
        sys_remove_tree(temp);
        return 1;
    }
    int found = 0;
    for (int i = 0; i < count; i++) {
        if (!contains_ci(entries[i].name, term) &&
            !contains_ci(entries[i].description, term))
            continue;
        printf("  - %s", entries[i].name);
        if (entries[i].version[0]) printf(" %s", entries[i].version);
        if (entries[i].app) printf(" (app)");
        if (entries[i].description[0]) printf(" -- %s", entries[i].description);
        printf("\n");
        found = 1;
    }
    if (!found) printf("No modules match '%s'.\n", term);
    free(entries);
    free(doc);
    sys_remove_tree(temp);
    return 0;
}

/* cplus show MODUL...: tampilkan detail modul dari manifest lokal, tanpa
 * jaringan. Metadata registry disimpan ke manifest saat install/update. */
int package_show(int name_count, char *const names[]) {
    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "cplus: HOME is not set; cannot find the user modules directory\n");
        return 1;
    }
    char module_dir[PATH_MAX], manifest_path[PATH_MAX];
    if (snprintf(module_dir, sizeof module_dir, "%s/.local/share/cplus/modules",
                 home) >= (int)sizeof module_dir ||
        snprintf(manifest_path, sizeof manifest_path, "%s/%s", module_dir,
                 MODULE_MANIFEST) >= (int)sizeof manifest_path) {
        fprintf(stderr, "cplus: module install path is too long\n");
        return 1;
    }
    InstalledModules manifest;
    if (!installed_load(manifest_path, &manifest)) return 1;

    int had_invalid = 0, had_missing = 0, printed = 0;
    for (int i = 0; i < name_count; i++) {
        const char *name = names[i];
        if (!valid_name(name) || strlen(name) > MODULE_NAME_MAX) {
            fprintf(stderr, "cplus: invalid module name '%s' (use an identifier: letters, numbers, '_')\n",
                    name ? name : "");
            had_invalid = 1;
            continue;
        }
        InstalledModule *m = installed_find(&manifest, name);
        int is_package = m ? m->package : 0;
        int found = 0;
        if (!m) found = installed_root_present(module_dir, name, &is_package);
        char module_path[PATH_MAX];
        if (!installed_root_path(module_dir, name, is_package,
                                 module_path, sizeof module_path)) {
            fprintf(stderr, "cplus: module path is too long for '%s'\n", name);
            had_missing = 1;
            continue;
        }
        struct stat st;
        int present = lstat(module_path, &st) == 0;
        if (!m) present = found && present;
        if (!present && !m) {
            fprintf(stderr, "cplus: module '%s' is not installed\n", name);
            had_missing = 1;
            continue;
        }
        if (printed) printf("\n");
        printed = 1;
        printf("Name: %s\n", name);
        if (m) {
            printf("Version: %s\n", m->version);
            printf("Status: %s\n", present ? "installed"
                                            : "missing (manifest entry is stale)");
            printf("Location: %s\n", module_path);
            printf("Type: %s\n", m->app ? "app" : "module");
            if (m->app) {
                char launcher[PATH_MAX];
                if (launcher_path(name, launcher, sizeof launcher)) {
                    if (launcher_state(launcher, name) == 1)
                        printf("Launcher: %s\n", launcher);
                    else
                        printf("Launcher: %s (not installed)\n", launcher);
                }
            }
            if (m->entry[0]) printf("Entry: %s\n", m->entry);
            if (m->git[0]) printf("Source: %s\n", m->git);
            printf("Commit: %s\n", m->commit);
            printf("Checksum: %s\n", m->checksum);
            if (present) {
                int clean = installed_module_clean(module_dir, m);
                printf("Local changes: %s\n",
                       clean ? "no"
                             : "yes (cplus update will skip without --force)");
            }
            if (m->requires_cplus[0])
                printf("Requires-Cplus: %s\n", m->requires_cplus);
            if (m->dep_count > 0) {
                printf("Dependencies: ");
                for (int j = 0; j < m->dep_count; j++)
                    printf("%s%s %s", j ? "; " : "",
                           m->deps[j].name, m->deps[j].constraint);
                printf("\n");
            }
            if (m->author[0]) printf("Author: %s\n", m->author);
            if (m->author_email[0]) printf("Author-email: %s\n", m->author_email);
            if (m->license[0]) printf("License: %s\n", m->license);
            if (m->description[0]) printf("Description: %s\n", m->description);
            if (!m->git[0] && !m->entry[0] && !m->description[0] &&
                !m->author[0] && !m->license[0] &&
                !m->requires_cplus[0] && m->dep_count == 0)
                printf("Metadata: unavailable (run 'cplus update %s' to refresh)\n", name);
        } else {
            printf("Status: installed (untracked; not in manifest)\n");
            printf("Location: %s\n", module_path);
        }
    }
    installed_modules_free(&manifest);
    if (had_invalid) return 2;
    return had_missing ? 1 : 0;
}
