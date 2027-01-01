/* VitaIPTV: part of main.c - "Open an address": an address without a playlist, the last ones, the bookmarks, the home network.
 * Not built on its own: main.c includes the parts in order (1.2.1), so what main.c and the parts
 * before this one declare is visible here. */

/* ---- 1.2.14 ---- */
#define ADDR_FILE_PATH DATA_DIR "/addresses.txt"
static AddrBook *adr_book;
static int adr_tab, adr_tscroll, adr_focus, adr_isel[2], adr_iscroll, adr_ask;
static char adr_url[IPTV_URL_MAX], adr_name[IPTV_NAME_MAX];      /* to open after this frame */
static char adr_named[IPTV_URL_MAX];                             /* the bookmark whose name is being typed */
enum { ADR_TYPE, ADR_RECENT, ADR_MARKS, ADR_NET, ADR_TABS };

static void adr_load(void)
{
    if (adr_book || !(adr_book = calloc(1, sizeof *adr_book))) return;
    Mem m = {0};
    if (read_saved(ADDR_FILE_PATH, &m) == 0) { addr_parse(m.buf, adr_book); free(m.buf); }
}
static int adr_save(void)
{
    char *t = adr_book ? addr_format(adr_book) : NULL;
    int ok = t && write_text_file(ADDR_FILE_PATH, t) == 0;
    if (!ok) set_status(1, "Could not write %s", ADDR_FILE_PATH);
    free(t);
    return ok;
}
static int adr_row(void) { for (int i = 0; i < nsources; i++) if (sources[i].addr) return i; return -1; }
static const char *adr_home_line(char *b, size_t cap) { snprintf(b, cap, "%s", T("A page, a video or a list by its address; bookmarks, home network")); return b; }
static int adr_mark_n(void) { return adr_tab == ADR_MARKS; }
static const AddrItem *adr_items(int *n)
{
    *n = 0;
    if (!adr_book || (adr_tab != ADR_RECENT && adr_tab != ADR_MARKS)) return NULL;
    *n = adr_mark_n() ? adr_book->nmark : adr_book->nrecent;
    return adr_mark_n() ? adr_book->mark : adr_book->recent;
}
static const AddrItem *adr_cur(void)
{
    int n;
    const AddrItem *v = adr_items(&n);
    int i = adr_isel[adr_mark_n()];
    return v && i < n ? &v[i] : NULL;
}

