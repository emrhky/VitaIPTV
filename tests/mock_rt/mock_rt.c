/* pthread-based stand-ins for the Vita kernel, GXM, vita2d and HTTP functions used by tsplayer.c */
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/gxm.h>
#include <psp2/sysmodule.h>
#include <psp2/net/http.h>
#include <vita2d.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct { pthread_t th; SceKernelThreadEntry e; void *arg; SceSize args; int used, started; } MT;
static MT th[256];
static pthread_mutex_t mx[256];
static int mx_used[256];
static void *blocks[1024];
static SceSize block_size[1024];
static int block_type[1024];
unsigned mock_phycont_left = 26u * 1024 * 1024;
int mock_live_blocks, mock_mapped;

static void *tramp(void *p) { MT *m = p; m->e(m->args, m->arg); return NULL; }
SceUID sceKernelCreateThread(const char *n, SceKernelThreadEntry e, int prio, SceSize stack, SceUInt attr, int cpu, void *opt)
{ (void)n;(void)prio;(void)stack;(void)attr;(void)cpu;(void)opt;
  for (int i = 1; i < 256; i++) if (!th[i].used) { memset(&th[i], 0, sizeof th[i]); th[i].used = 1; th[i].e = e; return 0x40010000 + i; }
  return -1; }
int sceKernelStartThread(SceUID t, SceSize args, void *argp)
{ MT *m = &th[t - 0x40010000]; m->arg = malloc(args ? args : 1); if (args) memcpy(m->arg, argp, args); m->args = args; m->started = 1;
  return pthread_create(&m->th, NULL, tramp, m) ? -1 : 0; }
int sceKernelWaitThreadEnd(SceUID t, int *stat, SceUInt *timeout)
{ (void)stat;(void)timeout; MT *m = &th[t - 0x40010000]; if (m->started) { pthread_join(m->th, NULL); m->started = 0; } return 0; }
int sceKernelDeleteThread(SceUID t) { MT *m = &th[t - 0x40010000]; free(m->arg); m->used = 0; return 0; }
int sceKernelDelayThread(SceUInt us) { usleep(us); return 0; }
/* 1.2.4e: the 4th core (mask 0x80000) as on a Vita without a plugin: refused; mock_core3 = 1 opens it */
int mock_core3, mock_core3_moves, mock_core3_self;
int sceKernelChangeThreadCpuAffinityMask(SceUID t, int mask)
{ if (t < 0) return (int)0x80020001;   /* (0: the calling thread) */
  if (mask == 0x80000 && !mock_core3) return (int)0x80028025;
  if (mask == 0x80000) { if (t == 0) mock_core3_self++; else mock_core3_moves++; }
  return 0; }
/* 1.2.4x: priorities: the last one set, per thread (the downloads while a film plays from the card) */
int mock_prio[256];
int sceKernelChangeThreadPriority(SceUID t, int prio)
{ if (t < 0x40010000 || t >= 0x40010000 + 256 || !th[t - 0x40010000].used) return (int)0x80020001;
  mock_prio[t - 0x40010000] = prio; return 0; }
/* 1.2.4f: DMA as a copy (mock_dma_fail: an error) */
int mock_dma_fail, mock_dma_calls;
int sceKernelSyncVMDomain(SceUID uid, void *data, SceSize size) { (void)uid; (void)data; (void)size; return 0; }
int sceDmacMemcpy(void *d, const void *s, unsigned n) { mock_dma_calls++; if (mock_dma_fail) return (int)0x80020002; memcpy(d, s, n); return 0; }
/* CPU line: thread run time from the PC's thread clocks, core idle time from /proc/stat */
#include <time.h>
#include <stdio.h>
static pthread_t ui_th;
static int ui_th_set;
SceUID sceKernelGetThreadId(void) { ui_th = pthread_self(); ui_th_set = 1; return 0x4001FFFF; }
int sceKernelGetThreadInfo(SceUID t, SceKernelThreadInfo *info)
{ pthread_t p; clockid_t c; struct timespec ts;
  if (t == 0x4001FFFF) { if (!ui_th_set) return -1; p = ui_th; }
  else { if (t <= 0x40010000 || t >= 0x40010100) return -1; MT *m = &th[t - 0x40010000]; if (!m->started) return -1; p = m->th; }
  if (pthread_getcpuclockid(p, &c) || clock_gettime(c, &ts)) return -1;
  info->runClocks = (unsigned long long)ts.tv_sec * 1000000ull + (unsigned long long)ts.tv_nsec / 1000; return 0; }
