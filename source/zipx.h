#ifndef ZIPX_H
#define ZIPX_H
#include <stddef.h>

/* Unpacks a .zip file onto the SD card. Only plain zip files are handled: stored or deflated entries, no
   encryption, no zip64. Every name is checked before anything is written, and a name that would leave the target
   folder (.., an absolute path, a drive letter, a backslash trick) makes the whole file get refused. */

typedef struct {
    int files;               /* files written */
    int total;               /* files in the archive */
    long long bytes;         /* bytes written */
    char err[120];           /* reason, when zip_extract returns non-zero */
} ZipInfo;

/* Called once for every folder or file that is created: kind is 'd' or 'f', rel is the path below root. */
typedef void (*zip_log_fn)(void *ctx, char kind, const char *rel);
typedef void (*zip_prog_fn)(int done, int total);

/* root must end with a slash. folder (may be NULL) is the app's folder name below apps/. When a zip has nothing under
   apps/ at its top, it is used to find the app inside: W/apps/... loses the W, W/folder/boot.dol goes to apps/folder/, and so does W/boot.dol.
   Returns 0 on success. *cancel (may be NULL) stops the work when it turns non-zero. */
extern int zip_theme;            /* set while a Homebrew Channel theme is unpacked */
int zip_extract(const char *zip_path, const char *root, const char *folder, zip_log_fn log, void *ctx, zip_prog_fn prog, volatile int *cancel, ZipInfo *info);

/* Is this a name zip_extract would accept? Writes the cleaned version (forward slashes) to out. */
int zip_name_ok(const char *in, char *out, size_t outlen);
#endif