static void adr_tab_row(int i, ScrRow *r, void *ctx)
{
    static const char *const N[ADR_TABS] = { "Type an address", "Last opened", "Bookmarks", "Home network (DLNA)" };
    static char c[2][12];
    (void)ctx;
    r->name = T(N[i]);
    if ((i == ADR_RECENT || i == ADR_MARKS) && adr_book) {
        snprintf(c[i == ADR_MARKS], sizeof c[0], "%d", i == ADR_MARKS ? adr_book->nmark : adr_book->nrecent);
        r->right = c[i == ADR_MARKS];
    }
}
static void adr_item_row(int i, ScrRow *r, void *ctx)
{
    static char h[8][64];
    static int k;
    int n;
    const AddrItem *v = adr_items(&n);
    (void)ctx;
    if (!v || i >= n) return;
    char *b = h[k++ & 7];
    addr_name(v[i].url, b, 64);                              /* (never the user or the password) */
    b[strcspn(b, "/")] = 0;
    r->name = v[i].name;
    if (strcmp(b, v[i].name)) r->right = b;
    r->fav = !adr_mark_n() && addr_marked(adr_book, v[i].url) >= 0;
}
static void draw_address(void)
{
    static const UiHint HL[] = { { UI_BTN_CROSS, "Open" }, { UI_BTN_CIRCLE, "Back" }, { UI_BTN_SEP, "" }, { UI_BTN_SELECT, "Menu" } };
    static const UiHint HR[] = { { UI_BTN_CROSS, "Open" }, { UI_BTN_TRIANGLE, "Bookmark" }, { UI_BTN_SQUARE, "Remove" }, { UI_BTN_CIRCLE, "Back" }, { UI_BTN_SEP, "" }, { UI_BTN_SELECT, "Menu" } };
    static const UiHint HM[] = { { UI_BTN_CROSS, "Open" }, { UI_BTN_TRIANGLE, "Rename" }, { UI_BTN_SQUARE, "Remove" }, { UI_BTN_CIRCLE, "Back" }, { UI_BTN_SEP, "" }, { UI_BTN_SELECT, "Menu" } };
    ScrDual d;
    int n;
    memset(&d, 0, sizeof d);
    adr_items(&n);
    d.title = T("Open an address");
    d.subtitle = "";
    d.lcount = ADR_TABS; d.lsel = adr_tab; d.lscroll = &adr_tscroll; d.lrow = adr_tab_row;
    d.rcount = n; d.rsel = adr_isel[adr_mark_n()]; d.rscroll = &adr_iscroll; d.rrow = adr_item_row;
    d.focus = adr_focus;
    d.lmark = 1;
    d.rempty = adr_tab == ADR_TYPE ? T("X: type an address") : adr_tab == ADR_RECENT ? T("The addresses you open are listed here") :
               adr_tab == ADR_MARKS ? T("No bookmarks yet") : T("X: look for media servers");
    if (!adr_focus) { d.hints = HL; d.nhints = NH(HL); }
    else if (adr_mark_n()) { d.hints = HM; d.nhints = NH(HM); }
    else { d.hints = HR; d.nhints = NH(HR); }
    d.status = foot_line(&d.status_err);
    if (!d.status[0])
        d.status = adr_tab == ADR_TYPE ? T("A web page, a video, a channel or a playlist: the app finds out which. Only what you may watch.") :
                   adr_tab == ADR_RECENT ? T("Triangle keeps one as a bookmark, Square removes it") :
                   adr_tab == ADR_MARKS ? T("In a web page's list: Select > Bookmark adds one") :
                   T("A modem with a USB disk, a NAS or a TV box that shares its videos (DLNA / UPnP)");
    scr_dual(&d);
    if (adr_ask && adr_cur()) scr_confirm(T("Remove this bookmark?"), adr_cur()->name);
}

static void adr_open_screen(int tab)
{
    adr_load();
    adr_open = 1;
    adr_ask = 0;
    status[0] = 0;
    if (tab >= 0) { adr_tab = tab; adr_focus = 0; adr_iscroll = 0; }
}
static void adr_type(void) { ime_open("Address of a page, a video or a playlist", "https://", 0, IME_ADDR, NULL, 0); }
static void adr_go(const char *url, const char *name)        /* opened after this frame (it draws its own) */
{
    if (!addr_full(url, adr_url, sizeof adr_url)) { adr_url[0] = 0; set_status(1, "This is not an address (e.g. https://example.com/video)", NULL); return; }
    snprintf(adr_name, sizeof adr_name, "%s", name ? name : "");
}
static void adr_bookmark(const char *name, const char *url)
{
    adr_load();
    int r = adr_book ? addr_mark(adr_book, name, url) : -1;
    if (r > 0 && !adr_save()) return;
    set_status(r < 0, r > 0 ? "Bookmarked: home screen > Open an address" : r == 0 ? "It is a bookmark already" : "No room for more bookmarks", NULL);
}
static void adr_renamed(const char *b)                       /* (from the keyboard) */
{
    int i = adr_book ? addr_marked(adr_book, adr_named) : -1;
    if (i < 0 || !b[0]) return;
    addr_mark(adr_book, b, adr_named);
    adr_save();
}
static void adr_input(unsigned p)
{
    int n, m = adr_mark_n();
    adr_items(&n);
    if (adr_ask) {
        if (p & SCE_CTRL_CROSS) { addr_remove(adr_book, 1, adr_isel[1]); adr_save(); }
        if (p & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE)) adr_ask = 0;
        adr_items(&n);
        if (adr_isel[m] >= n) adr_isel[m] = n ? n - 1 : 0;
        if (!n) adr_focus = 0;
        return;
    }
    if (p & (SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_CROSS | SCE_CTRL_TRIANGLE | SCE_CTRL_SQUARE)) status[0] = 0;
    if (!adr_focus) {
        if (p & SCE_CTRL_DOWN) adr_tab = (adr_tab + 1) % ADR_TABS;
        if (p & SCE_CTRL_UP) adr_tab = (adr_tab + ADR_TABS - 1) % ADR_TABS;
        if (p & (SCE_CTRL_DOWN | SCE_CTRL_UP)) { adr_iscroll = 0; return; }
        if (p & SCE_CTRL_CIRCLE) { adr_open = 0; return; }
        if (n && (p & (SCE_CTRL_CROSS | SCE_CTRL_RIGHT))) adr_focus = 1;
        else if ((p & SCE_CTRL_CROSS) && adr_tab == ADR_TYPE) adr_type();
        else if ((p & SCE_CTRL_CROSS) && adr_tab == ADR_NET) snprintf(adr_url, sizeof adr_url, "dlna");
        return;
    }
    if (!n || (p & (SCE_CTRL_CIRCLE | SCE_CTRL_LEFT))) { adr_focus = 0; return; }
    int *s = &adr_isel[m];
    if (p & SCE_CTRL_DOWN) *s = (*s + 1) % n;
    if (p & SCE_CTRL_UP) *s = (*s + n - 1) % n;
    if (p & SCE_CTRL_RTRIGGER) *s = *s + SCR_ROWS < n ? *s + SCR_ROWS : n - 1;
    if (p & SCE_CTRL_LTRIGGER) *s = *s > SCR_ROWS ? *s - SCR_ROWS : 0;
    const AddrItem *it = adr_cur();
    if (!it) return;
    if (p & SCE_CTRL_CROSS) adr_go(it->url, it->name);
    else if (p & SCE_CTRL_TRIANGLE) {
        if (!m) adr_bookmark(it->name, it->url);
        else { snprintf(adr_named, sizeof adr_named, "%s", it->url); ime_open("Name of the bookmark", it->name, 0, IME_MARK, NULL, 0); }
    } else if (p & SCE_CTRL_SQUARE) {
        if (m) { adr_ask = 1; return; }
        addr_remove(adr_book, 0, *s);
        adr_save();
        if (*s >= adr_book->nrecent) *s = adr_book->nrecent ? adr_book->nrecent - 1 : 0;
        if (!adr_book->nrecent) adr_focus = 0;
    }
}

