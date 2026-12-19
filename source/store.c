#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <fat.h>
#include "store.h"

static bool sd_ok = false;
int set_volume = 4, set_clicks = 1, set_music = 1, set_dark = 0, set_padx = -1, set_pady = -1, set_avsync = 0;
char dl_dir[160] = DL_DIR;
char keys_access[48], keys_secret[48], keys_user[64], keys_profile[64];
EList favs = { .file = ROOT "/favorites.txt" }, hist = { .file = ROOT "/history.txt" };

void mkdirs(const char *path)
{
    char tmp[256]; snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 4; *p; p++) if (*p == '/') { *p = 0; mkdir(tmp, 0777); *p = '/'; }
    mkdir(tmp, 0777);
}
bool store_init(void)
{
    if (!fatInitDefault()) return false;
    mkdirs(DL_DIR); mkdirs(UP_DIR);
    struct stat st; sd_ok = (stat(DL_DIR, &st) == 0);
    if (sd_ok) { settings_load(); mkdirs(dl_dir); if (stat(dl_dir, &st) || !S_ISDIR(st.st_mode)) snprintf(dl_dir, sizeof dl_dir, "%s", DL_DIR); elist_load(&favs, favs.file); elist_load(&hist, hist.file); keys_load(); }
    return sd_ok;
}
bool store_ok(void) { return sd_ok; }

void settings_load(void)
{
    FILE *f = fopen(ROOT "/settings.txt", "r"); if (!f) return; char ln[200];
    while (fgets(ln, sizeof ln, f)) { int v; { size_t q = strlen(ln); while (q && (ln[q - 1] == '\n' || ln[q - 1] == '\r')) ln[--q] = 0; if (!strncmp(ln, "dldir=sd:/", 10) && !strstr(ln, "..") && strlen(ln + 6) < sizeof dl_dir && strlen(ln + 6) > 4) snprintf(dl_dir, sizeof dl_dir, "%s", ln + 6); } if (sscanf(ln, "volume=%d", &v) == 1 && v >= 0 && v <= 5) set_volume = v; if (sscanf(ln, "clicks=%d", &v) == 1) set_clicks = v ? 1 : 0; if (sscanf(ln, "music=%d", &v) == 1) set_music = v ? 1 : 0; if (sscanf(ln, "theme=%d", &v) == 1) set_dark = v ? 1 : 0; if (sscanf(ln, "marginx=%d", &v) == 1 && v >= 0 && v <= 15) set_padx = v; if (sscanf(ln, "marginy=%d", &v) == 1 && v >= 0 && v <= 15) set_pady = v; if (sscanf(ln, "avsync=%d", &v) == 1 && v >= -300 && v <= 300) set_avsync = v; }
    fclose(f);
}
void settings_save(void) { if (!sd_ok) return; FILE *f = fopen(ROOT "/settings.txt", "w"); if (!f) return; fprintf(f, "volume=%d\nclicks=%d\nmusic=%d\ntheme=%d\nmarginx=%d\nmarginy=%d\navsync=%d\ndldir=%s\n", set_volume, set_clicks, set_music, set_dark, set_padx < 0 ? 0 : set_padx, set_pady < 0 ? 0 : set_pady, set_avsync, dl_dir); fclose(f); }

