/* VitaIPTV: part of main.c - loading the lists (Xtream, M3U, Internet Archive, web pages), their saved copies, the background check.
 * Not built on its own: main.c includes the parts in order (1.2.1), so what main.c and the parts
 * before this one declare is visible here. */

/* ---- loading a channel list (on its own thread, so the screen keeps moving and O cancels) ---------- */
enum { LOAD_LIVE, LOAD_FILM_CATS, LOAD_SERIES_CATS, LOAD_FILMS, LOAD_SERIES, LOAD_EPISODES, LOAD_SEARCH };   /* 0.8.0: search */
typedef struct {
    Source src;
    int what;                           /* LOAD_... */
    char arg[32];                       /* category id / series id */
    int group;                          /* the category being opened */
    ChannelList list;
    XtCategory *cats;                   /* LOAD_*_CATS */
    int ncats;
    int rc;
    char err[160];
    char note[160];                     /* shown after a successful load (e.g. the account is in use) */
    VodInfo vi;                         /* 0.8.0: LOAD_EPISODES: the series' details */
    int vi_ok;
    char query[96], folded[192];        /* 0.8.0: LOAD_SEARCH: what is searched for */
    int series;
    int from_cache;                     /* 1.1: LOAD_LIVE opened from the saved copy (checked in the background) */
    uint32_t ch0, ch1;                  /* ... the saved copy's parts (Xtream: categories, channels; M3U: the list) */
} LoadJob;
static LoadJob job;
static int frames_after_fail = 99;          /* ... and the first frames after a list failed to load */

static volatile int job_active, job_done;
static volatile const char *job_stage = "";
static int job_pending;                     /* load_start asked for a load: it runs at the top of the next frame */

/* The list is loaded on the main thread, as in v0.1: a loader thread drawing nothing still made the GPU
 * crash with a big Xtream list (v0.1 opens the same list fine). O is read between network steps. */
static void poll_cancel(void)
{
    SceCtrlData pad;
    memset(&pad, 0, sizeof pad);
    sceCtrlPeekBufferPositive(0, &pad, 1);
    if ((pad.buttons & SCE_CTRL_CIRCLE) && !net_cancel) { net_cancel = 1; plog("list: cancelled"); }
}

static void set_stage(const char *stage)
{
    static const UiHint H[] = { { UI_BTN_CIRCLE, "Cancel" } };
    job_stage = stage;
    poll_cancel();
    frame_begin();
    scr_loading(T(stage), net_cancel ? T("Cancelling...") : job.src.name, now_ms());
    ui_footer(H, 1, NULL, 0);
    vita2d_end_drawing();
    vita2d_swap_buffers();
}

static void log_heap(const char *what, size_t bytes)
{
    MemStat m = mem_stat();                                  /* 0.7.0: of the app's 96 MB (112), and the most so far */
    plog("list: %s %u KB (app memory %u KB of %u MB, peak %u KB)", what, (unsigned)(bytes / 1024), m.used_kb, m.total_kb >> 10, m.peak_kb);
}

/* ---- 1.1: fast list opening: a playlist opens from its saved copy at once; the background thread ("listref")
 * downloads it again and the screen changes to the new list (same category and channel) when it differs ---- */
static int64_t now_unix(void);
static int list_gen;                        /* 1.1: changes with every list loaded (a late background answer is dropped) */
static void refresh_start(const Source *s, uint32_t h0, uint32_t h1);
static void refresh_cancel(void);

static int cache_usable(const Source *s)
{
    return cio_available() && s && (s->type == SRC_XTREAM || s->type == SRC_M3U_URL);
}

static void cache_path(const Source *s, char *out, size_t cap)
{
    char k[FAV_SRC_MAX];
    fav_source_key(s, k, sizeof k);
    snprintf(out, cap, "%s/live_%08x.bin", CACHE_DIR, (unsigned)listcache_hash(k, strlen(k)));
}

/* 1.2.1: at the start: saved copies no playlist uses any more (one whose address or user was changed: a new copy;
 * a version before 1.1 deleted none) go. A copy can be over 10 MB. */
static void cache_sweep(void)
{
    SceUID d = sceIoDopen(CACHE_DIR);
    if (d < 0) return;
    char keep[64][24];
    int nk = 0;
    for (int i = 0; i < nsources && nk < 64; i++) {
        if (sources[i].type != SRC_XTREAM && sources[i].type != SRC_M3U_URL) continue;
        char path[128];
        cache_path(&sources[i], path, sizeof path);
        const char *f = strrchr(path, '/');
        snprintf(keep[nk++], sizeof keep[0], "%s", f ? f + 1 : path);
    }
    if (!nk) { sceIoDclose(d); return; }                     /* (no playlist read: nothing is deleted) */
    SceIoDirent e;
    int gone = 0;
    long long freed = 0;
    char dead[16][300];
    int nd = 0;
    while (sceIoDread(d, &e) > 0 && nd < 16) {
        if (SCE_S_ISDIR(e.d_stat.st_mode) || strncmp(e.d_name, "live_", 5)) continue;
        int used = 0;
        for (int k = 0; k < nk && !used; k++) used = !strcmp(e.d_name, keep[k]);
        if (used) continue;
        snprintf(dead[nd++], sizeof dead[0], "%s/%s", CACHE_DIR, e.d_name);
        freed += (long long)e.d_stat.st_size;
    }
    sceIoDclose(d);
    for (int k = 0; k < nd; k++) if (sceIoRemove(dead[k]) >= 0) gone++;
    if (gone) plog("cache: %d saved copies no playlist uses deleted (%lld KB)", gone, freed >> 10);
}

static int cache_exists(const Source *s)
{
    char path[128];
    SceIoStat st;
    if (!cache_usable(s)) return 0;
    cache_path(s, path, sizeof path);
    return sceIoGetstat(path, &st) >= 0;
}

static void cache_save(const Source *s, const CachePart *parts, int n)
{
    if (!cache_usable(s)) return;
    char path[128];
    sceIoMkdir(CACHE_DIR, 0777);
    cache_path(s, path, sizeof path);
    if (listcache_write(path, now_unix(), xt_srv_off, xt_srv_known, parts, n) != 0) plog("list: could not write the saved copy");
}

/* The list from its saved copy (parsed like a download). 0 = opened; -1 = no usable copy (then downloaded) */
static int cache_load(const Source *s, ChannelList *out, uint32_t *h0, uint32_t *h1, int newer)
{
    char path[128];
    ListCache lc;
    cache_path(s, path, sizeof path);
    if (listcache_read(path, &lc) != 0) return -1;
    int rc = -1;
    size_t n0 = 0, n1 = 0;
    if (s->type == SRC_XTREAM) {
        const char *cj = listcache_part(&lc, "cats", &n0, h0), *lj = listcache_part(&lc, "live", &n1, h1);
        XtCategory *cats = cj && lj ? malloc(sizeof(XtCategory) * XT_MAX_CATS) : NULL;
        if (cats) {
            int ncats = xtream_parse_categories(cj, n0, cats, XT_MAX_CATS);
            xtream_parse_live(lj, n1, s, cats, ncats, out);
            free(cats);
            rc = out->count > 0 ? 0 : -1;
        }
        if (rc == 0) { xt_srv_off = lc.srv_off; xt_srv_known = lc.srv_known; }
    } else {
        const char *mj = listcache_part(&lc, "m3u", &n0, h0);
        *h1 = 0;
        if (mj && !m3u_is_hls(mj)) {
            m3u_parse(mj, n0, out);
            rc = out->count > 0 ? 0 : -1;
        }
    }
    int64_t age = now_unix() - lc.made;
    listcache_free(&lc);
    if (rc != 0) { channel_list_free(out); channel_list_init(out); plog("list: the saved copy was not usable"); return -1; }
    if (newer) plog("list: the newer list opened: %d channels", out->count);   /* (1.1: the background check's) */
    else plog("list: opened from the saved copy (%lld min old): %d channels; checking for a newer one", (long long)(age / 60), out->count);
    return 0;
}

/* Xtream: the account first (a wrong password or an expired account is said at once), then the
 * categories and the live channels from the JSON API (much smaller than get.php). */
/* 1.5.1: what this run of the app already asked the server (each question is one more connection, and on a
 * server that drops connections now and then each may take 2-10 s): the account (10 min) and the categories of
 * films / series (30 min). Select > Reload playlists forgets them. */
