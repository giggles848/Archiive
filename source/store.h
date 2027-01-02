#ifndef STORE_H
#define STORE_H
#include <stdbool.h>
#include <stddef.h>
/* Everything Archiive saves lives on the SD card under sd:/apps/archiive. Nothing personal is sent anywhere but archive.org. */
#define APP_VERSION "0.3"        /* also in app/meta.xml */
#define ROOT      "sd:/apps/archiive"
#define DL_DIR    ROOT "/downloads"   /* default only; the real folder is dl_dir */
#define UP_DIR    ROOT "/upload"
bool store_init(void);                 /* mounts SD, makes folders; false if no SD card */
bool store_ok(void);
void mkdirs(const char *path);
/* settings */
extern int set_avsync;             /* video: milliseconds the picture is moved earlier (+) or later (-) against the sound, -300 to 300 */
extern int set_padx, set_pady;         /* screen margins in percent (0 to 15), -1 = not chosen yet, a default is used */
extern int set_dark;                   /* 1 = dark theme, 0 = light */
extern int set_music;                  /* background music on or off */
extern int set_volume;                 /* 0..5 */
extern int set_clicks;                 /* 0/1 */
extern char dl_dir[160];               /* where downloads are saved (chosen by the user) */
int  list_subdirs(const char *path, char names[][48], int max);
void settings_load(void); void settings_save(void);
/* account keys (S3 access/secret from archive.org). Stored on the SD card only. */
extern char keys_access[48], keys_secret[48], keys_user[64], keys_profile[64];
bool keys_load(void); bool keys_save(void); void keys_forget(void);
/* simple id/title lists: favorites and history */
#define LIST_MAX 60
typedef struct { char id[100], title[72]; } Entry;
typedef struct { Entry e[LIST_MAX]; int n; const char *file; } EList;
void elist_load(EList *l, const char *file); void elist_save(EList *l);
bool elist_has(EList *l, const char *id);
void elist_add_front(EList *l, const char *id, const char *title);   /* moves to front if present */
void elist_remove(EList *l, const char *id);
extern EList favs, hist;
/* folder listing */
typedef struct { char path[200]; char label[90]; long long size; } DFile;
int  list_downloads(DFile *out, int max);
int  list_upload_files(DFile *out, int max);
void safe_name(const char *in, char *out, size_t n);   /* letters, digits, . _ - only */
#endif