int sceKernelGetSystemInfo(SceKernelSystemInfo *info)
{ FILE *f = fopen("/proc/stat", "r"); if (!f) return -1;
  char line[256]; int k = 0; info->activeCpuMask = 0;
  long hz = sysconf(_SC_CLK_TCK);
  while (k < 4 && fgets(line, sizeof line, f)) {
      int cpu; unsigned long long us, ni, sy, idle;
      if (sscanf(line, "cpu%d %llu %llu %llu %llu", &cpu, &us, &ni, &sy, &idle) == 5) {
          info->cpuInfo[k].idleClock = idle * 1000000ull / (unsigned long long)hz; info->activeCpuMask |= 1u << k; k++; }
  }
  fclose(f); return 0; }
SceUID sceKernelCreateMutex(const char *n, SceUInt a, int c, void *o)
{ (void)n;(void)a;(void)c;(void)o; for (int i = 1; i < 256; i++) if (!mx_used[i]) { mx_used[i] = 1; pthread_mutex_init(&mx[i], NULL); return i; }
  return -1; }
int sceKernelLockMutex(SceUID m, int c, SceUInt *to) { (void)c;(void)to; return pthread_mutex_lock(&mx[m]); }
int sceKernelUnlockMutex(SceUID m, int c) { (void)c; return pthread_mutex_unlock(&mx[m]); }
int sceKernelDeleteMutex(SceUID m) { pthread_mutex_destroy(&mx[m]); mx_used[m] = 0; return 0; }

SceUID sceKernelAllocMemBlock(const char *name, int type, SceSize size, void *opt)
{ (void)opt;
  if (name && !strcmp(name, "tsp_mtest")) mock_ctest_blocks++;   /* (1.2.4i: the memory test) */
  SceSize unit = type == SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW || type == SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW ? 1024 * 1024 :
                 type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW ? 256 * 1024 : 4096;
  if (size % unit) return (SceUID)0x80020000;                 /* wrong size multiple */
  if (type == SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW) {
      if (size > mock_phycont_left) return (SceUID)0x80024302;  /* budget exhausted, as seen on the Vita */
      mock_phycont_left -= size;
  }
  for (int i = 1; i < 1024; i++) if (!blocks[i]) { blocks[i] = calloc(1, size); block_size[i] = size; block_type[i] = type; mock_live_blocks++; return i; }
  return -1; }
int sceKernelGetMemBlockBase(SceUID uid, void **base) { *base = blocks[uid]; return 0; }
int sceKernelFreeMemBlock(SceUID uid)
{ if (block_type[uid] == SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW) mock_phycont_left += block_size[uid];
  free(blocks[uid]); blocks[uid] = NULL; mock_live_blocks--; return 0; }
int sceKernelGetFreeMemorySize(SceKernelFreeMemorySizeInfo *info)
{ info->size_user = 100 << 20; info->size_cdram = 60 << 20; info->size_phycont = (int)mock_phycont_left; return 0; }
int mock_ctest_blocks;
int mock_mem_type(const void *p)
{ for (int i = 1; i < 1024; i++) if (blocks[i] && (const char *)p >= (char *)blocks[i] && (const char *)p < (char *)blocks[i] + block_size[i]) return block_type[i];
  return 0; }

int sceGxmMapMemory(void *b, SceSize s, int a) { (void)b;(void)s;(void)a; mock_mapped++; return 0; }
int sceGxmUnmapMemory(void *b) { (void)b; mock_mapped--; return 0; }
int sceGxmTextureInitLinear(SceGxmTexture *t, const void *d, int f, unsigned w, unsigned h, unsigned m)
{ (void)m; t->data = (void *)d; t->w = w; t->h = h; t->fmt = f; return (w % 8) ? -1 : 0; }
void vita2d_texture_set_filters(const vita2d_texture *t, int a, int b) { (void)t;(void)a;(void)b; }
void vita2d_wait_rendering_done(void) {}
int sceSysmoduleLoadModule(int id) { (void)id; return (int)0x805A1000; }   /* what the real Vita answered */