static uint32_t src_key(const Source *s)
{
    char k[IPTV_URL_MAX + 160];
    snprintf(k, sizeof k, "%s|%s|%s", s->url, s->user, s->pass);
    uint32_t h = 2166136261u;
    for (const char *p = k; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return h ? h : 1;
}
static struct { uint32_t key; unsigned at; } acct_ok;
static struct { uint32_t key; unsigned at; char *buf; size_t len; } cats_copy[2];   /* [0] films, [1] series */
static void api_copies_clear(void)
{
    acct_ok.key = 0;
    for (int i = 0; i < 2; i++) { free(cats_copy[i].buf); memset(&cats_copy[i], 0, sizeof cats_copy[i]); }
}

static int check_account(const Source *s, char *err, size_t errsz, char *note, size_t notesz)
{
    char url[IPTV_URL_MAX + 160];
    Mem ma = {0};
    if (acct_ok.key == src_key(s) && now_ms() - acct_ok.at < 10u * 60u * 1000u) return 0;   /* 1.5.1: asked a moment ago */
    set_stage("Checking the account...");
    if (xtream_api_url(s, NULL, url, sizeof url) != 0) { snprintf(err, errsz, "URL too long"); return -1; }
    if (http_get(url, NULL, NULL, &ma, err, errsz) != 0) { free(ma.buf); return -1; }   /* not reachable: stop here */
    XtAccount a;
    if (xtream_parse_account(ma.buf, ma.len, &a) == 0) {
        plog("xtream: account auth %d, status %s, expires %ld, connections %d of %d, server clock %s%+ld s", a.auth, a.status[0] ? a.status : "?",
             a.exp, a.active, a.max, a.srv_known ? "" : "unknown ", a.srv_off);
        xt_srv_off = a.srv_off;                              /* 0.8.0 */
        xt_srv_known = a.srv_known;
        acct_active = a.active; acct_max = a.max; acct_at = now_ms();   /* 1.5 */
        dl_note_account_full(s->url, a.max > 0 && a.active >= a.max);   /* 1.2.2: its 405s: wait, do not fail */
        if (!a.auth) { free(ma.buf); snprintf(err, errsz, "Wrong username or password"); return -1; }
        if (a.status[0] && strcasecmp(a.status, "Active")) { free(ma.buf); snprintf(err, errsz, "Account %s", a.status); return -1; }
        if (a.max > 0 && a.active >= a.max)
            snprintf(note, notesz, "Account in use: %d of %d connections (channels may not open)", a.active, a.max);
        else { acct_ok.key = src_key(s); acct_ok.at = now_ms(); }   /* 1.5.1 */
    } else {
        plog("xtream: no account information in the answer");
    }
    free(ma.buf);
    return 0;
}

static int load_xtream(const Source *s, ChannelList *out, char *err, size_t errsz, char *note, size_t notesz)
{
    char url[IPTV_URL_MAX + 160];
    Mem mc = {0}, ms = {0};
    if (check_account(s, err, errsz, note, notesz) != 0) return -1;

    XtCategory *cats = malloc(sizeof(XtCategory) * XT_MAX_CATS);
    int ncats = 0;
    set_stage("Loading categories...");
    if (net_cancel) { free(cats); snprintf(err, errsz, "Cancelled"); return -1; }
    if (cats && xtream_api_url(s, "get_live_categories", url, sizeof url) == 0 &&
        http_get(url, NULL, NULL, &mc, err, errsz) == 0)
        ncats = xtream_parse_categories(mc.buf, mc.len, cats, XT_MAX_CATS);
    if (net_cancel) { free(mc.buf); free(cats); snprintf(err, errsz, "Cancelled"); return -1; }

    err[0] = 0;
    set_stage("Loading channels...");
    if (xtream_api_url(s, "get_live_streams", url, sizeof url) != 0) {
        snprintf(err, errsz, "URL too long");
        free(mc.buf);
        free(cats);
        return -1;
    }
    if (http_get(url, NULL, NULL, &ms, err, errsz) != 0) { free(mc.buf); free(ms.buf); free(cats); return -1; }
    log_heap("live streams downloaded", ms.len);
    xtream_parse_live(ms.buf, ms.len, s, cats, ncats, out);
    if (out->count > 0) {                                    /* 1.1: the saved copy for the next time */
        CachePart parts[2] = { { "cats", mc.buf ? mc.buf : "", mc.len }, { "live", ms.buf, ms.len } };
        cache_save(s, parts, 2);
    }
    free(mc.buf);
    free(ms.buf);
    free(cats);
    log_heap("channels parsed", (size_t)out->count * sizeof(Channel));
    if (out->count >= IPTV_MAX_CHANNELS) plog("list: the list has more channels than %d: the rest is left out", IPTV_MAX_CHANNELS);
    /* (0.8.1: the 12 sample names with their bytes are gone: the letters are right since 0.4.5) */
    plog("list: %d channels in %d categories", out->count, ncats);
    if (out->count == 0) {
        snprintf(err, errsz, "No live channels returned (check host, username, password)");
        return -1;
    }
    return 0;
}

/* ---- 1.5: Internet Archive and web pages (websrc.h) ---- */
static int net_offline(const char *url);
#define NO_NET_MSG "No internet connection. Connect to Wi-Fi in Settings > Network."
#define IA_FILE  DATA_DIR "/archive_files.txt"     /* the files chosen for the archive's films (id|address|length) */
#define WEB_REPORT DATA_DIR "/webcheck.txt"         /* what the last web page gave (for finding why a site does not work) */

/* 1.5.1: the archive list: searched for words (Square) inside it or in the whole archive, in an order (Select),
 * page after page ("Next 500..." at its end adds the next ones) */
static char ia_words[96];
static int ia_all, ia_page = 1, ia_sort, ia_found, ia_append, ia_sel_after = -1, ia_from_list;
static int ia_search_all;                   /* the next search: the whole archive (Select > Search the whole archive) */
static ChannelList ia_keep;                 /* the list before a search / the next page (back to it when that fails) */
static int ia_keep_on;
static const char *const IA_SORT_NAMES[IA_SORTS] = { "Most watched", "Newest added", "Year (newest first)", "Title (A-Z)" };

/* 1.2.1: archive.org/details/ID with many videos in it (the user's aaa-archive: 45): each video a film of the list
 * (its own place to go on from, favourite, download), not one film with the best file. 0/1 = keep the item as it is */
#define IA_ITEM_MAX 500
static int ia_field;
static int ia_expand(const char *id, ChannelList *out, const char *grp, char *note, size_t notesz)
{
    char mu[256], err[160] = "";
    snprintf(mu, sizeof mu, "https://archive.org/metadata/%s", id);
    set_stage("Loading the archive...");
    Mem m = {0};
    if (http_get(mu, NULL, NULL, &m, err, sizeof err) != 0) { free(m.buf); plog("archive: %s: %s", id, err); return 0; }
    IaVideo *v = malloc(sizeof *v * IA_ITEM_MAX);
    if (!v) { free(m.buf); return 0; }
    int left = 0, n = ia_list_videos(m.buf, m.len, id, v, IA_ITEM_MAX, &left);
    char plot[420] = "";
    if (n > 1) {
        int dur;                                             /* (the item's description: for every video) */
        char u[IPTV_URL_MAX], why[96];
        ia_pick_file(m.buf, m.len, id, u, sizeof u, &dur, plot, sizeof plot, why, sizeof why);
    }
    free(m.buf);
    plog("archive: %s: %d videos in the item (%d the Vita cannot play)", id, n, left);
    if (n > 1) {
        char poster[160], ds[16];
        snprintf(poster, sizeof poster, "https://archive.org/services/img/%s", id);
        const char *year = out->count ? channel_extra(out, &out->items[0], CX_YEAR) : "";
        char yb[16];
        snprintf(yb, sizeof yb, "%s", year ? year : "");
        channel_list_free(out);
        channel_list_init(out);
        for (int i = 0; i < n; i++) {
            Channel c;
            memset(&c, 0, sizeof c);
            snprintf(c.name, sizeof c.name, "%s", v[i].title);
            snprintf(c.group, sizeof c.group, "%s", grp);
            snprintf(c.url, sizeof c.url, "%s", v[i].url);
            c.kind = CH_FILM;
            ds[0] = 0;
            if (v[i].dur_s > 0) snprintf(ds, sizeof ds, "%d", v[i].dur_s);
            const char *vals[4] = { poster, yb, plot, ds };
            if (channel_list_add(out, &c, "pydt", vals, 420) != 0) break;
        }
        ia_found = out->count;
        ia_field = IA_IN_ALL;
        if (left) snprintf(note, notesz, "%d videos (%d left out: no MP4 the Vita plays)", out->count, left);
        else snprintf(note, notesz, "%d videos", out->count);
    }
    free(v);
    return n;
}


static int load_archive(const Source *s, ChannelList *out, char *err, size_t errsz, char *note, size_t notesz)
{
    char q[IPTV_URL_MAX + 512], id[96], url[IPTV_URL_MAX * 4], grp[IPTV_NAME_MAX];
    if (!ia_from_list) { ia_words[0] = 0; ia_all = 0; ia_page = 1; ia_append = 0; }   /* (opened from the playlists: from the start) */
    ia_from_list = 0;
    if (ia_query_words(s->url, ia_words, ia_all, IA_IN_ALL, q, sizeof q, id, sizeof id) != 0) {
        snprintf(err, errsz, "Not an archive.org address (or words to search for)");
        return -1;
    }
    ia_cache_load(IA_FILE);
    if (ia_append && ia_keep_on) {                           /* the next page: the films shown so far first */
        for (int i = 0; i < ia_keep.count; i++) {
            const Channel *c = &ia_keep.items[i];
            if (!strncmp(c->url, "ia-more:", 8)) continue;
            const char *vals[4] = { channel_extra(&ia_keep, c, CX_POSTER), channel_extra(&ia_keep, c, CX_YEAR),
                                    channel_extra(&ia_keep, c, CX_PLOT), channel_extra(&ia_keep, c, CX_DURATION) };
            if (channel_list_add(out, c, "pydt", vals, 420) != 0) break;
        }
        ia_sel_after = out->count;
    } else ia_page = 1;
    /* 1.5.2: words: in the titles as word beginnings first, then as whole words (if the archive did not take the
     * "*"), then in every field (the description, the subjects: shown as such); the next pages: where they were found.
     * No words: the list itself, then (archive.org/details/ID that is not a collection) that one item */
    int words = ia_words[0] != 0;
    int f0 = words ? (ia_page > 1 ? ia_field : IA_IN_TITLE_START) : IA_IN_ALL;
    int tries = words ? IA_IN_ALL - f0 + 1 : 2;
    for (int pass = 0; pass < tries; pass++) {
        int field = words ? f0 + pass : IA_IN_ALL;
        if (words) {
            if (ia_query_words(s->url, ia_words, ia_all, field, q, sizeof q, id, sizeof id) != 0) continue;
            if (field == IA_IN_ALL) snprintf(grp, sizeof grp, "%s: %.60s", T("Search (in descriptions)"), ia_words);
            else snprintf(grp, sizeof grp, "%s: %.60s", T("Search"), ia_words);
        } else {
            snprintf(grp, sizeof grp, "%s", s->name);
            if (pass == 1) {                                 /* archive.org/details/ID: not a collection: that one item */
                if (!id[0] || ia_page > 1) break;
                snprintf(q, sizeof q, "(identifier:(%s)) AND mediatype:(movies)", id);
            }
        }
        set_stage(words ? "Searching the archive..." : "Loading the archive...");
        if (net_cancel) { snprintf(err, errsz, "Cancelled"); return -1; }
        if (ia_search_url(q, ia_sort, ia_page, url, sizeof url) != 0) { snprintf(err, errsz, "URL too long"); return -1; }
        Mem m = {0};
        if (http_get(url, NULL, NULL, &m, err, errsz) != 0) {
            free(m.buf);
            if (!words || field == IA_IN_ALL || ia_page > 1 || net_cancel || net_offline(url)) return -1;
            plog("archive: %s: %s (the next way)", q, err);    /* (a query the archive did not take: the next one) */
            continue;
        }
        int found = 0, n = ia_parse_search(m.buf, m.len, grp, out, &found);
        free(m.buf);
        MemStat ms = mem_stat();
        plog("archive: %s (order %d, page %d): %d films of %d, %u KB app memory", q, ia_sort, ia_page, n, found, ms.used_kb);
        if (n > 0 && !words && pass == 1 && n == 1 && ia_page == 1) {   /* 1.2.1: one item: its videos, if more than one */
            int k = ia_expand(id, out, grp, note, notesz);
            if (k > 1) return 0;
        }
        if (n > 0) {
            ia_found = found;
            ia_field = field;
            int films = 0;
            for (int i = 0; i < out->count; i++) films += !!strncmp(out->items[i].url, "ia-more:", 8);
            if (found > films) {                             /* "Next 500..." at the end */
                Channel c;
                memset(&c, 0, sizeof c);
                int next = found - films < IA_ROWS ? found - films : IA_ROWS;
                snprintf(c.name, sizeof c.name, T("Next %d...  (%d of %d shown)"), next, films, found);
                snprintf(c.group, sizeof c.group, "%s", grp);
                snprintf(c.url, sizeof c.url, "ia-more:%d", ia_page + 1);
                c.kind = CH_FILM;
                channel_list_add(out, &c, NULL, NULL, 0);
            }
            snprintf(note, notesz, "%d of %d films (%s)", films, found, T(IA_SORT_NAMES[ia_sort]));
            return 0;
        }
        if (ia_page > 1) break;
    }
    snprintf(err, errsz, "%s", words ? "Nothing found" : "No films found there");
    return -1;
}

static void load_start(const Source *s);
static int list_reload(void);
/* from the archive list: load it again (with ia_words / ia_all / ia_sort / ia_page set); append = the next page */
static void ia_reload(int append)
{
    if (cur_src < 0 || cur_src >= nsources || sources[cur_src].type != SRC_ARCHIVE) return;
    ia_append = append;
    ia_from_list = 1;
    list_reload();
}
static int list_reload(void)
{
    channel_list_free(&ia_keep);
    ia_keep = chans;                                         /* (kept: back to it if this fails; the next page copies it) */
    channel_list_init(&chans);
    nvis = 0;
    ia_keep_on = 1;
    load_start(&sources[cur_src]);
    if (!job_active && !job_pending) {                       /* (not started: no network) */
        channel_list_free(&chans);
        chans = ia_keep;
        channel_list_init(&ia_keep);
        ia_keep_on = 0;
        build_groups();
        return -1;
    }
    return 0;
}

/* ---- 1.2.8: a web page's links as a list ----
 * A page without a video gives the pages it leads to (web_cards: picture + title). Their rows' addresses say what they
 * are: "web:URL" a page (its video plays; no video: its links), "web-search:" the site's own search, "web-more:URL" the
 * next page of the list, "web-links:URL" the links of a page that has a video too, "web-video:URL" its scripts run for a
 * video. The lists on the way are kept: O goes back to them at once. */
enum { WEB_OPEN, WEB_LINKS, WEB_MORE, WEB_FIND, WEB_SEARCH };
static struct {
    int what;                               /* WEB_... */
    char url[IPTV_URL_MAX];
    char words[96];                         /* WEB_SEARCH */
} web_req;
static int web_from_list;                   /* the load comes from a row of the list, not from the playlists */
static char web_at[IPTV_URL_MAX], web_from[IPTV_URL_MAX];   /* the page the shown list is of; the one before it */
static char web_tmpl[IPTV_URL_MAX], web_os[IPTV_URL_MAX], web_spage[IPTV_URL_MAX];   /* (the page its "search" link opens) the site's search ("%s"), its description still to be read */
static int web_single;                      /* the shown list is one video that a row led to: O from the player goes back */
typedef struct { ChannelList list; int sel; char at[IPTV_URL_MAX]; } WebBack;
#define WEB_BACKS 8
static WebBack web_backs[WEB_BACKS];
static int web_nback, web_sel;
static int web_row(const Channel *c) { return !strncmp(c->url, "web:", 4) || !strncmp(c->url, "web-", 4); }
static int web_is_card(const Channel *c) { return !strncmp(c->url, "web:", 4); }
static int web_on(void) { return section == SEC_LIVE && cur_src >= 0 && cur_src < nsources && (sources[cur_src].type == SRC_WEB || sources[cur_src].type == SRC_JELLYFIN || sources[cur_src].type == SRC_DLNA); }
static int web_can_search(void) { return web_on() && chans.count > 0 && !strncmp(chans.items[0].url, "web-search:", 11); }
static void web_clear(void)                 /* (the playlists again, or another list) */
{
    for (int i = 0; i < web_nback; i++) channel_list_free(&web_backs[i].list);
    web_nback = web_single = 0;
    web_at[0] = web_tmpl[0] = web_os[0] = web_spage[0] = 0;
}
static int web_go(int what, const char *url, const char *words)
{
    if (!web_on() || job_active) return -1;
    web_req.what = what;
    snprintf(web_req.url, sizeof web_req.url, "%s", url ? url : "");
    snprintf(web_req.words, sizeof web_req.words, "%s", words ? words : "");
    web_sel = sel;
    web_from_list = 1;
    int r = list_reload();
    if (r != 0) { web_from_list = 0; rebuild_visible(); sel = web_sel < nvis ? web_sel : 0; focus = 1; }
    return r;
}
static void web_row_open(int vi)            /* X on such a row (the search is asked for by the caller) */
{
    const char *u = chans.items[vis[vi]].url, *a = strchr(u, ':') + 1;
    sel = vi;
    web_go(!strncmp(u, "web-links:", 10) ? WEB_LINKS : !strncmp(u, "web-more:", 9) ? WEB_MORE : !strncmp(u, "web-video:", 10) ? WEB_FIND : WEB_OPEN, a, NULL);
}
static void web_push(const ChannelList *l)  /* the list before a new one (this takes it over) */
{
    if (web_nback == WEB_BACKS) {
        channel_list_free(&web_backs[0].list);
        memmove(&web_backs[0], &web_backs[1], sizeof web_backs[0] * (WEB_BACKS - 1));
        web_nback--;
    }
    WebBack *b = &web_backs[web_nback++];
    b->list = *l;
    b->sel = web_sel;
    snprintf(b->at, sizeof b->at, "%s", web_from);
}
static int web_back(void)                   /* O: the list before. 0 = there was none */
{
    if (!web_nback || !web_on()) return 0;
    WebBack *b = &web_backs[--web_nback];
    guide_reset();
    poster_drop();
    channel_list_free(&chans);
    chans = b->list;
    memset(&b->list, 0, sizeof b->list);
    snprintf(web_at, sizeof web_at, "%s", b->at);
    web_single = 0;
    build_groups();
    cur_group = g_all;
    rebuild_visible();
    sel = b->sel < nvis ? b->sel : 0;
    focus = 1;
    guide_setup();
    return 1;
}

/* 1.5.1: web pages are asked for as a browser does (some sites refuse other programs: the 403s of the 1.5.0 log);
 * the videos found carry the same User-Agent and the page as Referer ("link|User-Agent=...&Referer=...", as the
 * M3U lists' #EXTVLCOPT lines), so playing and downloading them look the same to the site */
#define WEB_UA "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0 Safari/537.36"
static void web_with_headers(const char *video, const char *page, char *out, size_t cap)
{
    static const char hx[] = "0123456789ABCDEF";
    char enc_ua[256], enc_ref[IPTV_URL_MAX * 3];
    const char *src[2] = { WEB_UA, page };
    char *dst[2] = { enc_ua, enc_ref };
    size_t cp[2] = { sizeof enc_ua, sizeof enc_ref };
    for (int k = 0; k < 2; k++) {
        size_t o = 0;
        for (const unsigned char *p = (const unsigned char *)src[k]; *p && o + 4 < cp[k]; p++) {
            if (isalnum(*p) || *p == '.' || *p == '-' || *p == '_' || *p == '/' || *p == ':') dst[k][o++] = (char)*p;
            else { dst[k][o++] = '%'; dst[k][o++] = hx[*p >> 4]; dst[k][o++] = hx[*p & 15]; }
        }
        dst[k][o] = 0;
    }
    int n = snprintf(out, cap, "%s|User-Agent=%s&Referer=%s", video, enc_ua, enc_ref);
    if (n < 0 || (size_t)n >= cap) {                         /* (too long: the Referer only, then nothing) */
        n = snprintf(out, cap, "%s|Referer=%s", video, enc_ref);
        if (n < 0 || (size_t)n >= cap) n = snprintf(out, cap, "%s", video);
    }
    /* 1.2.4z: the page's cookies go with it (kept in memory: only the mark travels in the link; without room, none) */
    if (n > 0 && (size_t)n + 13 < cap) snprintf(out + n, cap - (size_t)n, "%s" URLHDR_JAR "=web", strchr(out, '|') ? "&" : "|");
}

/* a web page: its videos (and those of the pages inside it); what was found and why not goes to webcheck.txt */
/* 1.2.1: text in the first n bytes, any case */
static int ci_find(const char *b, size_t n, const char *t)
{
    size_t k = strlen(t);
    for (size_t i = 0; i + k <= n; i++) if (!strncasecmp(b + i, t, k)) return 1;
    return 0;
}

/* ---- 1.2.7: the page's own scripts (jsweb.h), only when the user turned them on in the settings ----
 * They run in a thread of their own (a deep stack); this one, which draws and has the network, makes their requests
 * one by one and shows how far it is. */
typedef struct {
    const char *html, *url, *referer;
    size_t len;
    JsWebCfg cfg;
    JsWebResult *res;
    int ret;
    volatile int done, want;                                 /* want: 1 = a request waits, 2 = answered */
    const char *m, *u, *h; const void *body; size_t blen;
    JsAnswer *a;
    int fret;
    FILE *rf;
    int lines;
} JsRun;
#define JS_STACK (1024 * 1024)

static int js_stop(void *c) { (void)c; return net_cancel; }
static void js_line(void *c, const char *l)                  /* (into webcheck.txt, written by the scripts' thread while the other waits) */
{
    JsRun *j = c;
    if (j->rf && j->lines++ < 250) fprintf(j->rf, "  js: %s\n", l);
}
static void js_cookie(void *c, const char *url, const char *set, char *out, size_t cap)
{
    (void)c;
    if (set) { char l[2100]; snprintf(l, sizeof l, "Set-Cookie: %.2040s\r\n", set); cio_jar_take(cio_web_jar(), url, l, strlen(l)); }
    else cio_jar_for_url(cio_web_jar(), url, out, cap);
}
static int js_fetch(void *c, const char *m, const char *u, const char *h, const void *body, size_t blen, JsAnswer *a)
{
    JsRun *j = c;
    j->m = m; j->u = u; j->h = h; j->body = body; j->blen = blen; j->a = a;
    __sync_synchronize();
    j->want = 1;
    while (j->want != 2) sceKernelDelayThread(2000);
    __sync_synchronize();
    j->want = 0;
    return j->fret;
}
static int js_thread(SceSize n, void *p)
{
    (void)n;
    JsRun *j = *(JsRun **)p;
    j->ret = js_web_run(j->html, j->len, j->url, &j->cfg, j->res);
    __sync_synchronize();
    j->done = 1;
    return sceKernelExitThread(0);
}
/* 1.2.15: the scripts' files: kept for the site's next page (they are the same ones there), and the ones named in the page
 * fetched while an earlier one runs (this thread only waited then: on the device half of a page's time was the network's) */
#define WEB_SC_MAX 48
#define WEB_SC_BYTES (3u << 20)
#define WEB_SC_MS (15 * 60 * 1000)
static struct { char *url, *at, *buf; size_t len; unsigned when; } web_sc[WEB_SC_MAX];
static size_t web_sc_bytes;
static char *js_pre[24];                    /* to fetch, in the page's order */
static int js_npre, js_ipre;
static void web_sc_drop(int i)
{
    web_sc_bytes -= web_sc[i].buf ? web_sc[i].len : 0;
    free(web_sc[i].url); free(web_sc[i].at); free(web_sc[i].buf);
    memset(&web_sc[i], 0, sizeof web_sc[i]);
}
static int web_sc_find(const char *u)
{
    for (int i = 0; i < WEB_SC_MAX; i++) {
        if (!web_sc[i].url || strcmp(web_sc[i].url, u)) continue;
        if (now_ms() - web_sc[i].when < WEB_SC_MS) return i;
        web_sc_drop(i);
    }
    return -1;
}
static void web_sc_put(const char *u, const char *at, const char *b, size_t n)
{
    if (!b || !n || n > WEB_SC_BYTES / 2 || web_sc_find(u) >= 0) return;
    for (;;) {                                               /* (the oldest go) */
        int slot = -1, old = -1;
        for (int i = 0; i < WEB_SC_MAX; i++) {
            if (!web_sc[i].url) { slot = i; continue; }
            if (old < 0 || (int)(web_sc[i].when - web_sc[old].when) < 0) old = i;
        }
        if (slot >= 0 && web_sc_bytes + n <= WEB_SC_BYTES) {
            web_sc[slot].url = strdup(u); web_sc[slot].at = strdup(at); web_sc[slot].buf = malloc(n + 1);
            web_sc[slot].when = now_ms();
            if (!web_sc[slot].url || !web_sc[slot].at || !web_sc[slot].buf) { free(web_sc[slot].buf); web_sc[slot].buf = NULL; web_sc_drop(slot); return; }
            memcpy(web_sc[slot].buf, b, n);
            web_sc[slot].buf[n] = 0;
            web_sc[slot].len = n;
            web_sc_bytes += n;
            return;
        }
        if (old < 0) return;
        web_sc_drop(old);
    }
}
static int is_script_url(const char *u) { size_t n = strcspn(u, "?#"); return (n > 3 && !strncasecmp(u + n - 3, ".js", 3)) || (n > 4 && !strncasecmp(u + n - 4, ".mjs", 4)); }
static void js_pre_list(const char *html, size_t len, const char *url)
{
    char *v = malloc(IPTV_URL_MAX * 24);
    for (int i = 0; i < js_npre; i++) free(js_pre[i]);
    js_npre = js_ipre = 0;
    int n = v ? web_scripts(html, len, url, (char (*)[IPTV_URL_MAX])v, 24) : 0;
    for (int i = 0; i < n; i++) if ((js_pre[js_npre] = strdup(v + (size_t)i * IPTV_URL_MAX))) js_npre++;
    free(v);
}
static int js_request(JsRun *j);
static void js_pre_one(JsRun *j)
{
    const char *u = js_pre[js_ipre++];
    if (web_sc_find(u) >= 0) return;
    JsAnswer a;
    memset(&a, 0, sizeof a);
    JsRun k = { .url = j->url, .m = "GET", .u = u, .h = "", .a = &a };
    js_request(&k);                                          /* (it keeps the answer) */
    free(a.buf);
}
static int js_request(JsRun *j)                              /* one request of the page's, on this thread */
{
    int sf = !strcmp(j->m, "GET") && !j->h[0] && is_script_url(j->u), si = sf ? web_sc_find(j->u) : -1;   /* 1.2.15 */
    if (si >= 0 && (j->a->buf = malloc(web_sc[si].len + 1))) {
        memcpy(j->a->buf, web_sc[si].buf, web_sc[si].len + 1);
        j->a->len = web_sc[si].len;
        j->a->status = 200;
        snprintf(j->a->url, sizeof j->a->url, "%s", web_sc[si].at);
        return 0;
    }
    Mem m = {0};
    JsAnswer *a = j->a;
    CioRequest rq = { j->u, NULL, NULL, 8, 8, mem_data, net_stop_cb, &m };
    uint64_t wire = 0;
    char e[96] = "";
    rq.ua = WEB_UA;
    rq.referer = j->url;
    rq.jar = cio_web_jar();
    rq.gzip = !no_gzip;
    rq.wire = &wire;
    rq.shared = 1;
    rq.method = strcmp(j->m, "GET") ? j->m : NULL;
    rq.headers = j->h[0] ? j->h : NULL;
    rq.body = j->body;
    rq.body_len = j->blen;
    rq.final_url = a->url;
    rq.final_cap = sizeof a->url;
    int st = 0, r = cio_get(&rq, &st, e, sizeof e);
    if (r == CIO_ERR_GZIP && !net_cancel) { free(m.buf); memset(&m, 0, sizeof m); rq.gzip = 0; r = cio_get(&rq, &st, e, sizeof e); }
    if (!a->url[0]) snprintf(a->url, sizeof a->url, "%s", j->u);
    if (r < 0 || m.overflow || !st) { free(m.buf); if (j->rf && e[0]) fprintf(j->rf, "  js: no answer: %s\n", e); return -1; }
    a->buf = m.buf;
    a->len = m.len;
    a->status = st;
    if (sf && st == 200) web_sc_put(j->u, a->url, m.buf, m.len);
    return 0;
}
#ifndef WEB_JS_MS
#define WEB_JS_MS 60000                     /* 1.2.10: all the scripts of one choice (the page, its inner pages, a search) together: at most this long */
#endif
/* 1.2.10: the subtitles of the page's one video, read with it (the player shows them as it does .srt files) */
static SrtList web_subs[WEB_MAX_SUBS];
static int web_nsubs;
static char web_subs_for[IPTV_URL_MAX];
static void web_subs_clear(void)            /* (nothing plays while a page loads) */
{
    if (web_nsubs) tsp_set_ext_subs(NULL, 0);
    for (int k = 0; k < web_nsubs; k++) srt_free(&web_subs[k]);
    web_nsubs = 0;
    web_subs_for[0] = 0;
}
static void web_subs_load(const WebScan *sc, const char *url, const char *page, FILE *rf)
{
    for (int k = 0; k < sc->nsubs && !net_cancel; k++) {
        Mem m = {0};
        char e[160] = "";
        char su[IPTV_URL_MAX], lg[24] = "";                  /* 1.2.13: "#lang=tur": the server said it */
        snprintf(su, sizeof su, "%.*s", (int)strcspn(sc->subs[k], "#"), sc->subs[k]);
        const char *lp = strstr(sc->subs[k], "#lang=");
        if (lp) snprintf(lg, sizeof lg, "x.%.12s.srt", lp + 6);
        http_referer = page;
        int r = http_get(su, NULL, NULL, &m, e, sizeof e);
        http_referer = NULL;
        SrtList *l = &web_subs[web_nsubs];
        int ok = r == 0 && srt_parse(l, m.buf, m.len) == 0;
        if (ok) { char f[IPTV_URL_MAX]; snprintf(f, sizeof f, "%.*s", (int)strcspn(sc->subs[k], "?#"), sc->subs[k]); if (lp) snprintf(f, sizeof f, "%s", lg); srt_guess_lang(l, f, l->lang); web_nsubs++; }
        if (rf) fprintf(rf, "subtitles %.*s: %s%s\n", (int)strcspn(sc->subs[k], lp ? "?" : ""), sc->subs[k], ok ? "ok " : r ? e : "not readable", ok ? l->lang : "");
        free(m.buf);
    }
    if (web_nsubs) snprintf(web_subs_for, sizeof web_subs_for, "%s", url);
}
static int web_has_video(const WebScan *sc) { return sc->n > 0; }   /* (1.2.13: DASH plays too) */
/* 1.2.18: the page's scripts would ask its site for the video's address: asked here as they do, without running them */
static void web_ask_page(WebScan *sc, const char *html, size_t len, const char *base, FILE *rf)
{
    WebAsk *q = calloc(3, sizeof *q);
    char tok[300], h[700], home[IPTV_URL_MAX];
    int n = q ? web_asks(html, len, base, q, 3) : 0;
    web_home(base, home, sizeof home);
    size_t hl = strlen(home);
    if (hl && home[hl - 1] == '/') home[hl - 1] = 0;
    for (int k = 0; k < n && !net_cancel && !web_has_video(sc); k++) {
        Mem m = {0};
        char e[160] = "";
        int token = web_csrf(html, len, tok, sizeof tok);
        snprintf(h, sizeof h, "X-Requested-With: XMLHttpRequest\r\nAccept: application/json, text/javascript, */*; q=0.01\r\n%s%s%s%s%.200s%s",
                 token ? "X-CSRF-TOKEN: " : "", token ? tok : "", token ? "\r\n" : "", q[k].post ? "Origin: " : "", q[k].post ? home : "", q[k].post ? "\r\n" : "");
        if (q[k].post) snprintf(h + strlen(h), sizeof h - strlen(h), "Content-Type: application/x-www-form-urlencoded; charset=UTF-8\r\n");
        set_stage("Reading the page...");
        http_referer = base;
        http_body = q[k].post ? q[k].body : NULL;
        http_hdrs = h;
        int r = http_get(q[k].url, NULL, NULL, &m, e, sizeof e);
        http_hdrs = http_body = http_referer = NULL;
        int ok = r == 0 && web_ask_answer(sc, m.buf, m.len, base, q[k].field);
        plog("web: the page's own question for its video: %s, %s", r ? e : "answered", ok ? "a video" : "no video");
        if (rf) fprintf(rf, "the page asks for its video: %s %s %s: %s, %u bytes, %s\n", q[k].post ? "POST" : "GET", q[k].url, q[k].body, r ? e : "ok", (unsigned)m.len, ok ? "a video" : "no video");
        if (rf && r == 0 && !ok) fprintf(rf, "  answer: %.*s\n", (int)(m.len > 300 ? 300 : m.len), m.buf);
        free(m.buf);
    }
    free(q);
}
typedef struct {                                             /* 1.2.8: the page as its scripts left it */
    char *html;
    size_t len;
    char url[IPTV_URL_MAX], nav[IPTV_URL_MAX];
    int searched;
} WebKeep;
static unsigned web_t0;                     /* 1.2.10: when this load began */
static int web_js_list, web_js_home;        /* 1.2.10: this many pictured links end the scripts (0 = no); it is a home page */
static unsigned web_js_end;                 /* 1.2.12: a search: its scripts end by then (0 = no such limit) */
static int web_js_left(void)
{
    int l = WEB_JS_MS - (int)(now_ms() - web_t0);
    if (web_js_end && (int)(web_js_end - now_ms()) < l) l = (int)(web_js_end - now_ms());
    return l > 0 ? l : 0;
}
/* a page's scripts run; what they gave goes into sc as if it were written in the page. 0 = they ran */
static int web_run_js(WebScan *sc, const char *html, size_t len, const char *url, const char *referer, FILE *rf, JsWebResult *res,
                      WebKeep *keep, const char *search)   /* 1.2.8: keep: for its links (alone when sc is NULL); search: words for its search box */
{
    unsigned room = mem_free_kb() / 1024;                    /* MB: the rest of the app keeps 24 of them */
    memset(res, 0, sizeof *res);
    int left = web_js_left(), inner = sc && !keep;           /* 1.2.10 */
    if (left < WEB_JS_MS / 15) { res->ended = "time"; if (rf) fprintf(rf, "scripts of %s: not run, the time is over\n", url); return -1; }
    if (sc && keep) left = left * 2 / 3;                     /* (the inner pages have some left) */
    if (room < 24 + 14) { res->ended = "memory"; if (rf) fprintf(rf, "scripts: not run, %u MB free\n", room); return -1; }
    JsRun *j = calloc(1, sizeof *j);
    if (!j) return -1;
    j->html = html; j->len = len; j->url = url; j->referer = referer; j->res = res; j->rf = rf;
    j->cfg = (JsWebCfg){ .ua = WEB_UA, .referer = referer, .fetch = js_fetch, .stop = js_stop, .log = js_line, .cookie = js_cookie, .ctx = j,
                         .max_ms = left, .list = web_js_list, .home = web_js_home, .max_task = inner ? WEB_JS_MS / 4 : 0, .mem = (size_t)(room - 24 > 64 ? 64 : room - 24) << 20, .stack = JS_STACK - 300 * 1024, .look = !sc, .search = search };
    js_pre_list(html, len, url);
    set_stage("Running the page's scripts...");
    SceUID th = sceKernelCreateThread("pagejs", js_thread, 0x10000118, JS_STACK, 0, 0, NULL);
    if (th < 0) { plog("web: scripts: no thread (0x%08X)", (unsigned)th); free(j); res->ended = "memory"; return -1; }
    sceKernelStartThread(th, sizeof j, &j);
    unsigned drawn = now_ms();
    while (!j->done) {
        if (j->want == 1) {
            j->fret = net_cancel ? -1 : js_request(j);
            __sync_synchronize();
            j->want = 2;
        } else if (js_ipre < js_npre && !net_cancel) js_pre_one(j);   /* 1.2.15 */
        else sceKernelDelayThread(3000);
        if (now_ms() - drawn > 300) { set_stage("Running the page's scripts..."); drawn = now_ms(); }
    }
    sceKernelWaitThreadEnd(th, NULL, NULL);
    sceKernelDeleteThread(th);
    int ret = j->ret;
    free(j);
    plog("web: scripts: %s; %d run, %d errors, %d requests, %u.%u s, %u MB; %d videos, %d inner pages%s%s", res->ended, res->scripts, res->errors,
         res->requests, res->ms / 1000, res->ms % 1000 / 100, res->mem_kb >> 10, res->n, res->nframes, res->error[0] ? "; " : "", res->error);
    if (rf) fprintf(rf, "scripts of %s: %s; %d run, %d errors, %d requests, %u ms (%u of them the network's), %u KB; %d videos, %d inner pages%s%s%s\n", url, res->ended, res->scripts,
                    res->errors, res->requests, res->ms, res->net_ms, res->mem_kb, res->n, res->nframes, res->drm ? ", DRM asked for" : "",
                    res->robot ? ", a robot test (not loaded)" : "", res->blob ? ", a playlist made inside the page" : "");
    if (ret == 0 && keep && res->html && !keep->html) {      /* (the page's own, not the inner pages') */
        if (!sc) { keep->html = res->html; keep->len = res->html_len; res->html = NULL; }
        else if ((keep->html = malloc(res->html_len + 1))) { memcpy(keep->html, res->html, res->html_len + 1); keep->len = res->html_len; }
        snprintf(keep->url, sizeof keep->url, "%s", res->url[0] ? res->url : url);
        snprintf(keep->nav, sizeof keep->nav, "%s", res->nav);
        keep->searched = res->searched;
    }
    if (ret == 0 && sc) {
        for (int i = 0; i < res->n; i++) web_add_video(sc, res->v[i].url, res->v[i].kind);
        if (!sc->n && res->data) web_scan(res->data, res->data_len, url, sc);   /* (the data it loaded, the page as it became) */
        if (!sc->n && res->html) web_scan(res->html, res->html_len, url, sc);
        for (int i = 0; i < res->nframes; i++) web_add_frame(sc, res->frames[i]);
    }
    js_web_free(res);
    return ret;
}

/* ---- 1.2.8: the page's links and the site's search ---- */
static char web_title[IPTV_NAME_MAX];       /* 1.2.14: the title of the page the address led to (its name among the last ones) */
static int web_found_one;                   /* the page of the chosen row gave one video: it plays at once */
static int web_add_row(ChannelList *out, const char *group, const char *name, const char *kind, const char *url, const char *img)
{
    Channel c;
    memset(&c, 0, sizeof c);
    if (strlen(kind) + strlen(url) >= sizeof c.url) return -1;
    snprintf(c.name, sizeof c.name, "%s", strcmp(kind, "web:") ? T(name) : name);
    snprintf(c.group, sizeof c.group, "%s", group);
    snprintf(c.url, sizeof c.url, "%s%s", kind, url);
    c.kind = CH_LIVE;                                        /* (not a film: no download, no place to go on from) */
    const char *vals[1] = { img && img[0] ? img : NULL };
    return channel_list_add(out, &c, "p", vals, 420);
}
/* the rows: the search, (a look for a video), the links, the next page */
static void web_put(ChannelList *out, const char *group, const WebCard *cd, int n, const char *video, const char *next, const char *words)
{
    char g[IPTV_NAME_MAX];
    if (words) snprintf(g, sizeof g, "%s: %.60s", T("Search"), words); else snprintf(g, sizeof g, "%s", group);
    web_add_row(out, g, "Search the site", "web-search:", "", NULL);
    ia_sel_after = n ? out->count : 0;
    for (int i = 0; i < n; i++) web_add_row(out, g, cd[i].title, "web:", cd[i].url, cd[i].img);
    if (next) web_add_row(out, g, "Next page", "web-more:", next, NULL);
    if (video && settings.web_js && js_web_available()) web_add_row(out, g, "Look for a video on this page", "web-video:", video, NULL);
}
static int web_known(const ChannelList *l, const char *url)
{
    for (int i = 0; i < l->count; i++) if (web_is_card(&l->items[i]) && !strcmp(l->items[i].url + 4, url)) return 1;
    return 0;
}
static int web_new_cards(WebCard *cd, int n)                 /* the ones the lists on the way do not have */
{
    int o = 0;
    for (int i = 0; i < n; i++) {
        int k = !strcmp(cd[i].url, web_req.url) || (ia_keep_on && web_known(&ia_keep, cd[i].url));
        for (int b = 0; b < web_nback && !k; b++) k = web_known(&web_backs[b].list, cd[i].url);
        if (!k) { if (o != i) cd[o] = cd[i]; o++; }
    }
    return o;
}
/* sorted by a score, the page's order kept within the same one */
static void web_order(WebCard *cd, int n, const char *words)
{
    WebCard *t = malloc(sizeof *t * (size_t)n);
    int *sc = malloc(sizeof *sc * (size_t)n), top = 0, o = 0;
    if (t && sc) {
        for (int i = 0; i < n; i++) { sc[i] = words ? web_card_match(cd[i].title, words) : web_card_episode(cd[i].title); if (sc[i] > top) top = sc[i]; }
        for (int v = top; v >= 0; v--) for (int i = 0; i < n; i++) if (sc[i] == v) t[o++] = cd[i];
        memcpy(cd, t, sizeof *t * (size_t)n);
    }
    free(t);
    free(sc);
}
static int web_episodes_first(WebCard *cd, int n) { web_order(cd, n, NULL); return n; }
static int web_card_pics(const char *html, size_t len, const char *base, int fresh)   /* fresh: only what the lists before do not have */
{
    WebCard *cd = malloc(sizeof *cd * WEB_MAX_CARDS);
    int n = cd ? web_cards(html, len, base, cd, WEB_MAX_CARDS) : 0, k = 0;
    if (fresh) n = web_new_cards(cd, n);
    for (int i = 0; i < n; i++) k += cd[i].img[0] != 0;
    free(cd);
    return k;
}
static void web_learn_search(const char *html, size_t len, const char *base)   /* (the first page that says it) */
{
    char t[IPTV_URL_MAX];
    if (web_tmpl[0] || !html) return;
    if (pt_site(html, len) && pt_search(base, web_tmpl, sizeof web_tmpl)) return;   /* 1.2.11 */
    if (mc_site(html, len) && mc_search(base, web_tmpl, sizeof web_tmpl)) return;   /* 1.2.13 */
    if (!web_spage[0]) web_search_page(html, len, base, web_spage, sizeof web_spage);   /* 1.2.10 */
    int k = web_search_template(html, len, base, t, sizeof t);
    if (k == 1) snprintf(web_tmpl, sizeof web_tmpl, "%s", t);
    else if (k == 2 && !web_os[0]) snprintf(web_os, sizeof web_os, "%s", t);
}
/* a page asked for as it is. m: its text (the caller frees), base: where it answered from */
static int web_fetch(const char *url, const char *referer, Mem *m, char *base, size_t cap, FILE *rf, char *err, size_t errsz)
{
    base[0] = 0;
    memset(m, 0, sizeof *m);
    http_final = base;
    http_final_cap = cap;
    http_referer = referer && referer[0] ? referer : NULL;
    int r = http_get(url, NULL, NULL, m, err, errsz);
    http_final = NULL;
    http_referer = NULL;
    if (!base[0]) snprintf(base, cap, "%s", url);
    if (rf) fprintf(rf, "%s: %s, %u KB\n", url, r == 0 ? "ok" : err, (unsigned)(m->len >> 10));
    if (r == 0) web_learn_search(m->buf, m->len, base);
    return r;
}
static int web_hits(const WebCard *cd, int n, const char *words)   /* how many titles have one of the words */
{
    int k = 0;
    for (int i = 0; i < n; i++) k += web_card_match(cd[i].title, words) > 0;
    return k;
}
/* the links of a page; few of them (or none with the words): as its scripts make it. Returns how many */
/* ---- 1.2.13: Jellyfin: the user's own media server. Its rows are "web:" ones (their addresses without the key) ---- */
#ifndef JF_FILE
#define JF_FILE "ux0:data/VitaIPTV/jellyfin.txt"
#endif
static const Source *web_jf;                /* the playlist being loaded is one */
static char jf_at[IPTV_URL_MAX], jf_key[128], jf_uid_[64], jf_who[IPTV_URL_MAX + IPTV_CRED_MAX];
/* the key is kept on the card, as the password is (a new one each time would make new addresses: no "continue from") */
static void jf_keep(int save)
{
    static char l[6][IPTV_URL_MAX + IPTV_CRED_MAX + 256];
    int n = 0;
    memset(l, 0, sizeof l);
    FILE *f = fopen(JF_FILE, "r");
    size_t wl = strlen(jf_who);
    while (f && n < 5 && fgets(l[n], sizeof l[n], f)) {
        l[n][strcspn(l[n], "\r\n")] = 0;
        if (!strncmp(l[n], jf_who, wl) && l[n][wl] == '\t') { if (!save) sscanf(l[n] + wl + 1, "%63[0-9A-Za-z-]\t%127[0-9A-Za-z-]", jf_uid_, jf_key); continue; }
        if (l[n][0]) n++;
    }
    if (f) fclose(f);
    if (!save) return;
    f = fopen(JF_FILE, "w");
    if (!f) return;
    if (jf_key[0]) fprintf(f, "%s\t%s\t%s\n", jf_who, jf_uid_, jf_key);
    for (int i = 0; i < n; i++) fprintf(f, "%s\n", l[i]);
    fclose(f);
}
static int jf_log_in(char *err, size_t errsz)
{
    char u[IPTV_URL_MAX + 40], body[IPTV_CRED_MAX * 4 + 40];
    Mem m = {0};
    jf_key[0] = jf_uid_[0] = 0;
    snprintf(u, sizeof u, "%s/Users/AuthenticateByName", jf_at);
    jf_login_body(web_jf->user, web_jf->pass, body, sizeof body);
    http_body = body;
    http_hdrs = "Content-Type: application/json\r\nAuthorization: MediaBrowser Client=\"Vita IPTV\", Device=\"PS Vita\", DeviceId=\"vitaiptv\", Version=\"1.3\"\r\n";
    int r = http_get(u, NULL, NULL, &m, err, errsz);
    http_body = http_hdrs = NULL;
    memset(body, 0, sizeof body);
    int ok = r == 0 && jf_login(m.buf, m.len, jf_key, sizeof jf_key, jf_uid_, sizeof jf_uid_);
    free(m.buf);
    if (!ok) {
        if (r == 0) snprintf(err, errsz, "This is not a Jellyfin server's answer");
        else if (strstr(err, "HTTP 401") || strstr(err, "HTTP 403")) snprintf(err, errsz, "Jellyfin: wrong username or password");
        jf_key[0] = 0;
        return -1;
    }
    plog("jellyfin: logged in");
    jf_keep(1);
    return 0;
}
/* url: without the key (it goes into no log and no row) */
static int jf_get(const char *url, Mem *m, FILE *rf, char *err, size_t errsz)
{
    char *u = malloc(IPTV_URL_MAX * 2);
    int r = -1;
    for (int k = 0; u && k < 2; k++) {
        if (!jf_key[0] && jf_log_in(err, errsz) != 0) break;
        const char *id = strstr(url, "/Users/*");            /* (the user's id: known after the login) */
        if (id) snprintf(u, IPTV_URL_MAX * 2, "%.*s/Users/%s%s%cApiKey=%s", (int)(id - url), url, jf_uid_, id + 8, strchr(url, '?') ? '&' : '?', jf_key);
        else snprintf(u, IPTV_URL_MAX * 2, "%s%cApiKey=%s", url, strchr(url, '?') ? '&' : '?', jf_key);
        memset(m, 0, sizeof *m);
        r = http_get(u, NULL, NULL, m, err, errsz);
        if (rf) fprintf(rf, "%s: %s, %u KB\n", url, r == 0 ? "ok" : err, (unsigned)(m->len >> 10));
        if (r == 0 || !strstr(err, "HTTP 401") || net_cancel) break;
        free(m->buf);                                        /* (the kept key is not good any more: in again) */
        memset(m, 0, sizeof *m);
        jf_key[0] = 0;
    }
    free(u);
    if (r != 0) { free(m->buf); memset(m, 0, sizeof *m); }
    return r == 0 ? 0 : -1;
}
static int jf_links(const char *url, FILE *rf, WebCard *cd, char *next, char *err, size_t errsz)
{
    Mem m;
    next[0] = 0;
    if (jf_get(url, &m, rf, err, errsz) != 0) return 0;
    int n = jf_items(m.buf, m.len, jf_at, jf_uid_, url, cd, WEB_MAX_CARDS, next, IPTV_URL_MAX);
    if (rf) fprintf(rf, "Jellyfin's list: %d%s\n", n, next[0] ? ", more after them" : "");
    free(m.buf);
    return n;
}
static void jf_begin(const Source *s)
{
    char who[sizeof jf_who];
    web_jf = s;
    jf_base(s->url, jf_at, sizeof jf_at);
    snprintf(who, sizeof who, "%s|%s", jf_at, s->user);
    if (strcmp(who, jf_who)) { memcpy(jf_who, who, sizeof who); jf_key[0] = jf_uid_[0] = 0; }
    if (!jf_key[0]) jf_keep(0);
}
/* its playlist is deleted: the kept key goes too */
static void jf_forget(const Source *s)
{
    jf_begin(s);
    jf_key[0] = 0;
    jf_keep(1);
    web_jf = NULL;
}
/* the libraries (url NULL), a folder, or one film: it plays at once */
static int jf_page(const Source *s, const char *url, FILE *rf, ChannelList *out, char *err, size_t errsz, char *note, size_t notesz)
{
    char next[IPTV_URL_MAX] = "", u[IPTV_URL_MAX + 40];
    const char *it = url ? strstr(url, "/Items/") : NULL;
    if (it && !strchr(it, '?')) {
        WebScan *sc = calloc(1, sizeof *sc);
        Mem m = {0};
        char why[80] = "";
        int ok = sc && jf_get(url, &m, rf, err, errsz) == 0;
        if (ok && !jf_item(m.buf, m.len, jf_at, jf_key, sc, why, sizeof why)) { ok = 0; snprintf(err, errsz, "Nothing to play here"); }
        free(m.buf);
        if (ok) {
            Channel c;
            memset(&c, 0, sizeof c);
            snprintf(c.name, sizeof c.name, "%s", sc->title);
            snprintf(c.group, sizeof c.group, "%s", s->name);
            snprintf(c.url, sizeof c.url, "%s", sc->v[0].url);
            c.kind = CH_FILM;
            const char *vals[2] = { sc->poster, sc->plot };
            channel_list_add(out, &c, "pd", vals, 420);
            web_subs_load(sc, c.url, url, rf);
            web_found_one = 1;
            if (rf) fprintf(rf, "result: %s%s\n", why[0] ? "the server converts it: " : "plays as it is", why);
            plog("jellyfin: %s%s", why[0] ? "the server converts it: " : "the file as it is", why);
            if (why[0]) snprintf(note, notesz, T("The server converts this one (%s)"), why);
        }
        free(sc);
        return ok ? 0 : -1;
    }
    WebCard *cd = malloc(sizeof *cd * WEB_MAX_CARDS);
    if (!cd) { snprintf(err, errsz, "No memory"); return -1; }
    err[0] = 0;
    int n = 0;
    if (url) n = jf_links(url, rf, cd, next, err, errsz);
    else {                                                   /* what was left half-way first, as one row, then the libraries */
        snprintf(u, sizeof u, "%s/Users/*/Views", jf_at);
        n = jf_links(u, rf, cd + 1, next, err, errsz);
        next[0] = 0;
        if (n > 0) {
            memset(&cd[0], 0, sizeof cd[0]);
            snprintf(cd[0].title, sizeof cd[0].title, "%s", T("Continue watching"));
            snprintf(cd[0].url, sizeof cd[0].url, "%s/Users/%s/Items/Resume?Limit=50&MediaTypes=Video", jf_at, jf_uid_);
            n++;
        }
    }
    if (!n) { if (!err[0]) snprintf(err, errsz, "Nothing in this folder"); free(cd); return -1; }
    snprintf(web_tmpl, sizeof web_tmpl, "jellyfin");
    web_put(out, s->name, cd, n, NULL, next[0] ? next : NULL, NULL);
    free(cd);
    return 0;
}

static int web_links_of(const char *url, const char *referer, const char *words, FILE *rf, WebCard *cd, char *at, size_t cap, char *next, int *robot, char *err, size_t errsz)
{
    if (web_jf) { snprintf(at, cap, "%s", jf_at); return jf_links(url, rf, cd, next, err, errsz); }   /* 1.2.13 */
    Mem m;
    int n = 0;
    next[0] = 0;
    if (web_fetch(url, referer, &m, at, cap, rf, err, errsz) != 0) { *robot |= !strcmp(err, CIO_CHECK_MSG); free(m.buf); return 0; }
    if (oa_is_api(url)) {                                    /* 1.2.14: an open archive's answer */
        n = m.buf ? oa_list(m.buf, m.len, url, cd, WEB_MAX_CARDS, next, IPTV_URL_MAX) : 0;
        if (rf) fprintf(rf, "the archive's list: %d%s\n", n, next[0] ? ", more after them" : "");
        free(m.buf);
        return n;
    }
    if (strstr(url, "/api/v1/") && m.buf && mc_is_list(m.buf, m.len)) {   /* 1.2.13: MediaCMS's */
        n = mc_list(m.buf, m.len, url, cd, WEB_MAX_CARDS, next, IPTV_URL_MAX);
        if (rf) fprintf(rf, "MediaCMS's list: %d videos%s\n", n, next[0] ? ", more after them" : "");
        free(m.buf);
        return n;
    }
    if (strstr(url, "/api/v1/") && m.buf && pt_is_list(m.buf, m.len)) {   /* 1.2.11: PeerTube's answer (a list, the search, the next part) */
        n = pt_list(m.buf, m.len, url, cd, WEB_MAX_CARDS, next, IPTV_URL_MAX);
        if (rf) fprintf(rf, "PeerTube's list: %d videos%s\n", n, next[0] ? ", more after them" : "");
        free(m.buf);
        return n;
    }
    n = web_cards(m.buf, m.len, at, cd, WEB_MAX_CARDS);
    if (!web_next_page(m.buf, m.len, at, next, IPTV_URL_MAX)) next[0] = 0;
    int check = n < 3 && cio_check_page(m.buf, m.len);
    if (check) *robot = 1;
    if (rf) fprintf(rf, "links of %s: %d%s\n", at, n, check ? ", a robot test" : "");
    if (settings.web_js && js_web_available() && !net_cancel && !check && (n < 3 || (words && !web_hits(cd, n, words)))) {
        JsWebResult *jr = calloc(1, sizeof *jr);
        WebCard *c2 = malloc(sizeof *c2 * WEB_MAX_CARDS);
        WebKeep k;
        memset(&k, 0, sizeof k);
        char h[IPTV_URL_MAX];
        web_home(at, h, sizeof h);
        web_js_home = web_same_page(h, at);
        web_js_list = 12;                                    /* 1.2.10 */
        int jrc = jr && c2 ? web_run_js(NULL, m.buf, m.len, at, referer, rf, jr, &k, NULL) : -1;
        web_js_list = 0;
        if (jrc == 0 && k.html) {
            int n2 = web_cards(k.html, k.len, k.url, c2, WEB_MAX_CARDS);
            if (rf) fprintf(rf, "links after its scripts: %d\n", n2);
            if (n2 > n || (words && web_hits(c2, n2, words))) {
                n = n2;
                memcpy(cd, c2, sizeof *cd * (size_t)n);
                if (!web_next_page(k.html, k.len, k.url, next, IPTV_URL_MAX)) next[0] = 0;
            }
        }
        free(k.html);
        free(c2);
        free(jr);
    }
    free(m.buf);
    return n;
}
static int web_late;                        /* 1.2.9: the page's time was over before its search box was used */
#define WEB_NO_SEARCH "The site's search was not found. Edit the playlist and write its search address"
/* the site searched as a visitor would: (1) the address in the playlist, else the one the site itself gives, (2) with
 * JavaScript on: the words typed into its search box */
static int web_search_site(const Source *s, const char *words, FILE *rf, WebCard *cd, char *at, size_t cap, char *next, int *way, int *robot, char *err, size_t errsz)
{
    char url[IPTV_URL_MAX], home[IPTV_URL_MAX], t[IPTV_URL_MAX * 2];
    Mem m = {0};
    int n = 0, own = strstr(s->user, "%s") != NULL;
    *way = web_late = 0;
    if (web_jf) {                                            /* 1.2.13 */
        snprintf(t, sizeof t, "%s/Users/*/Items?Recursive=true&IncludeItemTypes=Movie,Series,Episode,Video,MusicVideo,Audio&StartIndex=0&Limit=%d&SearchTerm=%%s", jf_at, JF_PAGE);
        *way = 1;
        return web_search_fill(t, words, url, sizeof url) == 0 ? web_links_of(url, NULL, words, rf, cd, at, cap, next, robot, err, errsz) : 0;
    }
    web_home(s->url, home, sizeof home);
    if (!own && !web_tmpl[0] && !web_os[0] && !web_same_page(home, s->url)) {   /* (not seen on the pages so far) */
        if (web_fetch(home, NULL, &m, url, sizeof url, rf, err, errsz) != 0) *robot |= !strcmp(err, CIO_CHECK_MSG);
        free(m.buf);
        memset(&m, 0, sizeof m);
    }
    if (!own && !web_tmpl[0] && !web_os[0] && web_spage[0]) {   /* 1.2.10: the site's search page: its form */
        if (web_fetch(web_spage, web_at, &m, url, sizeof url, rf, err, errsz) != 0) *robot |= !strcmp(err, CIO_CHECK_MSG);
        free(m.buf);
        memset(&m, 0, sizeof m);
    }
    if (!own && !web_tmpl[0] && web_os[0]) {
        char os[IPTV_URL_MAX];
        if (web_fetch(web_os, home, &m, os, sizeof os, rf, err, errsz) == 0) web_opensearch(m.buf, m.len, os, web_tmpl, sizeof web_tmpl);
        web_os[0] = 0;
        free(m.buf);
        memset(&m, 0, sizeof m);
    }
    if (own) web_resolve(home, s->user, t, sizeof t); else snprintf(t, sizeof t, "%s", web_tmpl);
    if (t[0] && web_search_fill(t, words, url, sizeof url) == 0) {
        *way = 1;
        if (rf) fprintf(rf, "search address: %s\n", url);
        n = web_links_of(url, web_at, words, rf, cd, at, cap, next, robot, err, errsz);
        if (n && web_hits(cd, n, words)) return n;
        if ((strstr(url, "/api/v1/search/") || strstr(url, "/api/v1/search?q=") || oa_is_api(url)) && !err[0]) return n;   /* 1.2.11: (its answer is the site's own) */
    }
    if (own || *robot || net_cancel || !settings.web_js || !js_web_available()) return n;
    /* 1.2.12: the site's search answered, without the words: its search box gets 15 s; without any answer 30 s (it was 60) */
    web_js_end = now_ms() + (n >= 3 ? WEB_JS_MS / 4 : WEB_JS_MS / 2);
    if (!web_js_end) web_js_end = 1;
    WebCard *c2 = malloc(sizeof *c2 * WEB_MAX_CARDS);
    JsWebResult *jr = calloc(1, sizeof *jr);
    WebKeep k;
    memset(&k, 0, sizeof k);
    char pg[IPTV_URL_MAX], nx[IPTV_URL_MAX] = "";
    for (int i = 0; i < 3 && c2 && jr && !k.searched && !net_cancel; i++) {   /* the site's search page (1.2.10: light, and made for it), the
                                                              * playlist's page, the home page */
        const char *p = i == 2 ? home : i ? s->url : web_spage;
        if (!p[0] || (i && web_same_page(p, web_spage)) || (i == 2 && web_same_page(home, s->url))) continue;         /* (1.2.9: "https://site" ran twice) */
        free(k.html);
        memset(&k, 0, sizeof k);
        if (web_fetch(p, NULL, &m, pg, sizeof pg, rf, err, errsz) == 0) web_run_js(NULL, m.buf, m.len, pg, NULL, rf, jr, &k, words);
        web_late |= !k.searched && jr->ended && !strcmp(jr->ended, "time");
        free(m.buf);
        memset(&m, 0, sizeof m);
    }
    if (k.html) {
        if (k.searched) *way = 2;
        if (rf) fprintf(rf, "search box: %s%s%s\n", k.searched ? "used" : "not found", k.nav[0] ? ", it leads to " : "", k.nav);
        int n2 = 0;
        if (k.searched && k.nav[0]) n2 = web_links_of(k.nav, pg, words, rf, c2, pg, sizeof pg, nx, robot, err, errsz);
        else if (k.searched) { n2 = web_cards(k.html, k.len, k.url, c2, WEB_MAX_CARDS); snprintf(pg, sizeof pg, "%s", k.url); }
        if (n2 && (!n || web_hits(c2, n2, words))) {
            n = n2;
            memcpy(cd, c2, sizeof *cd * (size_t)n);
            snprintf(at, cap, "%s", pg);
            memcpy(next, nx, sizeof nx);
        }
    }
    free(m.buf);
    free(k.html);
    free(jr);
    free(c2);
    return n;
}
/* WEB_LINKS / WEB_MORE / WEB_SEARCH */
static int web_page_links(const Source *s, int what, const char *from_page, FILE *rf, ChannelList *out, char *err, size_t errsz, char *note, size_t notesz)
{
    WebCard *cd = malloc(sizeof *cd * WEB_MAX_CARDS);
    char next[IPTV_URL_MAX] = "", at[IPTV_URL_MAX] = "";
    const char *words = what == WEB_SEARCH ? web_req.words : NULL;
    int n, way = 1, robot = 0;
    if (!cd) { snprintf(err, errsz, "No memory"); return -1; }
    if (words) {
        set_stage("Searching the site...");
        n = web_search_site(s, words, rf, cd, at, sizeof at, next, &way, &robot, err, errsz);
        web_js_end = 0;
    } else n = web_links_of(web_req.url, from_page, NULL, rf, cd, at, sizeof at, next, &robot, err, errsz);
    int hits = words && n ? web_hits(cd, n, words) : 0;
    if (words && hits) web_order(cd, n, words);
    if (rf) fprintf(rf, "result: %d links%s\n", n, words ? hits ? ", with the words" : ", none with the words" : "");
    plog("web: %s: %d links (%d with the words, way %d)", words ? "search" : web_req.url, n, hits, way);
    if (!n) {
        free(cd);
        if (robot) snprintf(err, errsz, "%s", CIO_CHECK_MSG);
        else if (words && !way && web_late) snprintf(err, errsz, "The site was too slow: its search box was not reached");
        else if (words && !way) snprintf(err, errsz, WEB_NO_SEARCH);
        else if (words) snprintf(err, errsz, "Nothing found");
        else if (!err[0]) snprintf(err, errsz, "No links on this page");
        return -1;
    }
    err[0] = 0;
    if (what == WEB_MORE && ia_keep_on) {                    /* the ones shown so far, then the new ones */
        const char *g = ia_keep.count ? ia_keep.items[0].group : s->name;
        for (int i = 0; i < ia_keep.count; i++) {
            const Channel *c = &ia_keep.items[i];
            if (!strncmp(c->url, "web-more:", 9)) continue;
            const char *vals[1] = { channel_extra(&ia_keep, c, CX_POSTER) };
            channel_list_add(out, c, "p", vals, 420);
        }
        int first = out->count;
        for (int i = 0; i < n; i++) if (!web_known(out, cd[i].url)) web_add_row(out, g, cd[i].title, "web:", cd[i].url, cd[i].img);
        if (out->count > first && next[0]) web_add_row(out, g, "Next page", "web-more:", next, NULL);
        ia_sel_after = first;
        if (out->count == first) snprintf(note, notesz, "No more pages");
    } else {
        if (!words) web_episodes_first(cd, n);
        web_put(out, s->name, cd, n, NULL, next[0] ? next : NULL, words);
        if (words && !hits) snprintf(note, notesz, "No title has these words: the links the site showed");
    }
    snprintf(web_at, sizeof web_at, "%s", at);
    free(cd);
    return 0;
}

/* 1.2.11: a PeerTube page / player: its video from the site's interface, with its subtitles. 1 = sc has it */
static int web_pt_video(WebScan *sc, const char *page, const char *referer, FILE *rf)
{
    char api[IPTV_URL_MAX], base[IPTV_URL_MAX], e[160] = "", cap[IPTV_URL_MAX + 12];
    if (pt_api(page, api, sizeof api) != 2) return 0;
    Mem m;
    int ok = web_fetch(api, referer, &m, base, sizeof base, rf, e, sizeof e) == 0 && m.buf && pt_video(m.buf, m.len, api, sc);
    free(m.buf);
    if (rf) fprintf(rf, "PeerTube's video data: %s\n", ok ? "found" : "nothing to play in it");
    if (ok && !net_cancel) {
        snprintf(cap, sizeof cap, "%s/captions", api);
        if (web_fetch(cap, referer, &m, base, sizeof base, rf, e, sizeof e) == 0 && m.buf) pt_captions(m.buf, m.len, api, sc);
        free(m.buf);
    }
    return ok;
}
static int web_mc_video(WebScan *sc, const char *page, const char *referer, FILE *rf)   /* 1.2.13: MediaCMS's, the same way */
{
    char api[IPTV_URL_MAX], base[IPTV_URL_MAX], e[160] = "";
    if (mc_api(page, api, sizeof api) != 2) return 0;
    Mem m;
    int ok = web_fetch(api, referer, &m, base, sizeof base, rf, e, sizeof e) == 0 && m.buf && mc_video(m.buf, m.len, api, sc);
    free(m.buf);
    if (rf) fprintf(rf, "MediaCMS's video data: %s\n", ok ? "found" : "nothing to play in it");
    return ok;
}
static int web_oa_video(WebScan *sc, const char *api, const char *page, FILE *rf)   /* 1.2.14: an open archive's video */
{
    char base[IPTV_URL_MAX], e[160] = "";
    Mem m;
    int ok = web_fetch(api, NULL, &m, base, sizeof base, rf, e, sizeof e) == 0 && m.buf && oa_video(m.buf, m.len, api, sc);
    free(m.buf);
    if (ok && !sc->title[0]) {                               /* (the NASA library's has none in it: the row's) */
        for (int i = 0; i < ia_keep.count && ia_keep_on; i++)
            if (web_is_card(&ia_keep.items[i]) && !strcmp(ia_keep.items[i].url + 4, page)) snprintf(sc->title, sizeof sc->title, "%s", ia_keep.items[i].name);
        char *d = strstr(sc->title, " \xC2\xB7 ");
        if (d) *d = 0;
        if (!sc->title[0]) snprintf(sc->title, sizeof sc->title, "%s", strrchr(api, '/') + 1);
    }
    if (rf) fprintf(rf, "the archive's video data: %s\n", ok ? "found" : "nothing to play in it");
    return ok;
}
/* 1.2.11: a feed's items: the ones with a file play at once, the others lead to their pages. How many */
static int web_feed_rows(const Source *s, const char *b, size_t len, const char *base, FILE *rf, ChannelList *out)
{
    WebFeedItem *it = malloc(sizeof *it * WEB_MAX_FEED);
    char title[IPTV_NAME_MAX] = "";
    int n = it ? web_feed(b, len, base, it, WEB_MAX_FEED, title, sizeof title) : 0, files = 0;
    if (rf) fprintf(rf, "a feed: '%s', %d items\n", title, n);
    for (int i = 0; i < n; i++) {
        if (!it[i].kind) { web_add_row(out, title[0] ? title : s->name, it[i].title, "web:", it[i].url, it[i].img); continue; }
        Channel c;
        char d[24] = "", y[460];
        memset(&c, 0, sizeof c);
        snprintf(c.name, sizeof c.name, "%s", it[i].title);
        snprintf(c.group, sizeof c.group, "%s", title[0] ? title : s->name);
        web_with_headers(it[i].url, base, c.url, sizeof c.url);
        c.kind = it[i].kind == WV_FILE ? CH_FILM : CH_LIVE;
        if (it[i].dur_s >= 60) snprintf(d, sizeof d, "%d min", it[i].dur_s / 60);
        snprintf(y, sizeof y, "%s%s%s%s%s", it[i].date, it[i].date[0] && d[0] ? " \xC2\xB7 " : "", d, it[i].date[0] || d[0] ? " \xC2\xB7 " : "", it[i].plot);
        const char *vals[2] = { it[i].img, y };
        if (channel_list_add(out, &c, "pd", vals, 420) == 0) files++;
    }
    free(it);
    if (rf) fprintf(rf, "result: %d rows, %d of them play\n", out->count, files);
    return out->count;
}

/* a page (pu): its videos; without one, its links. from_page: the page whose row led here (NULL = the playlist itself);
 * force: its scripts run even if it has enough links as it is */
static int web_page_videos(const Source *s, const char *pu, const char *from_page, int force, FILE *rf, ChannelList *out, char *err, size_t errsz, char *note, size_t notesz)
{
    WebScan *sc = calloc(1, sizeof *sc);
    if (!sc) { snprintf(err, errsz, "No memory"); return -1; }
    int ret = -1, cred = !from_page && s->pass[0] != 0;      /* (user: the search address since 1.2.8) */
    if (rf) fprintf(rf, "page: %s\n", pu);
    Mem m = {0};
    char herr[160] = "", base[IPTV_URL_MAX] = "";
    int direct = 0;                                          /* 1.2.11: a row of a PeerTube site's list: its video's data at once */
    if (!from_page && !force && pt_index(pu)) {              /* 1.2.12: the search over all PeerTube sites: the newest, or only its search row */
        char api[IPTV_URL_MAX], next[IPTV_URL_MAX] = "", at[IPTV_URL_MAX];
        int rob = 0;
        WebCard *cd = malloc(sizeof *cd * WEB_MAX_CARDS);
        if (!web_tmpl[0]) pt_search(pu, web_tmpl, sizeof web_tmpl);
        int n = cd && pt_api(pu, api, sizeof api) == 1 ? web_links_of(api, pu, NULL, rf, cd, at, sizeof at, next, &rob, err, errsz) : 0;
        web_put(out, s->name, cd, n, NULL, n && next[0] ? next : NULL, NULL);
        snprintf(web_at, sizeof web_at, "%s", pu);
        if (!n) snprintf(note, notesz, "%s", T("Use Search the site to find videos"));
        err[0] = 0;
        plog("web: %s: PeerTube's search, %d videos", pu, n);
        free(cd);
        free(sc);
        return 0;
    }
    if (!force && oa_site(pu)) {                             /* 1.2.14: the NASA library, media.ccc.de */
        char api[IPTV_URL_MAX], next[IPTV_URL_MAX] = "", at[IPTV_URL_MAX];
        int k = oa_api(pu, api, sizeof api), rob = 0;
        if (!web_tmpl[0]) oa_search(pu, web_tmpl, sizeof web_tmpl);
        if (rf) fprintf(rf, "an open archive: %s\n", k ? api : "another page of it");
        if (k == 2) direct = web_oa_video(sc, api, pu, rf);
        WebCard *cd = k == 1 ? malloc(sizeof *cd * WEB_MAX_CARDS) : NULL;
        int n = cd ? web_links_of(api, pu, NULL, rf, cd, at, sizeof at, next, &rob, err, errsz) : 0;
        err[0] = 0;
        if (n) {
            web_put(out, s->name, cd, n, NULL, next[0] ? next : NULL, NULL);
            snprintf(web_at, sizeof web_at, "%s", pu);
            plog("web: an open archive, %d videos", n);
        }
        free(cd);
        if (n) { free(sc); return 0; }
    }
    if (direct) ;
    else if (from_page && !force && web_tmpl[0] && pt_index(web_tmpl)) direct = web_pt_video(sc, pu, from_page, rf);
    else if (from_page && !force && web_tmpl[0] && strstr(web_tmpl, "/api/v1/search/")) {
        char h[IPTV_URL_MAX];
        web_home(pu, h, sizeof h);
        if (!strncmp(web_tmpl, h, strlen(h))) direct = web_pt_video(sc, pu, from_page, rf);
    } else if (from_page && !force && strstr(web_tmpl, "/api/v1/search?q=")) direct = web_mc_video(sc, pu, from_page, rf);   /* 1.2.13 */
    http_final = base;                                       /* 1.2.1: links are relative to the address that answered */
    http_final_cap = sizeof base;                            /* (archive.org/download/ID -> .../ID/ : its files) */
    http_referer = from_page && from_page[0] ? from_page : NULL;   /* 1.2.8 */
    char prov[IPTV_URL_MAX];
    if (!direct && !strpbrk(pu, "\"<>") && web_provider(pu, prov, sizeof prov) && (m.buf = malloc(IPTV_URL_MAX + 40))) {   /* 1.2.12: a provider's player given as the page */
        m.len = (size_t)snprintf(m.buf, IPTV_URL_MAX + 40, "<iframe src=\"%s\"></iframe>", pu);
    }
    int rc = direct || m.buf ? 0 : http_get(pu, cred ? s->user : NULL, cred ? s->pass : NULL, &m, herr, sizeof herr);
    http_referer = NULL;
    http_final = NULL;
    if (!base[0]) snprintf(base, sizeof base, "%s", pu);
    else if (strcmp(base, pu) && rf) fprintf(rf, "the page answered from: %s\n", base);
    if (rc == 0 && base[0] && base[strlen(base) - 1] != '/' && (strstr(base, "archive.org/download/") ||
        (m.buf && m.len > 16 && ci_find(m.buf, m.len < 4096 ? m.len : 4096, "<title>Index of")))) {
        const char *last = strrchr(base, '/');               /* a folder's list without its last "/": the links are
                                                              * inside the folder (the user's aaa-archive) */
        if (last && !strchr(last, '.') && !strchr(last, '?') && strlen(base) + 1 < sizeof base) strcat(base, "/");
    }
    sc->max_depth = 2;                                       /* 1.2.4y: a player page inside an embed page too */
    if (rc == 0 && !direct && m.buf && web_is_feed(m.buf, m.len)) {   /* 1.2.11: a feed: its items */
        int n = web_feed_rows(s, m.buf, m.len, base, rf, out);
        free(m.buf);
        free(sc);
        if (!n) { snprintf(err, errsz, "Nothing to play in this feed"); return -1; }
        snprintf(web_at, sizeof web_at, "%s", base);
        plog("web: %s: a feed, %d rows", pu, n);
        return 0;
    }
    if (rc == 0 && !direct && m.buf && oc_site(m.buf, m.len)) {   /* 1.2.13: Owncast: is the channel on now? */
        char h[IPTV_URL_MAX], su[IPTV_URL_MAX + 12], sb[IPTV_URL_MAX], e2[160];
        Mem sm;
        web_home(base, h, sizeof h);
        snprintf(su, sizeof su, "%sapi/status", h);
        int on = web_fetch(su, base, &sm, sb, sizeof sb, rf, e2, sizeof e2) == 0 && sm.buf ? oc_status(sm.buf, sm.len) : -1;
        free(sm.buf);
        if (on == 0) {
            snprintf(err, errsz, "This Owncast channel is not live now");
            if (rf) fprintf(rf, "an Owncast channel, not live now\n");
            free(m.buf);
            free(sc);
            return -1;
        }
        if (on == 1) {
            snprintf(su, sizeof su, "%shls/stream.m3u8", h);
            Channel c;
            WebScan *t = calloc(1, sizeof *t);
            if (t) web_scan(m.buf, m.len, base, t);
            memset(&c, 0, sizeof c);
            snprintf(c.name, sizeof c.name, "%s", t && t->title[0] ? t->title : s->name);
            snprintf(c.group, sizeof c.group, "%s", s->name);
            web_with_headers(su, base, c.url, sizeof c.url);
            c.kind = CH_LIVE;
            const char *vals[2] = { t ? t->poster : "", t ? t->plot : "" };
            channel_list_add(out, &c, "pd", vals, 420);
            snprintf(web_at, sizeof web_at, "%s", base);
            web_found_one = from_page != NULL;
            plog("web: %s: Owncast, live", pu);
            free(t);
            free(m.buf);
            free(sc);
            return 0;
        }
    }
    int pt = rc == 0 && !direct && m.buf && !force ? pt_site(m.buf, m.len) ? 1 : mc_site(m.buf, m.len) ? 2 : 0 : 0;   /* 1.2.11: PeerTube: through its interface, without its scripts (1.2.13: 2 MediaCMS) */
    if (pt) {
        char api[IPTV_URL_MAX], next[IPTV_URL_MAX], at[IPTV_URL_MAX];
        int k = pt == 1 ? pt_api(base, api, sizeof api) : mc_api(base, api, sizeof api), rob = 0;
        if (rf) fprintf(rf, "a %s site: %s\n", pt == 1 ? "PeerTube" : "MediaCMS", k ? api : "a page without videos");
        if (k == 2) direct = pt == 1 ? web_pt_video(sc, base, base, rf) : web_mc_video(sc, base, base, rf);
        WebCard *cd = k == 1 ? malloc(sizeof *cd * WEB_MAX_CARDS) : NULL;
        int n = cd ? web_links_of(api, base, NULL, rf, cd, at, sizeof at, next, &rob, err, errsz) : 0;
        err[0] = 0;
        if (n) {
            web_learn_search(m.buf, m.len, base);
            web_put(out, s->name, cd, n, NULL, next[0] ? next : NULL, NULL);
            snprintf(web_at, sizeof web_at, "%s", base);
            plog("web: %s: %s, %d videos", pu, pt == 1 ? "PeerTube" : "MediaCMS", n);
        }
        free(cd);
        if (n) { free(m.buf); free(sc); return 0; }
    }
    if (rc == 0 && !direct) web_scan(m.buf, m.len, base, sc);
    else if (direct && m.buf) { free(m.buf); memset(&m, 0, sizeof m); }   /* (its video is known) */
    if (direct && !m.buf && !(m.buf = calloc(1, 1))) rc = -1;
    if (!from_page) snprintf(web_title, sizeof web_title, "%s", sc->title);   /* 1.2.14 */
    int robot = rc == 0 ? cio_check_page(m.buf, m.len) : !strcmp(herr, CIO_CHECK_MSG);   /* 1.2.4z */
    if (robot && !from_page && !sc->n && !net_cancel) {      /* 1.2.12: the page is for browsers only: does the site give a feed for programs? (one that wants the test too is left) */
        static const char *const FEEDS[] = { "feed/", "rss.xml" };
        char h[IPTV_URL_MAX], fu[IPTV_URL_MAX + 12], fb[IPTV_URL_MAX], fe2[160];
        web_home(base, h, sizeof h);
        for (int k = 0; k < 2; k++) {
            Mem f2;
            snprintf(fu, sizeof fu, "%s%s", h, FEEDS[k]);
            int n = web_fetch(fu, NULL, &f2, fb, sizeof fb, rf, fe2, sizeof fe2) == 0 && f2.buf && web_is_feed(f2.buf, f2.len) ? web_feed_rows(s, f2.buf, f2.len, fb, rf, out) : 0;
            free(f2.buf);
            if (n) {
                snprintf(note, notesz, "%s", T("The page wants a robot test: the site's open feed is listed"));
                snprintf(web_at, sizeof web_at, "%s", base);
                plog("web: %s: a robot test; its feed: %d rows", pu, n);
                free(m.buf);
                free(sc);
                return 0;
            }
            if (!strcmp(fe2, CIO_CHECK_MSG)) break;
        }
    }
    if (rf && rc == 0 && robot) fprintf(rf, "robot test: the page has '%s'\n", cio_check_why(m.buf, m.len));   /* 1.2.6 */
    if (rf) fprintf(rf, "answer: %s, %u KB; title '%s'; scripts %d, JavaScript player %d, DRM named %d; %d videos, %d inner pages\n",
                    rc == 0 ? "ok" : herr, (unsigned)(m.len >> 10), sc->title, sc->scripts, sc->js_player, sc->drm, sc->n, sc->nframes);
    WebKeep keep;                                            /* 1.2.8 */
    memset(&keep, 0, sizeof keep);
    int film = 0;                                            /* 1.2.11: a list, but it names a player / says it is a film's page: its scripts run on */
    int home = 0, held = 0;                                  /* a home page with enough links as it is: its scripts wait for the user's word */
    if (rc == 0) {
        char h[IPTV_URL_MAX];
        web_learn_search(m.buf, m.len, base);
        web_home(base, h, sizeof h);
        home = web_same_page(h, base);                       /* (1.2.9: "https://site" too) */
        /* 1.2.9: any page that is mostly a list (12 pictures the lists before do not have), unless it names a player or
         * says it is one film's page */
        int pics = force || sc->n ? 0 : web_card_pics(m.buf, m.len, base, from_page != NULL);
        film = !home && pics >= 12;
        held = pics >= 6 && (home || (pics >= 12 && !sc->js_player && !web_item_page(m.buf, m.len)));
        if (rf) fprintf(rf, "%d pictured links as it is%s\n", pics, held ? ": listed without its scripts" : "");
    }
    if (rc == 0 && !direct && !held && !robot && !web_has_video(sc)) web_ask_page(sc, m.buf, m.len, base, rf);   /* 1.2.18 */
    /* the pages shown inside it (1.2.4y: and those inside them: two steps), each asked as a browser does, with
     * the page it is in as its Referer (embedded players answered 403 without it) */
    /* 1.2.7: first all of them as they are; when there is no video and the user allows it, the page's scripts run, then
     * those of the inner pages (the new ones too), until one gives a video */
    Mem fpage[WEB_MAX_FRAMES];
    char (*fat)[IPTV_URL_MAX] = calloc(WEB_MAX_FRAMES, sizeof *fat);
    JsWebResult *jr = settings.web_js && js_web_available() && !held ? calloc(1, sizeof *jr) : NULL;
    int js_runs = 0, js_drm = 0, js_robot = 0, js_blob = 0;
    const char *js_ended = "";
    memset(fpage, 0, sizeof fpage);
#define JS_SEEN() do { js_runs++; js_drm |= jr->drm; js_robot |= jr->robot; js_blob |= jr->blob; js_ended = jr->ended ? jr->ended : ""; } while (0)
    for (int k = 0, js_k = -1; rc == 0 && fat && !net_cancel; k++) {
        if (js_runs && web_has_video(sc)) break;
        if (k >= sc->nframes) {                              /* (all read) */
            if (!jr || robot || web_has_video(sc) || js_runs >= 5) break;
            if (js_k < 0) {
                web_js_list = force || film ? 0 : home ? 6 : 12;     /* 1.2.10: a page that turns out to be a list */
                web_js_home = home;
                web_run_js(sc, m.buf, m.len, base, from_page, rf, jr, &keep, NULL);
                web_js_list = 0;
                JS_SEEN();
                js_k = 0;
                if (!strcmp(js_ended, "list")) { held = 1; break; }
            }
            else {
                while (js_k < sc->nframes && !fpage[js_k].buf) js_k++;
                if (js_k >= sc->nframes) break;
                int from = sc->frame_from[js_k];
                sc->cur_page = js_k + 1;
                web_run_js(sc, fpage[js_k].buf, fpage[js_k].len, fat[js_k], from ? sc->frames[from - 1] : base, rf, jr, NULL, NULL);
                sc->cur_page = 0;
                JS_SEEN();
                js_k++;
            }
            set_stage("Reading the page...");
            k--;
            if (k + 1 >= sc->nframes && js_k >= sc->nframes) break;
            continue;
        }
        char fu[IPTV_URL_MAX], fe[160] = "";
        snprintf(fu, sizeof fu, "%s", sc->frames[k]);
        int from = sc->frame_from[k];
        if (strstr(fu, "/videos/embed/")) {                  /* 1.2.11: a PeerTube site's player: its data (else as any other) */
            sc->cur_page = k + 1;
            int ok = web_pt_video(sc, fu, from ? sc->frames[from - 1] : base, rf);
            sc->cur_page = 0;
            if (ok) continue;
        }
        Mem fm = {0};
        int before = sc->n, fbefore = sc->nframes;
        char fbase[IPTV_URL_MAX] = "";
        http_final = fbase;
        http_final_cap = sizeof fbase;
        http_referer = from ? sc->frames[from - 1] : base;
        int frc = http_get(fu, NULL, NULL, &fm, fe, sizeof fe);
        http_final = NULL;
        http_referer = NULL;
        if (!fbase[0]) snprintf(fbase, sizeof fbase, "%s", fu);
        sc->cur_page = k + 1;
        if (frc == 0) web_scan(fm.buf, fm.len, fbase, sc);
        if (frc == 0 ? cio_check_page(fm.buf, fm.len) : !strcmp(fe, CIO_CHECK_MSG)) robot = 1;   /* 1.2.4z */
        sc->cur_page = 0;
        if (rf) fprintf(rf, "inner page %s%s: %s, %d videos, %d pages inside\n", fu, from ? " (inside an inner page)" : "",
                        fe[0] ? fe : "ok", sc->n - before, sc->nframes - fbefore);
        if (jr && frc == 0) { fpage[k] = fm; snprintf(fat[k], sizeof fat[k], "%s", fbase); }   /* 1.2.7 (kept for its scripts) */
        else free(fm.buf);
    }
    if (rc == 0 && !held && !web_has_video(sc)) web_parts(sc);   /* 1.2.16 */
    if (rc == 0 && rf && !held && !web_has_video(sc)) {      /* 1.2.17: what its scripts say about a video, for the next version */
        char *hb = malloc(16384);
        if (hb && web_hints(m.buf, m.len, hb, 16384) > 0) fprintf(rf, "in its scripts:\n%s", hb);
        free(hb);
    }
#undef JS_SEEN
    for (int k = 0; k < WEB_MAX_FRAMES; k++) free(fpage[k].buf);
    free(fat);
    free(jr);
    int vbits[WEB_MAX_VIDEOS] = {0}, all_bits = 0, checked = 0;
    for (int k = 0; k < sc->n && checked < 3 && !net_cancel; k++) {   /* the HLS playlists: what the Vita cannot */
        if (sc->v[k].kind != WV_HLS) continue;
        checked++;
        Mem hm = {0};
        char he[160] = "";
        http_referer = sc->v[k].page ? sc->frames[sc->v[k].page - 1] : pu;   /* (1.2.4y: as it will be asked) */
        int hrc = http_get(sc->v[k].url, NULL, NULL, &hm, he, sizeof he);
        http_referer = NULL;
        if (hrc == 0) { vbits[k] = web_hls_check(hm.buf, hm.len); all_bits |= vbits[k]; }
        else if (rf) fprintf(rf, "playlist %s: %s\n", sc->v[k].url, he);
        HlsVariant *hv = hrc == 0 && (vbits[k] & WH_MASTER) ? malloc(sizeof *hv * 32) : NULL;   /* 1.2.10: a film or live: its first variant says */
        if (hv && hls_parse_master(hm.buf, sc->v[k].url, hv, 32) > 0) {
            Mem vm = {0};
            http_referer = sc->v[k].page ? sc->frames[sc->v[k].page - 1] : pu;
            if (http_get(hv[0].uri, NULL, NULL, &vm, he, sizeof he) == 0) vbits[k] |= web_hls_check(vm.buf, vm.len) & WH_VOD;
            http_referer = NULL;
            free(vm.buf);
        }
        free(hv);
        free(hm.buf);
    }
    /* 1.2.13: DASH: beside an HLS list or a file it is the same video once more; alone it plays: a film or live, its problems */
    char dash_no[WEB_MAX_VIDEOS] = {0}, dash_why[128] = "";
    int other = 0;
    for (int k = 0; k < sc->n; k++) if (sc->v[k].kind != WV_DASH) other = 1;
    for (int k = 0; k < sc->n && k < 3 && !other && !net_cancel; k++) {
        Mem dm = {0};
        char he[160] = "";
        http_referer = sc->v[k].page ? sc->frames[sc->v[k].page - 1] : pu;
        int dr = http_get(sc->v[k].url, NULL, NULL, &dm, he, sizeof he);
        http_referer = NULL;
        char *mt = dr == 0 && dash_is_mpd(dm.buf, dm.len) ? malloc(65536) : NULL;
        if (mt) {
            if (dash_master(dm.buf, mt, 65536, dash_why, sizeof dash_why) < 0) dash_no[k] = 1;
            else if (!dash_is_live(dm.buf)) vbits[k] |= WH_VOD;
        } else if (rf) fprintf(rf, "DASH list %s: %s\n", sc->v[k].url, he[0] ? he : "not one");
        free(mt);
        free(dm.buf);
    }
    const char *why[WEB_MAX_VIDEOS];
    int added = 0, left = 0, playable = 0;
    for (int k = 0; k < sc->n; k++) {
        const WebVideo *v = &sc->v[k];
        why[k] = v->kind == WV_DASH && other ? "DASH: the same as the others" :   /* 1.2.13 */
                 dash_no[k] ? dash_why :
                 (vbits[k] & WH_DRM) ? "encrypted (DRM)" : ((vbits[k] & WH_AES) && !hlsaes_available()) ? "encrypted (AES)" :   /* (1.2.2: AES-128 plays) */
                 (vbits[k] & WH_HEVC) && !tsp_hevc_on() ? (tsp_hevc_built() ? "H.265 only: turn on \"H.265 video\" in Settings" : "H.265 only") : NULL;   /* (1.2.2b: fMP4 HLS plays) */
        if (rf) fprintf(rf, "video %d: %s %s: %s\n", k + 1, v->kind == WV_HLS ? "HLS" : v->kind == WV_DASH ? "DASH" : "file", v->url, why[k] ? why[k] : "plays");
        if (why[k]) left++; else playable++;
    }
    for (int k = 0; k < sc->n; k++) {
        const WebVideo *v = &sc->v[k];
        if (why[k]) continue;
        Channel c;
        memset(&c, 0, sizeof c);
        const char *t = v->title[0] ? v->title : sc->title[0] ? sc->title : s->name;
        if (playable > 1 && !v->title[0]) snprintf(c.name, sizeof c.name, "%.80s (%d)", t, added + 1);
        else snprintf(c.name, sizeof c.name, "%s", t);
        snprintf(c.group, sizeof c.group, "%s", s->name);
        web_with_headers(v->url, v->page ? sc->frames[v->page - 1] : pu, c.url, sizeof c.url);   /* 1.5.1: as a browser, from the page
                                                             * (1.2.4y: the inner page it was found in) */
        c.kind = v->kind == WV_FILE || (vbits[k] & WH_VOD) ? CH_FILM : CH_LIVE;   /* (HLS: a stream; 1.2.10: with an end: a film, with jumps) */
        const char *vals[2] = { sc->poster, sc->plot };
        if (channel_list_add(out, &c, "pd", vals, 420) == 0) added++;
        if (playable == 1 && c.kind == CH_FILM) web_subs_load(sc, c.url, pu, rf);   /* 1.2.10 */
    }
    if (!added) {
        if (robot) snprintf(err, errsz, "%s", CIO_CHECK_MSG);   /* 1.2.4z: said plainly, never answered */
        else if (!sc->n && sc->youtube && !sc->nframes) snprintf(err, errsz, "The video is on YouTube: the app does not play it");   /* 1.2.10 */
        else if (js_runs && !sc->n && !all_bits) {           /* 1.2.7: its scripts ran, and nothing */
            snprintf(err, errsz, "%s", js_drm ? "The video is encrypted (DRM): the Vita cannot play it" :
                     js_blob ? "The page makes its playlist inside itself: the Vita cannot play it" :
                     !strcmp(js_ended, "memory") ? "The page's scripts need more memory than there is" :   /* (1.2.18: these two first: a login box's robot test was named) */
                     !strcmp(js_ended, "time") ? "The page's scripts took too long (webcheck.txt says more)" :
                     js_robot ? "No video came: the page has a robot test, which the Vita does not answer" :
                     "The page's scripts ran, but no video came out (webcheck.txt says more)");
        } else {
            const char *w = dash_why[0] ? dash_why : web_reason(sc, rc == 0 ? "" : herr, all_bits);
            if (!settings.web_js && js_web_available() && strstr(w, "with JavaScript")) w = "The site makes its video with JavaScript: turn on \"JavaScript on web pages\" in Settings";
            if ((all_bits & WH_HEVC) && tsp_hevc_built() && !tsp_hevc_on() && strstr(w, "H.265")) w = "H.265 (HEVC) video: turn on \"H.265 video\" in Settings";   /* 1.2.16 */
            snprintf(err, errsz, "%s", w);
        }
        if (rf) fprintf(rf, "result: nothing to play: %s\n", err);
        /* 1.2.8: no video: the pages it leads to */
        if (rc == 0 && !net_cancel) {
            WebCard *cd = malloc(sizeof *cd * WEB_MAX_CARDS);
            char next[IPTV_URL_MAX] = "";
            int nc = cd && keep.html ? web_cards(keep.html, keep.len, keep.url, cd, WEB_MAX_CARDS) : 0;
            if (cd && nc < 3) nc = web_cards(m.buf, m.len, base, cd, WEB_MAX_CARDS);
            if (keep.html) web_learn_search(keep.html, keep.len, keep.url);
            if (!web_next_page(m.buf, m.len, base, next, sizeof next) && !(keep.html && web_next_page(keep.html, keep.len, keep.url, next, sizeof next))) next[0] = 0;
            int all = nc;
            if (from_page) nc = web_new_cards(cd, nc);       /* (from a row: not what the list before had) */
            if (nc > 0) nc = web_episodes_first(cd, nc);
            if (nc >= (from_page ? 1 : 2) || (!from_page && (web_tmpl[0] || web_os[0] || strstr(s->user, "%s")) && !robot)) {
                web_put(out, s->name, cd, nc, held ? base : NULL, next[0] && nc ? next : NULL, NULL);
                snprintf(web_at, sizeof web_at, "%s", base);
                if (held) snprintf(note, notesz, T("%d links on this page"), nc);
                else snprintf(note, notesz, T("No video here, the page's links are listed. (%s)"), T(err));
                err[0] = 0;
                added = nc ? nc : 1;
                ret = 0;
            }
            char feed[IPTV_URL_MAX];                         /* 1.2.11: the page's feed: instead of a poor list, beside a good one */
            if (!from_page && web_feed_link(keep.html && keep.len ? keep.html : m.buf, keep.html && keep.len ? keep.len : m.len, base, feed, sizeof feed)) {
                if (ret == 0 && nc >= 3) web_add_row(out, s->name, T("The site's feed (RSS)"), "web:", feed, NULL);
                else {
                    Mem f2;
                    char fb[IPTV_URL_MAX], fe2[160] = "";
                    ChannelList l2;
                    memset(&l2, 0, sizeof l2);
                    int k = web_fetch(feed, base, &f2, fb, sizeof fb, rf, fe2, sizeof fe2) == 0 && web_is_feed(f2.buf, f2.len) ? web_feed_rows(s, f2.buf, f2.len, fb, rf, &l2) : 0;
                    if (k) {
                        channel_list_free(out);
                        *out = l2;
                        memset(&l2, 0, sizeof l2);
                        snprintf(web_at, sizeof web_at, "%s", base);
                        snprintf(note, notesz, "%s", T("No video on the page itself: its feed is listed"));
                        err[0] = 0;
                        added = k;
                        ret = 0;
                    }
                    channel_list_free(&l2);
                    free(f2.buf);
                }
            }
            if (rf) fprintf(rf, "links: %d%s, %d listed; its search: %s\n", all, from_page ? " with the known ones" : "", ret == 0 ? nc : 0, s->user[0] ? s->user : web_tmpl[0] ? web_tmpl : web_os[0] ? web_os : "not described");
            free(cd);
        }
    } else {
        ret = 0;
        snprintf(web_at, sizeof web_at, "%s", base);
        web_found_one = from_page && added == 1;   /* 1.2.8: it plays at once */
        if (!from_page) {                           /* (a page with a video and a list: the list too) */
            WebCard *cd = malloc(sizeof *cd * WEB_MAX_CARDS);
            int nc = cd ? web_cards(keep.html ? keep.html : m.buf, keep.html ? keep.len : m.len, keep.html ? keep.url : base, cd, WEB_MAX_CARDS) : 0;
            if (nc >= 3) web_add_row(out, s->name, "Links on this page", "web-links:", base, NULL);
            if (rf) fprintf(rf, "links: %d\n", nc);
            free(cd);
        }
        if (left) snprintf(note, notesz, "%d videos left out (the Vita cannot play them: see webcheck.txt)", left);
        if (rf) fprintf(rf, "result: %d to play, %d left out\n", added, left);
    }
    free(keep.html);
    free(m.buf);
    plog("web: %s: %d videos (%d left out), %d rows%s%s", pu, sc->n, left, out->count, ret == 0 ? "" : ": ", ret == 0 ? "" : err);
    free(sc);
    return ret;
}
/* ---- 1.2.14: the home network's media servers (dlna.h). Rows: "web:dlna:..." a folder, the files play as films ---- */
#ifndef DLNA_MS
#define DLNA_MS 3000
#endif
static int dlna_folder(const char *at, FILE *rf, const char *group, ChannelList *out, char *err, size_t errsz)   /* how many rows; -1 = failed */
{
    int start, ver, ret = 0, total = 0, n = -1;
    char *id = malloc(1024), *ctl = id ? id + 400 : NULL, *body = malloc(4096), hd[160];
    DlnaItem *it = malloc(sizeof *it * DLNA_PAGE);
    Mem m = {0};
    if (!id || !body || !it) snprintf(err, errsz, "No memory");
    else if (!dlna_unpack(at, &start, &ver, id, 400, ctl, 600) || !dlna_browse(id, start, ver, body, 4096)) snprintf(err, errsz, "Bad address");
    else {
        snprintf(hd, sizeof hd, "Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"urn:schemas-upnp-org:service:ContentDirectory:%d#Browse\"\r\n", ver);
        http_body = body;
        http_hdrs = hd;
        int r = http_get(ctl, NULL, NULL, &m, err, errsz);
        http_body = http_hdrs = NULL;
        if (rf) fprintf(rf, "folder %s from %d: %s, %u KB\n", id, start, r == 0 ? "ok" : err, (unsigned)(m.len >> 10));
        if (r == 0 && (n = dlna_items(m.buf, m.len, ctl, it, DLNA_PAGE, &ret, &total)) < 0) snprintf(err, errsz, "The media server's answer was not understood");
    }
    for (int i = 0; i < n; i++) {
        const DlnaItem *x = &it[i];
        char u[IPTV_URL_MAX];
        if (x->dir) { if (dlna_pack(u, sizeof u - 4, 0, ver, x->id, ctl)) web_add_row(out, group, x->title, "web:", u, x->img); continue; }
        Channel c;
        char d[24] = "";
        memset(&c, 0, sizeof c);
        snprintf(c.name, sizeof c.name, "%s", x->title);
        snprintf(c.group, sizeof c.group, "%s", group);
        snprintf(c.url, sizeof c.url, "%s", x->url);
        c.kind = x->live ? CH_LIVE : CH_FILM;
        if (x->dur_s >= 60) snprintf(d, sizeof d, "%d min", x->dur_s / 60);
        const char *vals[2] = { x->img, d };
        channel_list_add(out, &c, "pd", vals, 420);
    }
    if (n >= 0 && ret > 0 && start + ret < total) {
        char u[IPTV_URL_MAX];
        if (dlna_pack(u, sizeof u - 9, start + ret, ver, id, ctl)) web_add_row(out, group, "Next page", "web-more:", u, NULL);
    }
    if (rf) fprintf(rf, "result: %d rows (%d of %d)\n", n, ret, total);
    free(m.buf);
    free(it);
    free(body);
    free(id);
    return n;
}
static int dlna_page(const Source *s, const char *url, int more, FILE *rf, ChannelList *out, char *err, size_t errsz, char *note, size_t notesz)
{
    const char *group = s->name;
    snprintf(web_at, sizeof web_at, "%s", url ? url : "dlna");
    if (url) {
        if (more && ia_keep_on) {                            /* the rows so far, then the new ones */
            if (ia_keep.count) group = ia_keep.items[0].group;
            for (int i = 0; i < ia_keep.count; i++) {
                const Channel *c = &ia_keep.items[i];
                if (!strncmp(c->url, "web-more:", 9)) continue;
                const char *vals[2] = { channel_extra(&ia_keep, c, CX_POSTER), channel_extra(&ia_keep, c, CX_PLOT) };
                channel_list_add(out, c, "pd", vals, 420);
            }
        }
        int first = out->count, n = dlna_folder(url, rf, group, out, err, errsz);
        if (n < 0) return -1;
        if (more) { ia_sel_after = first; if (out->count == first) snprintf(note, notesz, "No more pages"); return 0; }
        if (!out->count) { snprintf(err, errsz, "No folders or video files here"); return -1; }
        return 0;
    }
    char (*loc)[256] = malloc(sizeof *loc * DLNA_SERVERS);
    DlnaServer *sv = malloc(sizeof *sv);
    int found = loc && sv ? (set_stage("Looking for media servers on the home network..."), dlna_find(loc, DLNA_SERVERS, DLNA_MS, net_stop_cb, NULL)) : -1, n = 0;
    char u[IPTV_URL_MAX] = "";
    if (rf) fprintf(rf, "media servers' answers: %d\n", found);
    for (int i = 0; i < found && !net_cancel; i++) {
        Mem m = {0};
        char e[160] = "";
        int ok = http_get(loc[i], NULL, NULL, &m, e, sizeof e) == 0 && dlna_server(m.buf, m.len, loc[i], sv);
        if (rf) fprintf(rf, "%s: %s\n", loc[i], ok ? sv->name : e[0] ? e : "no folders to read");
        free(m.buf);
        if (!ok || !dlna_pack(u, sizeof u - 4, 0, sv->ver, "0", sv->ctl) || web_known(out, u)) continue;
        web_add_row(out, group, sv->name, "web:", u, sv->icon);
        n++;
    }
    free(loc);
    free(sv);
    plog("dlna: %d answers, %d media servers", found, n);
    if (!n) { snprintf(err, errsz, found < 0 ? "The home network could not be asked" : "No media server (DLNA) answered on the home network"); return -1; }
    if (n == 1) {                                            /* the only one: its folders at once */
        ChannelList l;
        channel_list_init(&l);
        char g[IPTV_NAME_MAX];
        snprintf(g, sizeof g, "%s", out->items[0].name);
        snprintf(u, sizeof u, "%s", out->items[0].url + 4);
        if (dlna_folder(u, rf, g, &l, err, errsz) > 0 && l.count) { channel_list_free(out); *out = l; } else channel_list_free(&l);
        err[0] = 0;
    }
    return 0;
}

/* 1.2.9: webcheck.txt keeps the last pages (five with the new one, 160 KB at most), the newest at the end */
#define WEB_REPORT_HEAD "Vita IPTV "
static FILE *web_report_open(void)
{
    enum { ROOM = 160 * 1024, PAGES = 4 };
    char *b = malloc(ROOM + 1), *from = NULL;
    FILE *f = b ? fopen(WEB_REPORT, "r") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long z = ftell(f);
        fseek(f, z > ROOM ? z - ROOM : 0, SEEK_SET);
        size_t n = fread(b, 1, ROOM, f);
        fclose(f);
        b[n] = 0;
        int k = 0;
        for (char *p = b + n; p-- > b && k < PAGES; )        /* (a whole page's part from its first line) */
            if (*p == 'V' && !strncmp(p, WEB_REPORT_HEAD, sizeof WEB_REPORT_HEAD - 1) && (p == b || p[-1] == '\n')) { from = p; k++; }
    }
    f = fopen(WEB_REPORT, "w");
    if (f && from) { fputs(from, f); fputc('\n', f); }
    if (f) fprintf(f, WEB_REPORT_HEAD "%s: web page check (%lld)\n", APP_VERSION, (long long)now_unix());
    free(b);
    return f;
}
static int load_web(const Source *s, ChannelList *out, char *err, size_t errsz, char *note, size_t notesz)
{
    if (!web_from_list) { web_clear(); memset(&web_req, 0, sizeof web_req); }
    int row = web_from_list, w = web_req.what, r;
    static char before[IPTV_URL_MAX];
    web_from_list = 0;
    web_found_one = 0;
    web_t0 = now_ms();                                       /* 1.2.10 */
    web_js_list = web_js_home = 0;
    web_title[0] = 0;
    web_subs_clear();
    snprintf(before, sizeof before, "%s", web_at);
    snprintf(web_from, sizeof web_from, "%s", web_at);
    FILE *rf = web_report_open();
    set_stage("Reading the page...");
    http_ua = WEB_UA;                                        /* 1.5.1 */
    http_jar = cio_web_jar();                                /* 1.2.4z: the site's cookies, as a browser */
    web_jf = NULL;
    if (s->type == SRC_JELLYFIN) jf_begin(s);                /* 1.2.13 */
    if (s->type == SRC_DLNA) r = dlna_page(s, row ? web_req.url : NULL, row && w == WEB_MORE, rf, out, err, errsz, note, notesz);   /* 1.2.14 */
    else if (web_jf && (!row || w == WEB_OPEN || w == WEB_FIND)) { snprintf(web_at, sizeof web_at, "%s", jf_at); r = jf_page(s, row ? web_req.url : NULL, rf, out, err, errsz, note, notesz); }
    else if (!row || w == WEB_OPEN || w == WEB_FIND) r = web_page_videos(s, row ? web_req.url : s->url, row ? before : NULL, row && w == WEB_FIND, rf, out, err, errsz, note, notesz);
    else r = web_page_links(s, w, before, rf, out, err, errsz, note, notesz);
    if (rf) fclose(rf);
    http_ua = NULL;
    http_jar = NULL;
    if (r != 0) snprintf(web_at, sizeof web_at, "%s", before);
    return r;
}

/* 1.5: an archive film opened ("ia:ID"): which file (asked once, then kept). Runs between frames (draws its own). */
static int ia_pending_vi = -1, ia_pending_act;      /* an archive film to open (1) / download (2) after this frame;
                                                     * 1.2.8: a web page's video to play (3), the site's search to ask for (4) */
static int ia_resolve(Channel *c)
{
    if (strncmp(c->url, "ia:", 3)) return 0;
    char id[96];
    snprintf(id, sizeof id, "%s", c->url + 3);
    ia_cache_load(IA_FILE);
    int dur = 0;
    const char *known = ia_cache_get(id, &dur);
    if (known) { snprintf(c->url, sizeof c->url, "%s", known); return 0; }
    if (net_offline(NULL)) { set_status(1, NO_NET_MSG, NULL); return -1; }
    draw_busy("Opening...", c->name);
    char mu[256], err[160] = "", url[IPTV_URL_MAX], why[160] = "";
    snprintf(mu, sizeof mu, "https://archive.org/metadata/%s", id);
    Mem m = {0};
    if (http_get(mu, NULL, NULL, &m, err, sizeof err) != 0) { free(m.buf); set_status(1, "Failed: %s", err); return -1; }
    int r = ia_pick_file(m.buf, m.len, id, url, sizeof url, &dur, NULL, 0, why, sizeof why);
    free(m.buf);
    if (r != 0) { plog("archive: %s: %s", id, why); set_status(1, why, NULL); return -1; }
    ia_cache_put(IA_FILE, id, url, dur);
    plog("archive: %s: %s (%d min)", id, url, dur / 60);
    snprintf(c->url, sizeof c->url, "%s", url);
    return 0;
}

static int load_list(const Source *s, ChannelList *out, char *err, size_t errsz, char *note, size_t notesz)
{
    Mem m = {0};
    int rc = -1;
    if (cache_usable(s) && cache_load(s, out, &job.ch0, &job.ch1, 0) == 0) { job.from_cache = 1; return 0; }   /* 1.1 */
    switch (s->type) {
    case SRC_XTREAM:
        return load_xtream(s, out, err, errsz, note, notesz);
    case SRC_MYLIST:                                         /* 1.1 */
        return load_mylist_channels(out, err, errsz);
    case SRC_ARCHIVE:                                        /* 1.5 */
        return load_archive(s, out, err, errsz, note, notesz);
    case SRC_JELLYFIN:                                       /* 1.2.13: its rows work as a web page's */
    case SRC_DLNA:                                           /* 1.2.14: the same */
    case SRC_WEB:
        return load_web(s, out, err, errsz, note, notesz);
    case SRC_M3U_URL:
        set_stage("Loading channel list...");
        rc = http_get(s->url, s->user, s->pass, &m, err, errsz);
        break;
    case SRC_M3U_FILE:
        set_stage("Loading channel list...");
        rc = read_file(s->url, &m);
        if (rc) snprintf(err, errsz, "Cannot open file");
        break;
    default: break;
    }
    if (rc != 0) { free(m.buf); return -1; }
    log_heap("list downloaded", m.len);
    if (m3u_is_hls(m.buf)) {            /* the "list" is really one HLS stream */
        Channel c;
        memset(&c, 0, sizeof c);
        snprintf(c.name, sizeof c.name, "%s", s->name);
        snprintf(c.url, sizeof c.url, "%s", s->url);
        out->items = malloc(sizeof c);
        if (out->items) { out->items[0] = c; out->count = out->cap = 1; }
    } else {
        iptv_headers_dropped = 0;
        m3u_parse(m.buf, m.len, out);
        if (out->count > 0 && s->type == SRC_M3U_URL && !s->addr) {   /* (1.2.14: not of an address opened once) */      /* 1.1: the saved copy for the next time */
            CachePart part = { "m3u", m.buf, m.len };
            cache_save(s, &part, 1);
        }
        if (iptv_headers_dropped) plog("list: %d links too long for their User-Agent/Referer (they play without them)", iptv_headers_dropped);
        log_heap("channels parsed", (size_t)out->count * sizeof(Channel));   /* (0.7.0: with the download still in memory: the most) */
        if (out->count >= IPTV_MAX_CHANNELS) plog("list: the list has more channels than %d: the rest is left out", IPTV_MAX_CHANNELS);
    }
    free(m.buf);
    if (out->count == 0) { snprintf(err, errsz, "No channels found in %s", s->name); return -1; }
    return 0;
}

/* 1.4.1: every film / every series of an account, made small (xtream_compact), kept for this run of the app: a
 * second search does not download the whole list again (13 MB, 6 s in the 1.4.0 log). An hour old, or after
 * Select > Reload playlists, it is downloaded again. */
#define SEARCH_COPY_MS (60u * 60u * 1000u)
static struct { uint32_t key; char *json; size_t len; unsigned at; int n; } search_copy[2];   /* [0] films, [1] series */
static uint32_t search_key(const Source *s)
{
    char k[IPTV_URL_MAX + 160];
    snprintf(k, sizeof k, "%s|%s|%s", s->url, s->user, s->pass);
    uint32_t h = 2166136261u;
    for (const char *p = k; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return h;
}
static void search_copy_clear(void)
{
    for (int i = 0; i < 2; i++) { free(search_copy[i].json); memset(&search_copy[i], 0, sizeof search_copy[i]); }
}

/* Xtream films and series: categories, the items of one category, the episodes of one series. */
static int load_vod(LoadJob *j)
{
    char url[IPTV_URL_MAX + 200], action[96];
    Mem m = {0};
    const Source *s = &j->src;
    int films = j->what == LOAD_FILM_CATS || j->what == LOAD_FILMS;
    for (char *q = j->arg; *q; q++) if (!isalnum((unsigned char)*q) && *q != '_' && *q != '-') *q = 0;   /* an id, nothing else */
    switch (j->what) {
    case LOAD_FILM_CATS:
    case LOAD_SERIES_CATS:
        if (check_account(s, j->err, sizeof j->err, j->note, sizeof j->note) != 0) return -1;
        set_stage("Loading categories...");
        snprintf(action, sizeof action, "%s", films ? "get_vod_categories" : "get_series_categories");
        break;
    case LOAD_FILMS:
        set_stage("Loading films...");
        snprintf(action, sizeof action, "get_vod_streams&category_id=%s", j->arg);
        break;
    case LOAD_SERIES:
        set_stage("Loading series...");
        snprintf(action, sizeof action, "get_series&category_id=%s", j->arg);
        break;
    case LOAD_SEARCH:                                        /* 0.8.0: every film / series, only the matching ones kept */
        set_stage(j->series ? "Searching every series..." : "Searching every film...");
        snprintf(action, sizeof action, "%s", j->series ? "get_series" : "get_vod_streams");
        break;
    default:
        set_stage("Loading episodes...");
        snprintf(action, sizeof action, "get_series_info&series_id=%s", j->arg);
        break;
    }
    if (net_cancel) { snprintf(j->err, sizeof j->err, "Cancelled"); return -1; }
    if (j->what == LOAD_SEARCH) {                            /* 1.4.1: the copy kept from the last search */
        typeof(search_copy[0]) *sc = &search_copy[j->series ? 1 : 0];
        if (sc->json && sc->key == search_key(s) && now_ms() - sc->at < SEARCH_COPY_MS) {
            int n = xtream_parse_vod_match(sc->json, sc->len, s, vcats, nvcats, &j->list, j->series, j->folded, 500);
            if (settings.hide_adult) n -= iptv_remove_adult(&j->list);
            plog("list: search in the copy of %u min ago (%d %s, %u KB): %d found", (now_ms() - sc->at) / 60000u, sc->n,
                 j->series ? "series" : "films", (unsigned)(sc->len >> 10), n);
            if (n <= 0) { snprintf(j->err, sizeof j->err, "Nothing found"); return -1; }
            return 0;
        }
    }
    int cats = j->what == LOAD_FILM_CATS || j->what == LOAD_SERIES_CATS;
    if (cats && cats_copy[films ? 0 : 1].buf && cats_copy[films ? 0 : 1].key == src_key(s) &&
        now_ms() - cats_copy[films ? 0 : 1].at < 30u * 60u * 1000u) {   /* 1.5.1: the categories of a moment ago */
        m.len = cats_copy[films ? 0 : 1].len;
        m.buf = malloc(m.len + 1);
        if (m.buf) { memcpy(m.buf, cats_copy[films ? 0 : 1].buf, m.len); m.buf[m.len] = 0; m.cap = m.len + 1; }
        plog("list: %s from the copy of %u min ago", action, (now_ms() - cats_copy[films ? 0 : 1].at) / 60000u);
    }
    if (!m.buf) {
        if (xtream_api_url(s, action, url, sizeof url) != 0) { snprintf(j->err, sizeof j->err, "URL too long"); return -1; }
        if (http_get(url, NULL, NULL, &m, j->err, sizeof j->err) != 0) { free(m.buf); return -1; }
        if (cats && m.len && m.len < 1024 * 1024) {          /* 1.5.1: kept for the next time */
            free(cats_copy[films ? 0 : 1].buf);
            cats_copy[films ? 0 : 1].buf = malloc(m.len);
            if (cats_copy[films ? 0 : 1].buf) {
                memcpy(cats_copy[films ? 0 : 1].buf, m.buf, m.len);
                cats_copy[films ? 0 : 1].len = m.len;
                cats_copy[films ? 0 : 1].key = src_key(s);
                cats_copy[films ? 0 : 1].at = now_ms();
            }
        }
    }
    if (j->what == LOAD_SEARCH) {                            /* 1.4.1: kept small for the next search */
        typeof(search_copy[0]) *sc = &search_copy[j->series ? 1 : 0];
        free(sc->json);
        memset(sc, 0, sizeof *sc);
        char *small = NULL;
        size_t sn = xtream_compact(m.buf, m.len, j->series, &small);
        if (sn) {
            free(m.buf);                                     /* (the small one is searched: the same results) */
            m.buf = small; m.len = sn; m.cap = sn + 1;
            sc->json = small; sc->len = sn; sc->key = search_key(s); sc->at = now_ms();
            for (const char *q = small; (q = strstr(q, j->series ? "\"series_id\"" : "\"stream_id\"")); q++) sc->n++;
            log_heap("vod list made small", sn);
        }
    }
    int n = 0;
    if (j->what == LOAD_FILM_CATS || j->what == LOAD_SERIES_CATS) {
        j->cats = malloc(sizeof(XtCategory) * XT_MAX_CATS);
        if (j->cats) n = j->ncats = xtream_parse_categories(m.buf, m.len, j->cats, XT_MAX_CATS);
        if (!n) snprintf(j->err, sizeof j->err, "%s", films ? "No films on this account" : "No series on this account");
    } else if (j->what == LOAD_SEARCH) {
        n = xtream_parse_vod_match(m.buf, m.len, s, vcats, nvcats, &j->list, j->series, j->folded, 500);
        if (settings.hide_adult) n -= iptv_remove_adult(&j->list);
        if (n <= 0) { n = 0; snprintf(j->err, sizeof j->err, "Nothing found"); }
    } else if (j->what == LOAD_EPISODES) {
        n = xtream_parse_episodes(m.buf, m.len, s, &j->list);
        /* 1.2.4q: an empty answer ("[]", "{}", nothing: two favourite series on the device): the server has none of it */
        if (!n) snprintf(j->err, sizeof j->err, "%s", m.len < 64 ? "The server has no episodes of this series (it may have been removed)" : "No episodes found");
        j->vi_ok = xtream_parse_vodinfo(m.buf, m.len, &j->vi) == 0;   /* 0.8.0 */
    } else {
        n = films ? xtream_parse_vod(m.buf, m.len, s, vcats, nvcats, &j->list)
                  : xtream_parse_series(m.buf, m.len, s, vcats, nvcats, &j->list);
        if (!n) snprintf(j->err, sizeof j->err, "This category is empty");
    }
    MemStat ms = mem_stat();                                 /* 1.5.1: one line (was: downloaded / parsed / items) */
    plog("list: %s: %d items, %u KB (app memory %u KB, peak %u KB)", action, n, (unsigned)(m.len >> 10), ms.used_kb, ms.peak_kb);
    if (!(j->what == LOAD_SEARCH && m.buf == search_copy[j->series ? 1 : 0].json)) free(m.buf);
    return n ? 0 : -1;
}

/* runs the load job (on the main thread, between frames) */
static void load_run(void)
{
    if (job.what != LOAD_LIVE) job.rc = load_vod(&job);
    else job.rc = load_list(&job.src, &job.list, job.err, sizeof job.err, job.note, sizeof job.note);
    if (net_cancel && job.rc != 0) snprintf(job.err, sizeof job.err, "Cancelled");
    __sync_synchronize();
    job_done = 1;
}

static void leave_episodes(void);
static void adr_loaded(int rc, const char *e);

/* Starts loading (the channels of s, or films / series of it); the main loop shows the progress (load_poll). */
/* 0.4.0: no Wi-Fi connection: say so at once (it used to wait for a time-out and give a vague error).
 * Files on the memory card need none. Returns 1 when offline (and logs it once per change). */
static int net_offline(const char *url)
{
    static int last = -1;
    if (url && iptv_is_local_path(url)) return 0;            /* (1.3: any memory card) */
    int st = -1;
    int r = sceNetCtlInetGetState(&st);
    int off = r >= 0 && st != SCE_NETCTL_STATE_CONNECTED;     /* (cannot be read: try anyway) */
    if (off != last) { plog("net: %s (state %d, 0x%08X)", off ? "no connection" : "connected", st, (unsigned)r); last = off; }
    return off;
}
#define NO_NET_MSG "No internet connection. Connect to Wi-Fi in Settings > Network."

static void load_begin(const Source *s, int what, const char *arg, int group)
{
    if (s->type != SRC_M3U_FILE && s->type != SRC_MYLIST && !(what == LOAD_LIVE && cache_exists(s)) && net_offline(s->url)) {
        set_status(1, NO_NET_MSG, NULL);
        return;
    }
    list_gen++;                                              /* 1.1: a background check of the old list is dropped */
    refresh_cancel();
    if (s->type != SRC_M3U_FILE && s->type != SRC_MYLIST && !(what == LOAD_LIVE && cache_exists(s)))
        dl_hold_for(s->url, DL_HOLD_LIST);                   /* 1.3.2: a download from this server waits for the list */
    if (what != LOAD_EPISODES) {
        if (!web_from_list) web_clear();                     /* 1.2.8 */
        guide_reset();                                       /* 0.8.0 (the guide belongs to the old list) */
        poster_drop();
        /* the old list is not shown while loading: free it first, so the new one has the memory */
        leave_episodes();
        channel_list_free(&chans);
        channel_list_init(&chans);
        nvis = 0;
        fav_rank_n = nfav_ch = 0;                            /* (they belonged to the old list) */
        if (what == LOAD_FILMS || what == LOAD_SERIES || what == LOAD_SEARCH) loaded_group = -1;
    }
    memset(&job, 0, sizeof job);
    job.src = *s;
    job.what = what;
    job.group = group;
    if (arg) snprintf(job.arg, sizeof job.arg, "%s", arg);
    channel_list_init(&job.list);
    net_cancel = 0;
    job_done = 0;
    job_stage = "Loading channel list...";
    job_pending = 1;
    job_active = 1;
}

static void load_start(const Source *s) { load_begin(s, LOAD_LIVE, NULL, 0); }

/* Called every frame while loading. O cancels. Returns 1 when the list arrived (state -> channels). */
static int load_poll(unsigned p)
{
    static const UiHint H[] = { { UI_BTN_CIRCLE, "Cancel" } };
    if ((p & SCE_CTRL_CIRCLE) && !net_cancel) {
        net_cancel = 1;
        int req = net_req;
        if (req >= 0) sceHttpAbortRequest(req);
        plog("list: cancelled");
    }
    scr_loading(T((const char *)job_stage), net_cancel ? T("Cancelling...") : job.src.name, now_ms());
    ui_footer(H, 1, NULL, 0);
    if (!job_done) return 0;
    job_active = 0;
    adr_loaded(job.rc, job.err);                             /* 1.2.14 */
    dl_hold_end(DL_HOLD_LIST);                               /* 1.3.2: the downloads it stopped go on */
    if (job.rc != 0) {
        channel_list_free(&job.list);
        free(job.cats);
        if (job.what == LOAD_FILMS || job.what == LOAD_SERIES || job.what == LOAD_SEARCH) rebuild_visible();
        if (job.what == LOAD_SEARCH && !strcmp(job.err, "Nothing found")) { set_status(0, "Nothing found", NULL); focus = 0; frames_after_fail = 0; return 0; }
        if (job.what == LOAD_LIVE && ia_keep_on) {           /* 1.5.1: an archive search / next page failed: the list as it was */
            channel_list_free(&chans);
            chans = ia_keep;
            channel_list_init(&ia_keep);
            ia_keep_on = 0;
            if (ia_append) ia_page--;
            ia_append = 0;
            build_groups();
            if (web_on()) { cur_group = g_all; rebuild_visible(); sel = web_sel < nvis ? web_sel : 0; focus = 1; }   /* 1.2.8: on the same row */
            ia_sel_after = -1;
            frames_after_fail = 0;
            if (!strcmp(job.err, "Nothing found")) { set_status(0, "Nothing found", NULL); return 1; }
            set_status(1, "Failed: %s", job.err);
            return 1;
        }
        set_status(1, "Failed: %s", job.err);
        frames_after_fail = 0;
        return 0;
    }
    status[0] = 0;
    switch (job.what) {
    case LOAD_LIVE:
        channel_list_free(&chans);
        chans = job.list;
        section = SEC_LIVE;
        build_groups();
        if (ia_keep_on) {                                    /* 1.5.1: an archive search / the next page: in the list, on */
            if (web_on() && web_req.what != WEB_MORE) web_push(&ia_keep);   /*  the first new film (1.2.8: a web page's: kept for O) */
            else channel_list_free(&ia_keep);
            channel_list_init(&ia_keep);
            ia_keep_on = 0;
            cur_group = g_all;
            rebuild_visible();
            sel = ia_sel_after >= 0 && ia_sel_after < nvis ? ia_sel_after : 0;
            focus = 1;
            web_single = web_on() && web_found_one && nvis == 1;
            if (web_single) { ia_pending_vi = 0; ia_pending_act = 3; }   /* 1.2.8: the one video of the chosen page plays */
        }
        ia_sel_after = -1;
        ia_append = 0;
        guide_setup();                                       /* 0.8.0 */
        if (job.from_cache) refresh_start(&job.src, job.ch0, job.ch1);   /* 1.1 */
        break;
    case LOAD_FILM_CATS:
    case LOAD_SERIES_CATS:
        free(vcats);
        vcats = job.cats;
        nvcats = job.ncats;
        section = job.what == LOAD_FILM_CATS ? SEC_FILMS : SEC_SERIES;
        channel_list_free(&chans);
        chans = job.list;
        build_vod_groups();
        break;
    case LOAD_FILMS:
    case LOAD_SERIES:
        channel_list_free(&chans);
        chans = job.list;
        if (settings.hide_adult) iptv_remove_adult(&chans);
        loaded_group = cur_group = job.group;
        if (job.group >= 0 && job.group < ngroups) gcount[job.group] = chans.count;
        fav_update_ranks();                                  /* 0.6.0: the stars of favourite films / series */
        rebuild_visible();
        focus = 1;
        break;
    case LOAD_SEARCH:                                        /* 0.8.0: the results, like a category */
        channel_list_free(&chans);
        chans = job.list;
        loaded_group = -4;
        snprintf(search_q, sizeof search_q, "%s", job.query);
        snprintf(search_fold, sizeof search_fold, "%s", job.folded);
        fav_update_ranks();
        rebuild_visible();
        focus = 1;
        plog("search: \"%s\": %d %s", job.query, chans.count, job.series ? "series" : "films");
        break;
    default:                                                /* episodes: the series list waits behind them */
        series_saved = chans;
        series_sel_saved = sel;
        chans = job.list;
        in_episodes = 1;
        series_info = job.vi;                                /* 0.8.0: its details, its seasons */
        series_info_ok = job.vi_ok;
        seasons_build();
        rebuild_visible();
        focus = 1;
        select_watched_episode();                            /* 0.7.0 */
        break;
    }
    if (job.note[0]) set_status(0, "%s", job.note);
    return 1;
}

/* ---- 1.1: the background check of a list opened from its saved copy ("listref" thread) ---- */
typedef struct {
    volatile int state;                 /* 0 free, 1 asked (the thread works), 2 answered */
    volatile int cancel;
    int gen, src;                       /* the list it is for (list_gen, cur_src) */
    Source s;
    uint32_t h0, h1;                    /* the saved copy's parts */
    int ok, changed, have_off, srv_known;
    int kb, ms;                         /* downloaded, how long it took (the log) */
    long srv_off;
    char err[128];
} RefJob;
static RefJob rjob;
static SceUID ref_tid = -1;
static volatile int ref_quit;

static int ref_stop_cb(void *ctx) { (void)ctx; return rjob.cancel || ref_quit; }

static int ref_get(const char *url, const char *user, const char *pass, Mem *m)
{
    CioRequest rq = { url, user, pass, 10, 20, mem_data, ref_stop_cb, m };
    int st = 0;
    char e[96];
    uint64_t wire = 0;
    rq.gzip = !no_gzip;                                      /* 1.2.5 */
    rq.wire = &wire;
    int r = cio_get(&rq, &st, e, sizeof e);
    if (r == CIO_ERR_GZIP && !rjob.cancel && !ref_quit) {
        no_gzip = 1;
        free(m->buf);
        memset(m, 0, sizeof *m);
        rq.gzip = 0;
        r = cio_get(&rq, &st, e, sizeof e);
    }
    if (wire && r == 0) plog("list: gzip: %u KB came for %u KB", (unsigned)(wire / 1024), (unsigned)(m->len / 1024));
    if (rjob.cancel || ref_quit) { snprintf(rjob.err, sizeof rjob.err, "Cancelled"); return -1; }
    if (st >= 400) { snprintf(rjob.err, sizeof rjob.err, "Server answered HTTP %d", st); return -1; }
    if (m->overflow) { snprintf(rjob.err, sizeof rjob.err, "List is too large (over 24 MB)"); return -1; }
    if (r < 0) { snprintf(rjob.err, sizeof rjob.err, "Connection failed (%s)", e); return -1; }
    if (!m->buf) { snprintf(rjob.err, sizeof rjob.err, "Empty answer"); return -1; }
    return 0;
}

/* (the thread only downloads and compares; a changed answer is written to the saved copy, and the main thread
 *  opens that copy at a safe moment: no second parsed list in memory while a channel may be playing) */
static const char *skip_ws(const char *p, size_t n, size_t *left)
{
    size_t i = 0;
    while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n' || (unsigned char)p[i] == 0xEF ||
                     (unsigned char)p[i] == 0xBB || (unsigned char)p[i] == 0xBF)) i++;
    *left = n - i;
    return p + i;
}

