#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include "zipx.h"

#define MAX_ENTRIES   8000
#define MAX_CD_BYTES  (2 * 1024 * 1024)
#define MAX_TOTAL     (2048LL * 1024 * 1024)      /* everything a single package may unpack to */
#define MAX_NAME      200
#define BUF           16384

static uint16_t u16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t u32(const unsigned char *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static int fail(ZipInfo *i, const char *msg, const char *detail)
{
    if (detail) snprintf(i->err, sizeof i->err, "%s: %.60s", msg, detail); else snprintf(i->err, sizeof i->err, "%s", msg);
    return -1;
}

int zip_theme;

int zip_name_ok(const char *in, char *out, size_t outlen)
{
    size_t n = strlen(in), o = 0;
    if (n == 0 || n >= MAX_NAME || n >= outlen) return 0;
    for (size_t k = 0; k < n; k++) {
        unsigned char c = (unsigned char)in[k];
        if (c < 32 || c == 127 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return 0;
        out[o++] = c == '\\' ? '/' : (char)c;
    }
    out[o] = 0;
    if (out[0] == '/') return 0;
    /* every part between slashes is checked on its own */
    const char *p = out;
    while (*p) {
        const char *e = strchr(p, '/'); size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == 0) { if (!e) break; return 0; }                 /* an empty part ("a//b") */
        if ((len == 1 && p[0] == '.') || (len == 2 && p[0] == '.' && p[1] == '.')) return 0;
        if (!e) break;
        p = e + 1;
    }
    return 1;
}

/* Makes every folder on the way to rel (a file or folder path). New folders are reported to the log. */
static int make_dirs(const char *root, const char *rel, int with_last, zip_log_fn log, void *ctx)
{
    char path[512], part[MAX_NAME + 4];
    size_t rl = strlen(rel);
    for (size_t i = 0; i <= rl; i++) {
        if (rel[i] != '/' && !(rel[i] == 0 && with_last)) continue;
        if (i == 0) continue;
        memcpy(part, rel, i); part[i] = 0;
        snprintf(path, sizeof path, "%s%s", root, part);
        struct stat st;
        if (stat(path, &st) == 0) { if (!S_ISDIR(st.st_mode)) return -1; continue; }
        if (mkdir(path, 0777) != 0) return -1;
        if (log) log(ctx, 'd', part);
    }
    return 0;
}

typedef struct { char name[MAX_NAME + 8]; uint32_t crc, csize, usize, off; uint16_t method; int is_dir; int skip; } Ent;

static int is_boot(const char *s) { return !strcasecmp(s, "boot.dol") || !strcasecmp(s, "boot.elf"); }

/* Works out where the app sits in the zip. strip is the leading part to drop (entries outside it are left out) and add
   is put in its place. Both stay empty when the zip already unpacks onto the card, or when it is not clear.
   */
static void find_layout(const Ent *ent, unsigned count, const char *folder, char *strip, size_t sn, char *add, size_t an)
{
    char want[80], dir[MAX_NAME + 8] = "", wrap[MAX_NAME + 8] = "", bare[MAX_NAME + 8] = "";
    int dirs = 0, wraps = 0, bares = 0;
    strip[0] = add[0] = 0;
    if (!folder || !folder[0]) return;
    for (unsigned i = 0; i < count; i++)
        if (!ent[i].skip && !strncasecmp(ent[i].name, "apps/", 5)) return;
    snprintf(want, sizeof want, "apps/%s/", folder);
    for (unsigned i = 0; i < count; i++) {
        const Ent *z = &ent[i];
        if (z->skip || z->is_dir) continue;
        const char *s = strchr(z->name, '/');
        if (!s || (is_boot(s + 1))) {                                      /* boot.dol, or W/boot.dol */
            if (!s && !is_boot(z->name)) continue;
            int len = s ? (int)(s - z->name) + 1 : 0;
            if (dirs && ((int)strlen(dir) != len || strncasecmp(dir, z->name, (size_t)len))) dirs++;
            else if (!dirs) { snprintf(dir, sizeof dir, "%.*s", len, z->name); dirs = 1; }
        } else if (!strncasecmp(s + 1, want, strlen(want)) && is_boot(s + 1 + strlen(want))) {   /* W/apps/folder/boot.dol */
            int len = (int)(s - z->name) + 1;
            if (wraps && ((int)strlen(wrap) != len || strncasecmp(wrap, z->name, (size_t)len))) wraps++;
            else if (!wraps) { snprintf(wrap, sizeof wrap, "%.*s", len, z->name); wraps = 1; }
        } else if (!strncasecmp(s + 1, want + 5, strlen(want + 5)) && is_boot(s + 1 + strlen(want + 5))) {   /* W/folder/boot.dol */
            int len = (int)(s - z->name) + 1;
            if (bares && ((int)strlen(bare) != len || strncasecmp(bare, z->name, (size_t)len))) bares++;
            else if (!bares) { snprintf(bare, sizeof bare, "%.*s", len, z->name); bares = 1; }
        }
    }
    if (wraps == 1) snprintf(strip, sn, "%s", wrap);
    else if (!wraps && dirs == 1) { snprintf(strip, sn, "%s", dir); snprintf(add, an, "%s", want); }
    else if (!wraps && !dirs && bares == 1) { snprintf(strip, sn, "%s", bare); snprintf(add, an, "apps/"); }
}

int zip_extract(const char *zip_path, const char *root, const char *folder, zip_log_fn log, void *ctx, zip_prog_fn prog, volatile int *cancel, ZipInfo *info)
{
    memset(info, 0, sizeof *info);
    FILE *f = fopen(zip_path, "rb");
    if (!f) return fail(info, "Can't open the downloaded file", NULL);
    unsigned char *cd = NULL; Ent *ent = NULL; unsigned char *buf = NULL, *obuf = NULL; int rc = -1;

    fseek(f, 0, SEEK_END); long fsz = ftell(f);
    if (fsz < 22) { fail(info, "This isn't a zip file", NULL); goto done; }
    long tail = fsz < 65557 ? fsz : 65557;
    unsigned char *t = malloc((size_t)tail);
    if (!t) { fail(info, "Out of memory", NULL); goto done; }
    fseek(f, fsz - tail, SEEK_SET);
    if (fread(t, 1, (size_t)tail, f) != (size_t)tail) { free(t); fail(info, "Can't read the downloaded file", NULL); goto done; }
    long e = -1;
    for (long i = tail - 22; i >= 0; i--) if (t[i] == 'P' && t[i + 1] == 'K' && t[i + 2] == 5 && t[i + 3] == 6) { e = i; break; }
    if (e < 0) { free(t); fail(info, "This isn't a zip file", NULL); goto done; }
    unsigned count = u16(t + e + 10), cdsize = u32(t + e + 12), cdoff = u32(t + e + 16);
    free(t);
    if (count == 0xFFFF || cdsize == 0xFFFFFFFFu || cdoff == 0xFFFFFFFFu) { fail(info, "Zip64 files are not supported", NULL); goto done; }
    if (count == 0 || count > MAX_ENTRIES) { fail(info, "The zip file has an odd number of entries", NULL); goto done; }
    if (cdsize > MAX_CD_BYTES || (long long)cdoff + cdsize > fsz) { fail(info, "The zip file is damaged", NULL); goto done; }
    cd = malloc(cdsize ? cdsize : 1); ent = calloc(count, sizeof *ent);
    buf = malloc(BUF); obuf = malloc(BUF);
    if (!cd || !ent || !buf || !obuf) { fail(info, "Out of memory", NULL); goto done; }
    fseek(f, cdoff, SEEK_SET);
    if (fread(cd, 1, cdsize, f) != cdsize) { fail(info, "The zip file is damaged", NULL); goto done; }

    /* first pass: read and check every entry before anything is written */
    unsigned pos = 0; long long total = 0; int nfiles = 0;
    for (unsigned i = 0; i < count; i++) {
        if (pos + 46 > cdsize || u32(cd + pos) != 0x02014b50u) { fail(info, "The zip file is damaged", NULL); goto done; }
        const unsigned char *h = cd + pos;
        unsigned flags = u16(h + 8), nlen = u16(h + 28), elen = u16(h + 30), clen = u16(h + 32);
        if (pos + 46 + nlen + elen + clen > cdsize) { fail(info, "The zip file is damaged", NULL); goto done; }
        Ent *z = &ent[i];
        z->method = u16(h + 10); z->crc = u32(h + 16); z->csize = u32(h + 20); z->usize = u32(h + 24); z->off = u32(h + 42);
        char raw[MAX_NAME + 8];
        if (nlen >= MAX_NAME) { fail(info, "A file name in the zip is too long", NULL); goto done; }
        memcpy(raw, h + 46, nlen); raw[nlen] = 0;
        pos += 46 + nlen + elen + clen;
        z->is_dir = nlen && raw[nlen - 1] == '/';
        if (!strncmp(raw, "__MACOSX/", 9) || strstr(raw, ".DS_Store")) { z->skip = 1; continue; }
        char clean[MAX_NAME + 8], trimmed[MAX_NAME + 8];
        snprintf(trimmed, sizeof trimmed, "%s", raw);
        if (z->is_dir) trimmed[strlen(trimmed) - 1] = 0;
        if (!trimmed[0]) { z->skip = 1; continue; }
        /* The SD card cannot hold a ? in a name. Some zips have one where a letter was lost, so it becomes _. */
        for (char *p = trimmed; *p; p++) if (*p == '?') *p = '_';
        if (!zip_name_ok(trimmed, clean, sizeof clean)) { fail(info, "Refused: unsafe file name", raw); goto done; }
        snprintf(z->name, sizeof z->name, "%s", clean);
        if (z->is_dir) continue;
        if (flags & 1) { fail(info, "Encrypted zip files are not supported", NULL); goto done; }
        if (z->method != 0 && z->method != 8) { fail(info, "Unsupported compression in", raw); goto done; }
        if (z->usize == 0xFFFFFFFFu || z->csize == 0xFFFFFFFFu) { fail(info, "Zip64 files are not supported", NULL); goto done; }
        total += z->usize; nfiles++;
        if (total > MAX_TOTAL) { fail(info, "The package is bigger than the app will unpack", NULL); goto done; }
    }
    if (nfiles == 0) { fail(info, "The zip file has no files in it", NULL); goto done; }

    char strip[MAX_NAME + 8], add[80];
    if (zip_theme) {
        /* A Homebrew Channel theme: theme.zip and the two files that sit beside it go into the app's folder. */
        int at = -1;
        for (unsigned i = 0; i < count && at < 0; i++) { const char *s = strrchr(ent[i].name, '/'); if (!ent[i].skip && !ent[i].is_dir && !strcasecmp(s ? s + 1 : ent[i].name, "theme.zip")) at = (int)i; }
        if (at < 0) { fail(info, "There is no theme.zip in this file", NULL); goto done; }
        size_t dl = strlen(ent[at].name) - 9;
        for (unsigned i = 0; i < count; i++) {
            Ent *z = &ent[i];
            const char *rest = !z->skip && !z->is_dir && !strncasecmp(z->name, ent[at].name, dl) ? z->name + dl : "";
            if (strcasecmp(rest, "theme.zip") && strcasecmp(rest, "meta.xml") && strcasecmp(rest, "icon.png")) z->skip = 1;
        }
        snprintf(strip, sizeof strip, "%.*s", (int)dl, ent[at].name);
        snprintf(add, sizeof add, "apps/%s/", folder);
    } else find_layout(ent, count, folder, strip, sizeof strip, add, sizeof add);
    if (strip[0] || add[0]) {
        size_t sl = strlen(strip);
        nfiles = 0;
        for (unsigned i = 0; i < count; i++) {
            Ent *z = &ent[i];
            if (z->skip) continue;
            if (strncasecmp(z->name, strip, sl) || !z->name[sl]) { z->skip = 1; continue; }
            char moved[sizeof add + sizeof z->name], clean[MAX_NAME + 8];
            snprintf(moved, sizeof moved, "%s%s", add, z->name + sl);
            if (!zip_name_ok(moved, clean, sizeof clean)) { fail(info, "Refused: unsafe file name", z->name); goto done; }
            snprintf(z->name, sizeof z->name, "%s", clean);
            if (!z->is_dir) nfiles++;
        }
    }
    info->total = nfiles;

    /* second pass: write */
    int done_files = 0;
    for (unsigned i = 0; i < count; i++) {
        Ent *z = &ent[i];
        if (z->skip) continue;
        if (cancel && *cancel) { fail(info, "Stopped", NULL); goto done; }
        if (z->is_dir) { if (make_dirs(root, z->name, 1, log, ctx)) { fail(info, "Can't make folder", z->name); goto done; } continue; }
        if (make_dirs(root, z->name, 0, log, ctx)) { fail(info, "Can't make a folder for", z->name); goto done; }
        unsigned char lh[30];
        fseek(f, z->off, SEEK_SET);
        if (fread(lh, 1, 30, f) != 30 || u32(lh) != 0x04034b50u) { fail(info, "The zip file is damaged", z->name); goto done; }
        long dstart = (long)z->off + 30 + u16(lh + 26) + u16(lh + 28);
        if ((long long)dstart + z->csize > fsz) { fail(info, "The zip file is damaged", z->name); goto done; }
        fseek(f, dstart, SEEK_SET);
        char final_path[512], tmp_path[520];
        snprintf(final_path, sizeof final_path, "%s%s", root, z->name);
        snprintf(tmp_path, sizeof tmp_path, "%s.dtmp", final_path);
        struct stat st;
        if (stat(final_path, &st) == 0 && S_ISDIR(st.st_mode)) { fail(info, "A folder is in the way of", z->name); goto done; }
        FILE *o = fopen(tmp_path, "wb");
        if (!o) { fail(info, "Can't write (is the SD card full or locked?)", z->name); goto done; }
        z_stream zs; int zinit = 0; memset(&zs, 0, sizeof zs);
        if (z->method == 8) { if (inflateInit2(&zs, -15) != Z_OK) { fclose(o); remove(tmp_path); fail(info, "Out of memory", NULL); goto done; } zinit = 1; }
        uint32_t crc = crc32(0, NULL, 0); unsigned long long written = 0; uint32_t left = z->csize; int bad = 0; int zret = Z_OK;
        while (left > 0 || (z->method == 8 && zret != Z_STREAM_END && !bad)) {
            if (cancel && *cancel) { bad = 3; break; }
            unsigned n = left > BUF ? BUF : left;
            if (n && fread(buf, 1, n, f) != n) { bad = 1; break; }
            left -= n;
            if (z->method == 0) {
                if (written + n > z->usize) { bad = 2; break; }
                if (fwrite(buf, 1, n, o) != n) { bad = 4; break; }
                crc = crc32(crc, buf, n); written += n;
                continue;
            }
            zs.next_in = buf; zs.avail_in = n;
            do {
                zs.next_out = obuf; zs.avail_out = BUF;
                zret = inflate(&zs, Z_NO_FLUSH);
                if (zret != Z_OK && zret != Z_STREAM_END && zret != Z_BUF_ERROR) { bad = 1; break; }
                unsigned have = BUF - zs.avail_out;
                if (written + have > z->usize) { bad = 2; break; }       /* more data than the header promised */
                if (have) { if (fwrite(obuf, 1, have, o) != have) { bad = 4; break; } crc = crc32(crc, obuf, have); written += have; }
                if (zret == Z_STREAM_END) break;
            } while (zs.avail_in > 0 || zs.avail_out == 0);
            if (bad) break;
            if (zret == Z_STREAM_END) break;
            if (left == 0 && zs.avail_in == 0 && zret != Z_STREAM_END) { bad = 1; break; }
        }
        if (zinit) inflateEnd(&zs);
        if (fclose(o) != 0 && !bad) bad = 4;
        if (!bad && (written != z->usize || crc != z->crc)) bad = 5;
        if (bad) {
            remove(tmp_path);
            fail(info, bad == 3 ? "Stopped" : bad == 4 ? "Can't write (is the SD card full or locked?)" : bad == 5 ? "A file didn't match its checksum" : "The zip file is damaged", bad == 3 ? NULL : z->name);
            goto done;
        }
        remove(final_path);
        if (rename(tmp_path, final_path) != 0) { remove(tmp_path); fail(info, "Can't replace", z->name); goto done; }
        if (log) log(ctx, 'f', z->name);
        info->files++; info->bytes += (long long)written;
        done_files++; if (prog) prog(done_files, nfiles);
    }
    rc = 0;
done:
    fclose(f); free(cd); free(ent); free(buf); free(obuf);
    return rc;
}