static void chomp(char *s) { size_t n = strlen(s); while (n && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0; }
bool keys_load(void)
{
    keys_access[0] = keys_secret[0] = keys_user[0] = keys_profile[0] = 0;
    FILE *f = fopen(ROOT "/keys.txt", "r"); if (!f) return false;
    bool ok = fgets(keys_access, sizeof keys_access, f) && fgets(keys_secret, sizeof keys_secret, f); if (ok) { if (fgets(keys_user, sizeof keys_user, f)) fgets(keys_profile, sizeof keys_profile, f); }
    fclose(f); chomp(keys_access); chomp(keys_secret); chomp(keys_user); chomp(keys_profile);
    if (!ok || !keys_access[0] || !keys_secret[0]) { keys_access[0] = keys_secret[0] = keys_user[0] = keys_profile[0] = 0; return false; }
    return true;
}
bool keys_save(void) { FILE *f = fopen(ROOT "/keys.txt", "w"); if (!f) return false; fprintf(f, "%s\n%s\n%s\n%s\n", keys_access, keys_secret, keys_user, keys_profile); fclose(f); return true; }
void keys_forget(void) { remove(ROOT "/keys.txt"); keys_access[0] = keys_secret[0] = keys_user[0] = keys_profile[0] = 0; }

void elist_load(EList *l, const char *file)
{
    l->n = 0; l->file = file; FILE *f = fopen(file, "r"); if (!f) return; char ln[240];
    while (l->n < LIST_MAX && fgets(ln, sizeof ln, f)) {
        chomp(ln); char *t = strchr(ln, '\t'); if (!t) continue; *t++ = 0;
        snprintf(l->e[l->n].id, sizeof l->e[0].id, "%s", ln); snprintf(l->e[l->n].title, sizeof l->e[0].title, "%s", t); l->n++;
    }
    fclose(f);
}
void elist_save(EList *l) { if (!sd_ok) return; FILE *f = fopen(l->file, "w"); if (!f) return; for (int i = 0; i < l->n; i++) fprintf(f, "%s\t%s\n", l->e[i].id, l->e[i].title); fclose(f); }
bool elist_has(EList *l, const char *id) { for (int i = 0; i < l->n; i++) if (!strcmp(l->e[i].id, id)) return true; return false; }
void elist_remove(EList *l, const char *id)
{
    for (int i = 0; i < l->n; i++) if (!strcmp(l->e[i].id, id)) { memmove(&l->e[i], &l->e[i + 1], (l->n - i - 1) * sizeof l->e[0]); l->n--; break; }
}
void elist_add_front(EList *l, const char *id, const char *title)
{
    elist_remove(l, id); if (l->n >= LIST_MAX) l->n = LIST_MAX - 1;
    memmove(&l->e[1], &l->e[0], l->n * sizeof l->e[0]); snprintf(l->e[0].id, sizeof l->e[0].id, "%s", id); snprintf(l->e[0].title, sizeof l->e[0].title, "%s", title); l->n++;
}
void safe_name(const char *in, char *out, size_t n)
{
    size_t o = 0; for (; *in && o + 1 < n; in++) { unsigned char c = *in; out[o++] = ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' || c == '-') ? c : '_'; }
    out[o] = 0; if (!strcmp(out, ".") || !strcmp(out, "..")) snprintf(out, n, "file");
}
static int scan_dir(const char *dir, const char *label_prefix, DFile *out, int max, int n, int depth)
{
    DIR *d = opendir(dir); if (!d) return n; struct dirent *e;
    while (n < max && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[220]; if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p) continue; struct stat st; if (stat(p, &st)) continue;   /* skip names that do not fit rather than open a cut-off path */
        if (S_ISDIR(st.st_mode)) { char lp[100]; snprintf(lp, sizeof lp, "%s%s/", label_prefix, e->d_name); if (depth < 2) n = scan_dir(p, lp, out, max, n, depth + 1); }
        else { if (strlen(p) >= sizeof out[n].path) continue; snprintf(out[n].path, sizeof out[n].path, "%s", p); snprintf(out[n].label, sizeof out[n].label, "%s%s", label_prefix, e->d_name); out[n].size = (long long)st.st_size; n++; }
    }
    closedir(d); return n;
}
int list_downloads(DFile *out, int max) { return scan_dir(dl_dir, "", out, max, 0, 0); }
int list_upload_files(DFile *out, int max) { return scan_dir(UP_DIR, "", out, max, 0, 0); }
static int cmp_names(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }
int list_subdirs(const char *path, char names[][48], int max)
{
    DIR *d = opendir(path); if (!d) return 0; struct dirent *e; int n = 0;
    while (n < max && (e = readdir(d))) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 48) continue;
        char p[260]; snprintf(p, sizeof p, "%s/%s", path, e->d_name); struct stat s; if (stat(p, &s) || !S_ISDIR(s.st_mode)) continue;
        snprintf(names[n++], 48, "%s", e->d_name);
    }
    closedir(d); qsort(names, n, 48, cmp_names); return n;
}
