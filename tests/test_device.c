/* 1.2.17: "Videos on the Vita" and "All folders" on a PC: the folders are in a temporary one (T/ux0, T/uma0...).
 * device_part.h / access_part.h: cut out of src/app/device.c and access.c (tests/run_device_test.py). */
#define _GNU_SOURCE
#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define DATA_DIR "ux0:data/VitaIPTV"
typedef int SceUID;
typedef struct { unsigned st_mode; long long st_size; } SceIoStat;
typedef struct { SceIoStat d_stat; char d_name[256]; } SceIoDirent;
#define SCE_S_ISDIR(m) ((m) == 1)
enum { SCE_O_WRONLY = O_WRONLY, SCE_O_CREAT = O_CREAT, SCE_O_TRUNC = O_TRUNC };
static char T_[300];
static const char *closed[] = { "ux0:picture", "ux0:license", NULL };
static int full, opened;                    /* full: the "unsafe" rights */
static DIR *dirs[64];
static char dirp[64][900];
static void map(char *o, size_t n, const char *p) { const char *c = strchr(p, ':'); assert(c); snprintf(o, n, "%s/%.*s/%s", T_, (int)(c - p), p, c + 1); }
static int is_closed(const char *p)
{
    for (int i = 0; !full && closed[i]; i++) { size_t n = strlen(closed[i]); if (!strncmp(p, closed[i], n) && (!p[n] || p[n] == '/')) return 1; }
    return 0;
}
static int sceIoDopen(const char *p)
{
    char m[900];
    if (is_closed(p)) return (int)0x80010001;
    map(m, sizeof m, p);
    for (int i = 1; i < 64; i++) if (!dirs[i]) { if (!(dirs[i] = opendir(m))) return (int)0x80010002; snprintf(dirp[i], sizeof dirp[i], "%s", m); opened++; return i; }
    assert(!"too many folders open");
    return -1;
}
static int sceIoDclose(int d) { assert(d > 0 && d < 64 && dirs[d]); closedir(dirs[d]); dirs[d] = NULL; opened--; return 0; }
static int sceIoDread(int d, SceIoDirent *e)
{
    assert(d > 0 && d < 64 && dirs[d]);
    struct dirent *x;
    do x = readdir(dirs[d]); while (x && (!strcmp(x->d_name, ".") || !strcmp(x->d_name, "..")));
    if (!x) return 0;
    char p[1300];
    struct stat s;
    snprintf(p, sizeof p, "%s/%s", dirp[d], x->d_name);
    assert(stat(p, &s) == 0);
    snprintf(e->d_name, sizeof e->d_name, "%s", x->d_name);
    e->d_stat.st_mode = S_ISDIR(s.st_mode) ? 1 : 2;
    e->d_stat.st_size = s.st_size;
    return 1;
}
static int sceIoGetstat(const char *p, SceIoStat *s) { char m[900]; struct stat x; (void)s; map(m, sizeof m, p); return stat(m, &x) ? -1 : 0; }
static int sceIoOpen(const char *p, int f, int md) { char m[900]; map(m, sizeof m, p); return open(m, f, md); }
static int sceIoClose(int f) { return close(f); }
static int sceIoRemove(const char *p) { char m[900]; map(m, sizeof m, p); return remove(m); }
static int sceAppUtilPhotoMount(void) { return 0; }
static int sceAppUtilMusicMount(void) { return 0; }
static jmp_buf ended;                       /* (the Vita ends the program that started the other one) */
static int sceKernelDelayThread(unsigned us) { (void)us; longjmp(ended, 1); }
static unsigned now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
static void plog(const char *f, ...) { (void)f; }
static void plog_flush(void) {}
static struct { int all_folders; } settings;
static int saved, execs, exec_rc;
static char exec_what[64];
static void save_settings(void) { saved++; }
static int sceAppMgrLoadExec(const char *p, char *const a[], const void *o) { (void)a; (void)o; execs++; snprintf(exec_what, sizeof exec_what, "%s", p); return exec_rc; }
#include "access_part.h"
#include "device_part.h"
static int place(const char *path) { for (int i = 0; i < dev_nplaces; i++) if (!strcmp(dev_places[i].path, path)) return i; return -1; }
static int row(const char *name) { for (int i = 0; i < devn; i++) if (!strcmp(devv[i].name, name)) return i; return -1; }
int main(int argc, char **argv)
{
    assert(argc > 1);
    snprintf(T_, sizeof T_, "%s", argv[1]);
    /* access: off; on and it works; on and it does not; the other program never ran */
    acc_start(0); assert(!acc_full && !execs && !acc_failed);
    settings.all_folders = 1; exec_rc = -5;
    acc_start(0); assert(execs == 1 && !strcmp(exec_what, "app0:full.bin") && !settings.all_folders && saved == 1 && acc_failed && !acc_marked());
    settings.all_folders = 1; acc_failed = 0; exec_rc = 0;
    if (!setjmp(ended)) { acc_exec(1); assert(!"still running"); }
    assert(acc_marked());      /* (here the other program would run: without the rights) */
    acc_start(acc_marked()); assert(execs == 2 && !settings.all_folders && acc_failed && !acc_marked());
    settings.all_folders = 1; acc_failed = 0;
    if (!setjmp(ended)) { acc_exec(1); assert(!"still running"); }
    full = 1;
    acc_start(acc_marked()); assert(execs == 3 && acc_full && settings.all_folders && !acc_failed && !acc_marked());
    full = 0; acc_full = 0; settings.all_folders = 0;
    /* the places */
    dev_find_places();
    assert(place("*") == 0 && place("ux0:picture") < 0 && place("photo0:") > 0 && place("ux0:") > 0 && place("uma0:") > 0 && place("imc0:") < 0);
    /* folder by folder; the system's ones only when asked for */
    dev_open_place(place("ux0:"));
    assert(row("app") < 0 && row("video") >= 0 && row("data") >= 0 && row("film.mkv") >= 0 && row("note.txt") < 0);
    dev_hidden = 1; dev_read(); assert(row("app") >= 0); dev_hidden = 0;
    snprintf(dev_path, sizeof dev_path, "ux0:picture"); dev_read(); assert(devn == 0 && dev_err == (int)0x80010001);
    /* all videos */
    dev_open_place(0);
    assert(dev_all() && dev_finding);
    for (int k = 0; dev_finding && k < 100000; k++) dev_find_step();
    dev_read();
    assert(!dev_finding && dev_find_done && opened == 0);
    for (int i = 0; i < devn; i++) { char p[400]; dev_path_of(p, sizeof p, i); printf("  %s\n", p); assert(!strstr(p, "ux0:app/") && !strstr(p, "small")); }
    assert(row("film.mkv") >= 0 && row("cam.mp4") >= 0 && row("deep.avi") >= 0 && row("card.ts") >= 0 && row("song.mp3") < 0 && row("game.mp4") < 0);
    assert(devn == atoi(argv[2]));
    /* leaving in the middle closes every folder */
    dev_find_start(); dev_fstack[0].d = sceIoDopen("ux0:"); snprintf(dev_fstack[0].path, 10, "ux0:"); dev_fdepth = 1; dev_find_stop(); assert(opened == 0 && !dev_finding);
    assert(dev_system_path("ur0:tai/x.mp4") && dev_system_path("ux0:app/PCSE1/v.mp4") && dev_system_path("ux0:/app/v.mp4") && !dev_system_path("ux0:video/a.mp4") && !dev_system_path("ux0:application/a.mp4") && !dev_system_path("ux0:a.mp4") && !dev_system_path("photo0:CAMERA/a.mp4"));
    printf("all device tests passed\n");
    return 0;
}