/* the first bytes the server sends for url (at most cap). Returns them, 0 = an answer without any, -1 = none; *st its status */
typedef struct { unsigned char *b; size_t n, cap; } AdrHead;
static int adr_head_data(void *c, const uint8_t *d, size_t n)
{
    AdrHead *h = c;
    size_t k = h->cap - h->n < n ? h->cap - h->n : n;
    memcpy(h->b + h->n, d, k);
    h->n += k;
    return h->n == h->cap;
}
static int adr_ask_server(const char *url, unsigned char *b, size_t cap, int *st, char *final, size_t fcap, char *err, size_t errsz)
{
    AdrHead h = { b, 0, cap };
    CioRequest rq = { url, NULL, NULL, 8, 8, adr_head_data, net_stop_cb, &h };
    rq.final_url = final;
    rq.final_cap = fcap;
    *st = 0;
    final[0] = 0;
    int r = cio_get(&rq, st, err, errsz);
    return h.n ? (int)h.n : r < 0 && !*st ? -1 : 0;
}
/* an https:// server that does not answer as one, but does over plain http:// (many IPTV servers, home servers): 1, and
 * http:// is written into url. Only the server's front page is asked for: nothing of the address goes out */
static int adr_only_http(char *url, size_t cap)
{
    char home[IPTV_URL_MAX], at[IPTV_URL_MAX], e[160];
    unsigned char b[64];
    int st;
    if (strncasecmp(url, "https://", 8) || !cio_available()) return 0;
    web_home(url, home, sizeof home);
    if (strchr(home, '@')) return 0;
    if (adr_ask_server(home, b, sizeof b, &st, at, sizeof at, e, sizeof e) >= 0 || st || net_cancel) return 0;
    memmove(home + 4, home + 5, strlen(home + 5) + 1);       /* https:// -> http:// */
    if (adr_ask_server(home, b, sizeof b, &st, at, sizeof at, e, sizeof e) < 0 || !st || !strncasecmp(at, "https:", 6)) return 0;
    memmove(url + 4, url + 5, strlen(url + 5) + 1);
    (void)cap;
    plog("address: the server has no https: http is used");
    return 1;
}