/* fake HTTP server: serves mock_http_file, can drop the connection every mock_http_fail_after bytes */
#include <stdio.h>
const char *mock_http_file;
long mock_http_fail_after;
long mock_http_rate;                  /* bytes per second, 0 = as fast as possible (a live stream is paced) */
int mock_http_status = 200;
int mock_http_sessions;
static FILE *http_f;
static long http_pos, http_sess_bytes;
/* Range requests (films): "Range: bytes=a-b" is honoured unless mock_http_no_ranges */
int mock_http_no_ranges;
int mock_http_range_requests;
static int http_range;
static long http_rfrom, http_rto, http_end;
static char http_hdrs[768];
static double http_t0;
#include <time.h>
#include <unistd.h>
static double mock_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
char mock_http_ua[512], mock_http_referer[512];   /* what the last request sent */
char mock_http_cookies[1024];             /* 1.2.6: every request's Cookie ("-": none; "auto": redirects followed by the system) */
const char *mock_http_set_cookie;         /* ... and what the answers to range requests set */
static char mock_http_cookie[512];
static int http_auto = 1;
int sceHttpCreateTemplate(const char *u, int v, int k) { (void)v;(void)k; snprintf(mock_http_ua, sizeof mock_http_ua, "%s", u ? u : ""); mock_http_referer[0] = 0; return 1; }
int sceHttpDeleteTemplate(int i) { (void)i; return 0; }
int sceHttpSetResolveTimeOut(int i, unsigned u) { (void)i;(void)u; return 0; }
int sceHttpSetConnectTimeOut(int i, unsigned u) { (void)i;(void)u; return 0; }
int sceHttpSetRecvTimeOut(int i, unsigned u) { (void)i;(void)u; return 0; }
int sceHttpSetAutoRedirect(int i, int e) { (void)i; http_auto = e; return 0; }
int sceHttpsDisableOption(unsigned int f) { (void)f; return 0; }
int sceSslInit(unsigned int p) { (void)p; return 0; }

int sceHttpDeleteConnection(int i) { (void)i; return 0; }
/* addresses ending in a key (before '?') are served from their own file, from the start each time */
const char *mock_http_map[64][2];
int mock_http_requests;
static int http_mapped;
static char http_loc[512];                /* a map entry "@address": that request answers 302 Location: address */
static const char *map_lookup(const char *u)
{
    size_t n = strcspn(u, "?#");
    for (int i = 0; i < 64 && mock_http_map[i][0]; i++) {
        size_t k = strlen(mock_http_map[i][0]);
        if (n >= k && !strncmp(u + n - k, mock_http_map[i][0], k) && (n == k || u[n - k - 1] == '/')) return mock_http_map[i][1];
    }
    return NULL;
}
int mock_http_restart;
int sceHttpCreateConnectionWithURL(int t, const char *u, int k) { (void)t;(void)u;(void)k; return mock_http_file || mock_http_map[0][0] ? 2 : -1; }
int sceHttpCreateRequestWithURL(int c, int m, const char *u, unsigned long long cl)
{ (void)c;(void)m;(void)cl;
  mock_http_requests++;
  const char *mf = map_lookup(u);
  http_loc[0] = 0;
  if (mf && mf[0] == '@') { if (http_f) fclose(http_f); http_f = NULL; http_mapped = 1; snprintf(http_loc, sizeof http_loc, "%s", mf + 1); }
  else if (mf) { if (http_f) fclose(http_f); http_f = fopen(mf, "rb"); http_pos = 0; http_mapped = 1; }
  else if (mock_http_map[0][0]) { if (http_f) fclose(http_f); http_f = NULL; http_mapped = 1; }   /* unknown address: 404 */
  else if (!http_f || mock_http_restart) { if (http_f) fclose(http_f); http_f = fopen(mock_http_file, "rb"); http_pos = 0; }   /* (1.2.4g: restart: every connection from the start, as a phone serving a file) */
  http_sess_bytes = 0; http_t0 = mock_now(); mock_http_sessions++; http_range = 0; http_end = -1; return 3; }