static void ref_run(void)
{
    const Source *s = &rjob.s;
    char url[IPTV_URL_MAX + 160], path[128];
    Mem ma = {0}, mc = {0}, ms = {0};
    size_t left;
    int64_t t0 = (int64_t)sceKernelGetProcessTimeWide();
    rjob.ok = rjob.changed = rjob.have_off = 0;
    rjob.err[0] = 0;
    rjob.kb = 0;
    cache_path(s, path, sizeof path);
    if (s->type == SRC_XTREAM) {
        if (xtream_api_url(s, NULL, url, sizeof url) != 0 || ref_get(url, NULL, NULL, &ma) != 0) goto done;
        XtAccount a;
        if (xtream_parse_account(ma.buf, ma.len, &a) == 0) {
            if (!a.auth) { snprintf(rjob.err, sizeof rjob.err, "Wrong username or password"); goto done; }
            if (a.status[0] && strcasecmp(a.status, "Active")) { snprintf(rjob.err, sizeof rjob.err, "Account %s", a.status); goto done; }
            rjob.srv_off = a.srv_off;
            rjob.srv_known = a.srv_known;
            rjob.have_off = 1;
        }
        free(ma.buf);
        ma.buf = NULL;
        if (xtream_api_url(s, "get_live_categories", url, sizeof url) != 0) goto done;
        if (ref_get(url, NULL, NULL, &mc) != 0) {
            if (strcmp(rjob.err, "Empty answer")) goto done;  /* (no categories: as when the list was loaded) */
            rjob.err[0] = 0;
        }
        if (xtream_api_url(s, "get_live_streams", url, sizeof url) != 0 || ref_get(url, NULL, NULL, &ms) != 0) goto done;
        const char *mcb = mc.buf ? mc.buf : "";
        if (listcache_hash(mcb, mc.len) == rjob.h0 && listcache_hash(ms.buf, ms.len) == rjob.h1) { rjob.ok = 1; goto done; }
        const char *p = skip_ws(ms.buf, ms.len, &left);
        size_t e = ms.len;                                   /* 1.2.4y: and it ends as a list does (a cut or broken */
        while (e && (ms.buf[e - 1] == ' ' || ms.buf[e - 1] == '\r' || ms.buf[e - 1] == '\n' || ms.buf[e - 1] == '\t' || !ms.buf[e - 1])) e--;
        if (!left || *p != '[' || !e || ms.buf[e - 1] != ']') {   /* answer is not saved over the good copy) */
            snprintf(rjob.err, sizeof rjob.err, "The server's answer is not a channel list");
            goto done;
        }
        if (mc.buf) {
            size_t ce = mc.len;
            while (ce && (mc.buf[ce - 1] == ' ' || mc.buf[ce - 1] == '\r' || mc.buf[ce - 1] == '\n' || mc.buf[ce - 1] == '\t' || !mc.buf[ce - 1])) ce--;
            if (!ce || (mc.buf[ce - 1] != ']' && mc.buf[ce - 1] != '}')) { snprintf(rjob.err, sizeof rjob.err, "The server's answer is not a channel list"); goto done; }
        }
        int cnt = iptv_list_check(ms.buf, ms.len, 1);       /* 1.2.4z: read through before it is saved */
        if (cnt <= 0) {
            plog("list: the refreshed answer is %s: the saved copy is kept", cnt < 0 ? "not whole" : "empty");
            snprintf(rjob.err, sizeof rjob.err, "The server's answer is not a channel list");
            goto done;
        }
        CachePart parts[2] = { { "cats", mcb, mc.len }, { "live", ms.buf, ms.len } };
        long off = rjob.have_off ? rjob.srv_off : 0;
        int known = rjob.have_off ? rjob.srv_known : 0;
        if (listcache_write(path, now_unix(), off, known, parts, 2) != 0) { snprintf(rjob.err, sizeof rjob.err, "Could not write the saved copy"); goto done; }
    } else {
        if (ref_get(s->url, s->user, s->pass, &mc) != 0) goto done;
        if (listcache_hash(mc.buf, mc.len) == rjob.h0) { rjob.ok = 1; goto done; }
        if (m3u_is_hls(mc.buf) || (!strstr(mc.buf, "#EXTM3U") && !strstr(mc.buf, "#EXTINF"))) {
            snprintf(rjob.err, sizeof rjob.err, "The server's answer is not a channel list");
            goto done;
        }
        if (iptv_list_check(mc.buf, mc.len, 0) <= 0) {     /* 1.2.4z: links in it, before it is saved */
            plog("list: the refreshed answer has no links: the saved copy is kept");
            snprintf(rjob.err, sizeof rjob.err, "The server's answer is not a channel list");
            goto done;
        }
        CachePart part = { "m3u", mc.buf, mc.len };
        if (listcache_write(path, now_unix(), 0, 0, &part, 1) != 0) { snprintf(rjob.err, sizeof rjob.err, "Could not write the saved copy"); goto done; }
    }
    rjob.ok = rjob.changed = 1;
done:
    rjob.kb = (int)((ma.len + mc.len + ms.len + 512) / 1024);
    rjob.ms = (int)(((int64_t)sceKernelGetProcessTimeWide() - t0) / 1000);
    free(ma.buf);
    free(mc.buf);
    free(ms.buf);
}