/* a playlist just saved with https://: does its server have it? (after the frame) */
static void src_check_now(void)
{
    char u[IPTV_URL_MAX], ok[FAV_SRC_MAX], nk[FAV_SRC_MAX];
    snprintf(u, sizeof u, "%s", src_check);
    src_check[0] = 0;
    if (net_offline(NULL)) return;
    draw_busy("Checking the address...", "");
    net_cancel = 0;
    int plain = adr_only_http(u, sizeof u);
    net_cancel = 0;
    if (!plain) return;
    for (int i = 0; i < nsources; i++) {
        if (sources[i].auto_added || strncasecmp(sources[i].url, "https:", 6) || strcmp(sources[i].url + 5, u + 4)) continue;
        fav_source_key(&sources[i], ok, sizeof ok);
        snprintf(sources[i].url, sizeof sources[i].url, "%s", u);
        fav_source_key(&sources[i], nk, sizeof nk);
        if (fav_rename_source(&favs, ok, nk)) save_favorites();
        if (save_sources(i) == 0) set_status(0, "Saved. This server has no https: http:// is used", NULL);
        return;
    }
}

/* a home screen row's playlist opened (X): 1 = the menu "live TV, films, series" is to be shown */
static int src_open(int si)
{
    const Source *s = &sources[si];
    cur_src = si;
    search_q[0] = search_fold[0] = 0;
    if (s->type == SRC_XTREAM) return 1;
    if (s->type != SRC_STREAM) { load_start(s); return 0; }
    section = SEC_LIVE;
    in_episodes = 0;
    channel_list_free(&chans);
    channel_list_init(&chans);
    chans.items = malloc(sizeof(Channel));
    if (!chans.items) return 0;
    memset(chans.items, 0, sizeof(Channel));
    snprintf(chans.items[0].name, IPTV_NAME_MAX, "%s", s->name);
    if (url_join_headers(s->url, s->user, s->pass, chans.items[0].url, IPTV_URL_MAX) < 0)   /* Referer / User-Agent */
        plog("list: the link is too long for its User-Agent/Referer (it plays without them)");
    if (iptv_is_film_url(s->url) || (s->addr && adr_film)) chans.items[0].kind = CH_FILM;
    chans.count = chans.cap = 1;
    fav_rank_n = nfav_ch = 0;
    free(vis);
    vis = malloc(sizeof(int));
    if (!vis) { nvis = 0; return 0; }
    vis[0] = 0;
    nvis = 1;
    return_state = ST_SOURCES;
    state = ST_PLAYING;
    if (chans.items[0].kind == CH_FILM) {                    /* a film link: go on where it was left */
        int k = resume_find(resume, nresume, s->url);
        film_start_ms = k >= 0 && resume_worth(resume[k].pos_ms, resume[k].dur_ms) ? resume_back(resume[k].pos_ms) : 0;
    }
    play_channel(0);
    return 0;
}