int sceHttpDeleteRequest(int i) { (void)i; return 0; }
int sceHttpAbortRequest(int i) { (void)i; return 0; }
int sceHttpAddRequestHeader(int i, const char *n, const char *v, unsigned m)
{
    (void)i; (void)m;
    if (!strcmp(n, "Cookie")) snprintf(mock_http_cookie, sizeof mock_http_cookie, "%s", v);
    if (!strcmp(n, "Referer")) snprintf(mock_http_referer, sizeof mock_http_referer, "%s", v);
    if (!strcmp(n, "Range")) {
        http_range = 1;
        http_rto = -1;
        sscanf(v, "bytes=%ld-%ld", &http_rfrom, &http_rto);
    }
    return 0;
}
static long http_file_size(void) { long c = ftell(http_f); fseek(http_f, 0, SEEK_END); long z = ftell(http_f); fseek(http_f, c, SEEK_SET); return z; }
int sceHttpGetAllResponseHeaders(int r, char **h, unsigned int *n) { (void)r; *h = http_hdrs; *n = (unsigned)strlen(http_hdrs); return 0; }
extern int mock_net_state;
int sceHttpSendRequest(int r, const void *p, unsigned s)
{
    (void)r; (void)p; (void)s;
    if (mock_net_state != 3) return (int)0x80431068;      /* no network (standby, Wi-Fi coming back) */
    http_end = -1;
    http_hdrs[0] = 0;
    {
        size_t l = strlen(mock_http_cookies);
        snprintf(mock_http_cookies + l, sizeof mock_http_cookies - l, "[%s%s]", mock_http_cookie[0] ? mock_http_cookie : "-", http_auto ? " auto" : "");
    }
    mock_http_cookie[0] = 0;
    if (http_loc[0]) snprintf(http_hdrs, sizeof http_hdrs, "Content-Length: 0\r\nLocation: %s\r\n", http_loc);
    if (http_f && http_range && !mock_http_no_ranges) {
        long z = http_file_size();
        mock_http_range_requests++;
        http_pos = http_rfrom;
        http_end = http_rto >= 0 && http_rto + 1 < z ? http_rto + 1 : z;
        snprintf(http_hdrs, sizeof http_hdrs, "Content-Length: %ld\r\nContent-Range: bytes %ld-%ld/%ld\r\n", http_end - http_pos, http_pos, http_end - 1, z);
        if (mock_http_set_cookie) snprintf(http_hdrs + strlen(http_hdrs), sizeof http_hdrs - strlen(http_hdrs), "Set-Cookie: %s\r\n", mock_http_set_cookie);
    } else if (http_f && mock_http_no_ranges) {
        http_pos = 0;                                       /* a server that ignores ranges sends it all, every time */
    }
    return http_f || http_mapped ? 0 : -1;
}
int mock_http_busy_from, mock_http_busy_n;  /* 1.0: sessions from..from+n-1 answer 407 (a busy account) */
int mock_http_busy_code = 407;             /* 1.2.4s: (or 403, as the second provider) */
int sceHttpGetStatusCode(int r, int *s)
{
    (void)r;
    *s = http_loc[0] ? 302 : (http_mapped && !http_f) ? 404 : mock_http_status;
    if (mock_http_busy_n && mock_http_sessions >= mock_http_busy_from && mock_http_sessions < mock_http_busy_from + mock_http_busy_n) *s = mock_http_busy_code;
    if (*s == 200 && http_range && !mock_http_no_ranges) *s = 206;
    return 0;
}
int sceHttpGetResponseContentLength(int r, unsigned long long *l) { (void)r; if (!http_f || !http_range) { *l = 0; return -1; } *l = (unsigned long long)http_file_size(); return 0; }
int sceHttpReadData(int r, void *d, unsigned n)
{
    (void)r;
    if (!http_f) return 0;
    if (mock_http_fail_after && http_sess_bytes >= mock_http_fail_after) return (int)0x80431068;   /* "connection lost" */
    if (mock_net_state != 3) return (int)0x80431068;
    if (mock_http_rate > 0) {
        double due = http_t0 + (double)http_sess_bytes / (double)mock_http_rate;
        double now = mock_now();
        if (due > now) usleep((useconds_t)((due - now) * 1e6));
    }
    fseek(http_f, http_pos, SEEK_SET);
    if (http_end >= 0 && http_pos + (long)n > http_end) n = http_end > http_pos ? (unsigned)(http_end - http_pos) : 0;
    if (!n) return 0;
    size_t k = fread(d, 1, n, http_f);
    http_pos += (long)k; http_sess_bytes += (long)k;
    return (int)k;
}
void mock_http_reset(void) { if (http_f) fclose(http_f); http_f = NULL; mock_http_sessions = 0; http_mapped = 0; memset(mock_http_map, 0, sizeof mock_http_map); }

/* ---- network state (sceNetCtl) ---- */
int mock_net_state = 3;                 /* SCE_NETCTL_STATE_CONNECTED */
int sceNetCtlInetGetState(int *state) { *state = mock_net_state; return 0; }