static int ref_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    while (!ref_quit) {
        if (rjob.state == 1) {
            ref_run();
            __sync_synchronize();
            rjob.state = 2;
        }
        sceKernelDelayThread(50000);
    }
    return 0;
}

/* after a list opened from its saved copy: check it in the background */
static struct { int on; Source s; uint32_t h0, h1; } ref_next;   /* (asked while an old check was still ending) */

static void refresh_start(const Source *s, uint32_t h0, uint32_t h1)
{
    if (dl_busy_host(s->url)) {                              /* 1.3.2: not while a download from this server runs */
        plog("list: no background check now (a download from this server runs)");
        return;
    }
    if (rjob.state == 1) {                                   /* (an old list's still runs: it ends and saves its copy; this one after it) */
        ref_next.on = 1;
        ref_next.s = *s;
        ref_next.h0 = h0;
        ref_next.h1 = h1;
        return;
    }
    ref_next.on = 0;
    if (rjob.state == 2) rjob.state = 0;
    if (ref_tid < 0) {
        ref_tid = sceKernelCreateThread("listref", ref_thread, 0x10000118, 256 * 1024, 0, 0, NULL);
        if (ref_tid >= 0) sceKernelStartThread(ref_tid, 0, NULL);
        else { plog("list: no background thread (0x%08X)", (unsigned)ref_tid); return; }
    }
    rjob.s = *s;
    rjob.h0 = h0;
    rjob.h1 = h1;
    rjob.gen = list_gen;
    rjob.src = cur_src;
    rjob.cancel = 0;
    __sync_synchronize();
    rjob.state = 1;
}

static void refresh_cancel(void)
{
    ref_next.on = 0;                                         /* (1.1: one running is not stopped: it still updates its list's
                                                              *  saved copy; only its answer is not put on the screen) */
}

static void refresh_stop(void)
{
    if (ref_tid < 0) return;
    ref_quit = 1;
    rjob.cancel = 1;
    SceUInt to = 3000000;
    sceKernelWaitThreadEnd(ref_tid, NULL, &to);
    sceKernelDeleteThread(ref_tid);
    ref_tid = -1;
}