/* the address asked for: what it is, then opened as a playlist of that kind. 1 = as src_open */
static int adr_open_now(void)
{
    static const SourceType KIND[] = { SRC_WEB, SRC_STREAM, SRC_M3U_URL, SRC_WEB, SRC_XTREAM, SRC_ARCHIVE, SRC_M3U_FILE };
    char u[IPTV_URL_MAX], h[IPTV_URL_MAX], at[IPTV_URL_MAX], err[160] = "";
    int i = adr_row(), net = !strcmp(adr_url, "dlna"), film = 0, http = 0;
    snprintf(u, sizeof u, "%s", adr_url);
    adr_url[0] = 0;
    if (i < 0) return 0;
    if (net_offline(net ? NULL : u)) { set_status(1, NO_NET_MSG, NULL); return 0; }
    Source *s = &sources[i];
    memset(s, 0, sizeof *s);
    s->addr = s->auto_added = 1;
    adr_film = 0;
    if (net) {
        s->type = SRC_DLNA;
        snprintf(s->name, sizeof s->name, "%s", T("Home network"));
        cur_src = i;
        load_start(s);
        return 0;
    }
    int k = addr_kind_url(u);
    if (!iptv_is_local_path(u)) {
        draw_busy("Opening...", adr_name);
        net_cancel = 0;
        dl_hold_for(u, DL_HOLD_LIST);                        /* (an account with one connection) */
        unsigned char *b = k == ADDR_ASK ? malloc(8192) : NULL;
        int st = 0, n = b ? adr_ask_server(u, b, 8192, &st, at, sizeof at, err, sizeof err) : 0;
        if ((n < 0 || k == ADDR_XTREAM) && !net_cancel && (http = adr_only_http(u, sizeof u)) && b) n = adr_ask_server(u, b, 8192, &st, at, sizeof at, err, sizeof err);
        if (b && n > 0 && st < 400) k = addr_kind_data(b, (size_t)n, &film);
        else if (b) k = ADDR_WEB;                            /* (an error answer: the page's reader says which) */
        free(b);
        dl_hold_end(DL_HOLD_LIST);
        if (net_cancel) { net_cancel = 0; s->type = SRC_ADDRESS; return 0; }
        if (n < 0) { s->type = SRC_ADDRESS; set_status(1, "Failed: %s", err); return 0; }
    }
    s->type = KIND[k];
    snprintf(s->url, sizeof s->url, "%s", u);
    if (k == ADDR_XTREAM && xtream_from_url(u, h, sizeof h, s->user, sizeof s->user, s->pass, sizeof s->pass)) snprintf(s->url, sizeof s->url, "%s", h);
    if (adr_name[0]) snprintf(s->name, sizeof s->name, "%s", adr_name); else addr_name(u, s->name, sizeof s->name);
    adr_load();
    if (adr_book) { addr_recent(adr_book, s->name, u); adr_save(); adr_isel[0] = 0; adr_iscroll = 0; }
    plog("address: opened as %s%s", k == ADDR_STREAM ? film ? "a film" : "a stream" : k == ADDR_M3U || k == ADDR_FILE ? "a playlist" : k == ADDR_XTREAM ? "an account" :
         k == ADDR_ARCHIVE ? "archive.org" : "a web page", http ? " (http)" : "");
    adr_film = film;
    sel = src_disp(i);
    return src_open(i);
}
/* a list came (rc 0) or not: a page's title becomes its name among the last ones; a robot test: other ways offered */
static void adr_loaded(int rc, const char *e)
{
    if (rc != 0) { if (strstr(e, "robot test")) { rob_menu = 1; rob_sel = 0; } return; }
    if (!adr_book || !web_title[0] || cur_src < 0 || cur_src >= nsources || !sources[cur_src].addr || sources[cur_src].type != SRC_WEB) return;
    if (!adr_book->nrecent || strcmp(adr_book->recent[0].url, sources[cur_src].url)) return;
    addr_recent(adr_book, web_title, sources[cur_src].url);
    snprintf(sources[cur_src].name, sizeof sources[cur_src].name, "%s", adr_book->recent[0].name);
    adr_save();
}
/* Select > Bookmark in a web page's list: the chosen row's page, else the page the list is of */
static int adr_can_mark(void) { return state == ST_CHANNELS && web_on() && sources[cur_src].type == SRC_WEB && web_at[0]; }
static void adr_mark_row(void)
{
    const Channel *c = focus == 1 && sel < nvis ? &chans.items[vis[sel]] : NULL;
    if (c && web_is_card(c)) adr_bookmark(c->name, c->url + 4);
    else adr_bookmark(web_single && c ? c->name : web_nback ? "" : sources[cur_src].name, web_at);
}
static void rob_input(unsigned p)
{
    if (p & SCE_CTRL_DOWN) rob_sel = (rob_sel + 1) % 3;
    if (p & SCE_CTRL_UP) rob_sel = (rob_sel + 2) % 3;
    if (p & SCE_CTRL_CIRCLE) { rob_menu = 0; return; }
    if (!(p & SCE_CTRL_CROSS)) return;
    rob_menu = 0;
    if (rob_sel == 2) return;
    if (state == ST_CHANNELS) { state = ST_SOURCES; web_clear(); int i = adr_row(); sel = i >= 0 ? src_disp(i) : 0; }
    dl_open = dev_open = 0;
    adr_open_screen(rob_sel ? ADR_MARKS : ADR_TYPE);
    if (rob_sel == 0) adr_type();
}
static void rob_draw(void)
{
    const char *it[3] = { T("Open another address"), T("Bookmarks"), T("Back") };
    scr_menu(T("The site wants a robot test: the Vita cannot do it"), it, 3, rob_sel);
}
