/* VitaIPTV: part of main.c - 1.2.17: "All folders" (Settings).
 * Not built on its own: main.c includes the parts in order (1.2.1).
 *
 * The Vita gives a homebrew program its rights when the program is loaded, from a mark in its file: an app cannot change its own. The
 * VPK holds the same program twice: eboot.bin ("safe") and full.bin ("unsafe": nearly every folder, when the user has turned on
 * "Enable Unsafe Homebrew" in the HENkaku settings). The app always starts as eboot.bin; with the setting on it starts full.bin in
 * its place, at once. A file notes that a start was tried: if the next start finds it and the folders are still closed (the
 * setting of HENkaku is off, or full.bin did not run), the setting is turned off again, so the app cannot lock itself out. */
#define ACC_MARK DATA_DIR "/full_start.txt"
#define ACC_PROBE "ux0:picture"                 /* closed to "safe" programs (0x80010001: not permitted) */
static int acc_full;                            /* 1: the closed folders are open to this run */
static int acc_failed;                          /* the setting could not be carried out (said once on the home screen) */
static int acc_restart;                         /* 1 / 2: leave the app and start as eboot.bin / full.bin */

static int acc_marked(void) { SceIoStat s; return sceIoGetstat(ACC_MARK, &s) >= 0; }
static int acc_open(void)
{
    SceUID d = sceIoDopen(ACC_PROBE);
    if (d < 0 && d != (SceUID)0x80010001) d = sceIoDopen("ux0:license");   /* (no such folder there: another closed one) */
    if (d >= 0) sceIoDclose(d);
    return d >= 0;
}
/* starts the other program in this one's place; returns only when that did not happen */
static void acc_exec(int full)
{
    if (full) {
        SceUID f = sceIoOpen(ACC_MARK, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
        if (f < 0) { plog("access: cannot write the mark (0x%08X): not tried", (unsigned)f); return; }
        sceIoClose(f);
    }
    plog("access: starting %s", full ? "full.bin" : "eboot.bin");
    plog_flush();
    int r = sceAppMgrLoadExec(full ? "app0:full.bin" : "app0:eboot.bin", NULL, NULL);
    if (r >= 0) sceKernelDelayThread(8000000);              /* (the Vita ends this program meanwhile) */
    plog("access: the other program did not start (0x%08X)", (unsigned)r);
    if (full) sceIoRemove(ACC_MARK);
}
/* right after the settings are read, before anything else is started */
static void acc_start(int marked)
{
    acc_full = acc_open();
    if (acc_full || !settings.all_folders) {
        if (marked) sceIoRemove(ACC_MARK);
        plog("access: %s", acc_full ? "all folders" : "the app's own folders (Settings: All folders is off)");
        return;
    }
    if (!marked) acc_exec(1);
    sceIoRemove(ACC_MARK);
    settings.all_folders = 0;
    save_settings();
    acc_failed = 1;
    plog("access: the folders stay closed: \"All folders\" turned off (Enable Unsafe Homebrew in the HENkaku settings?)");
}
