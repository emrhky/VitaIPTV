/* VitaIPTV: part of main.c - the on-screen keyboard, search, the PIN, the playlist and settings forms.
 * Not built on its own: main.c includes the parts in order (1.2.1), so what main.c and the parts
 * before this one declare is visible here. */

/* ---- on-screen keyboard -------------------------------------------------- */
enum { IME_SEARCH, IME_FIELD, IME_PIN, IME_NEWPIN, IME_NEWPIN2, IME_ZAP, IME_ADDR, IME_MARK };   /* 0.8.0: PIN check, a new PIN, a channel number */
static SceWChar16 ime_title[64], ime_init[520], ime_buf[520];
static int ime_active, ime_purpose;
static char *ime_target;
static size_t ime_cap;

static void ime_open(const char *title, const char *initial, int password, int purpose, char *target, size_t cap)
{
    SceImeDialogParam p;
    sceImeDialogParamInit(&p);
    utf8_to_utf16(T(title), (uint16_t *)ime_title, 64);
    utf8_to_utf16(initial, (uint16_t *)ime_init, 520);
    memset(ime_buf, 0, sizeof ime_buf);
    p.supportedLanguages = SCE_IME_LANGUAGE_ENGLISH;
    p.languagesForced = SCE_FALSE;
    int num = purpose == IME_PIN || purpose == IME_NEWPIN || purpose == IME_NEWPIN2 || purpose == IME_ZAP;   /* 0.8.0: digits */
    p.type = num ? SCE_IME_TYPE_NUMBER : SCE_IME_TYPE_DEFAULT;
    p.option = 0;
    p.textBoxMode = password ? SCE_IME_DIALOG_TEXTBOX_MODE_PASSWORD : SCE_IME_DIALOG_TEXTBOX_MODE_WITH_CLEAR;
    p.title = ime_title;
    p.maxTextLength = num ? (purpose == IME_ZAP ? 5 : 6) : purpose == IME_SEARCH ? 64 : 500;
    p.initialText = ime_init;
    p.inputTextBuffer = ime_buf;
    ime_purpose = purpose;
    ime_target = target;
    ime_cap = cap;
    int r = sceImeDialogInit(&p);
    plog("ime: sceImeDialogInit -> 0x%08X", (unsigned)r);
    if (r >= 0) ime_active = 1;
    else set_status(1, "The keyboard could not be opened (see log.txt)", NULL);
}

static void clear_search(void)
{
    int was_vod_search = search_fold[0] && section != SEC_LIVE && loaded_group == -4;
    search_q[0] = search_fold[0] = 0;
    if (was_vod_search) {                                    /* 0.8.0: the results go; the category is opened again with X */
        channel_list_free(&chans);
        channel_list_init(&chans);
        loaded_group = -1;
        fav_rank_n = nfav_ch = 0;
        focus = 0;
    }
    rebuild_visible();
}

/* ---- 0.8.0: parental lock (PIN), the channel number, searching every film ---- */
static char f_pin[8];                       /* the settings form's PIN */
static int f_adult;                         /* (the settings form's, below) */
static void stop_all(void);
static int pin_ok;                          /* the PIN was given (adult content open until the console sleeps; 0.8.1) */
static int form_pin_ok;                     /* 0.8.1: the PIN was given in the settings form now open (changing it,
                                             * turning "Hide adult" off): that does not open adult content */
static char pin_try[8];                     /* 0.8.1: a new PIN, until it is typed a second time */
enum { PA_NONE, PA_ACTIVATE, PA_ZAP, PA_GUIDE_PLAY, PA_OPEN_CAT, PA_EDIT_PIN, PA_ADULT_OFF, PA_ARCH };
static int pin_action, pin_arg;
static GProg pin_prog;
static void activate_item(int vi);
static void arch_play(int vi, const GProg *p, int off_ms, int from);
static void open_vod_category(int g);

/* this needs the PIN first: an adult channel / film / category while the lock is on */
static int adult_locked_text(const char *name, const char *group)
{
    if (!settings.pin[0] || pin_ok || settings.hide_adult) return 0;
    Channel tmp;
    memset(&tmp, 0, sizeof tmp);
    snprintf(tmp.name, sizeof tmp.name, "%s", name ? name : "");
    snprintf(tmp.group, sizeof tmp.group, "%s", group ? group : "");
    return iptv_is_adult(&tmp);
}
static int adult_locked(const Channel *c) { return c && settings.pin[0] && !pin_ok && !settings.hide_adult && (iptv_is_adult(c) || adult_locked_text(c->name, c->group)); }

static void pin_ask(int action, int arg)
{
    pin_action = action;
    pin_arg = arg;
    ime_open("PIN", "", 1, IME_PIN, NULL, 0);
}

static void pin_answer(const char *b)
{
    int act = pin_action;
    pin_action = PA_NONE;
    if (strcmp(b, settings.pin)) { set_status(1, "Wrong PIN", NULL); plog("pin: wrong"); return; }
    if (act == PA_EDIT_PIN || act == PA_ADULT_OFF) form_pin_ok = 1;   /* 0.8.1: managing the lock is not watching */
    else { pin_ok = 1; plog("pin: unlocked until the console sleeps"); }
    switch (act) {
    case PA_ACTIVATE: if (pin_arg >= 0 && pin_arg < nvis) activate_item(pin_arg); break;
    case PA_ZAP: if (pin_arg >= 0 && pin_arg < nvis) { return_state = ST_CHANNELS; state = ST_PLAYING; play_channel(pin_arg); } break;
    case PA_OPEN_CAT: open_vod_category(pin_arg); break;
    case PA_EDIT_PIN: ime_open("New PIN (4-6 digits, empty: no lock)", "", 1, IME_NEWPIN, NULL, 0); break;
    case PA_ADULT_OFF: f_adult = 0; break;
    case PA_ARCH: if (pin_arg >= 0 && pin_arg < nvis) arch_play(pin_arg, &pin_prog, 0, 0); break;
    default: break;
    }
}

/* channel number n (its place in the list, as shown): played; another category: "All" */
static void zap_number(int n)
{
    if (section != SEC_LIVE || in_episodes || n < 1 || n > chans.count) { set_status(1, "No channel with that number", NULL); return; }
    int ci = n - 1, vi = -1;
    for (int i = 0; i < nvis; i++) if (vis[i] == ci) { vi = i; break; }
    if (vi < 0) {
        if (state == ST_PLAYING) stop_all();                 /* (play_vis changes with the list) */
        search_q[0] = search_fold[0] = 0;
        cur_group = g_all >= 0 ? g_all : 0;
        rebuild_visible();
        for (int i = 0; i < nvis; i++) if (vis[i] == ci) { vi = i; break; }
    }
    if (vi < 0) { set_status(1, "No channel with that number", NULL); return; }
    sel = vi;
    focus = 1;
    plog("player: channel number %d", n);
    if (adult_locked(&chans.items[ci])) { pin_ask(PA_ZAP, vi); return; }
    return_state = ST_CHANNELS;
    state = ST_PLAYING;
    play_channel(vi);
}

/* films / series: a search through every category (the server sends them all; only the matches are kept) */
static void vod_search(const char *q)
{
    if (cur_src < 0 || cur_src >= nsources || sources[cur_src].type != SRC_XTREAM) return;
    int series = section == SEC_SERIES;
    load_begin(&sources[cur_src], LOAD_SEARCH, NULL, cur_group);
    if (!job_active) return;
    snprintf(job.query, sizeof job.query, "%s", q);
    iptv_fold(q, job.folded, sizeof job.folded);
    job.series = series;
}

static void open_vod_category(int g)
{
    if (g < 0 || g >= ngroups || vod_cat(g) < 0 || vod_cat(g) >= nvcats) return;
    load_begin(&sources[cur_src], section == SEC_FILMS ? LOAD_FILMS : LOAD_SERIES, vcats[vod_cat(g)].id, g);
}

static void search_submit(const char *b);
static int f_type;
static char f_url[IPTV_URL_MAX], f_user[IPTV_CRED_MAX], f_proxy[IPTV_URL_MAX];
#define ADDR_READY "https://"            /* 1.2.14: an address box starts with it */
static void ime_poll(void)
{
    if (!ime_active || sceImeDialogGetStatus() != SCE_COMMON_DIALOG_STATUS_FINISHED) return;
    SceImeDialogResult res;
    memset(&res, 0, sizeof res);
    sceImeDialogGetResult(&res);
    sceImeDialogTerm();
    ime_active = 0;
    if (res.button != SCE_IME_DIALOG_BUTTON_ENTER) return;
    char q[1100];
    utf16_to_utf8((const uint16_t *)ime_buf, q, sizeof q);
    char *b = q, *e;
    while (*b == ' ') b++;                                   /* trim */
    e = b + strlen(b);
    while (e > b && e[-1] == ' ') *--e = 0;
    if (ime_purpose == IME_FIELD) {
        snprintf(ime_target, ime_cap, "%s", b);
        source_clean_field(ime_target);
        if (ime_target == f_url || ime_target == f_proxy || (ime_target == f_user && (f_type == 2 || f_type == 4))) {   /* 1.2.14: an address */
            addr_fix(ime_target);
            if (!ime_target[0] && ime_target == f_url && f_type != 3) snprintf(f_url, sizeof f_url, "%s", ADDR_READY);
        }
        return;
    }
    if (ime_purpose == IME_PIN) { pin_answer(b); return; }  /* 0.8.0 */
    if (ime_purpose == IME_NEWPIN) {
        size_t o = 0;
        char np[8];                                          /* (0.8.1: a wrong one keeps the PIN there was) */
        for (const char *d = b; *d && o + 1 < sizeof np; d++) if (*d >= '0' && *d <= '9') np[o++] = *d;
        np[o] = 0;
        if (o && o < 4) { set_status(1, "The PIN needs 4 to 6 digits", NULL); return; }
        if (!o) { f_pin[0] = 0; set_status(0, "The lock is removed when you save", NULL); return; }
        snprintf(pin_try, sizeof pin_try, "%s", np);         /* 0.8.1: typed twice */
        ime_open("Type the new PIN again", "", 1, IME_NEWPIN2, NULL, 0);
        return;
    }
    if (ime_purpose == IME_NEWPIN2) {
        if (strcmp(b, pin_try)) set_status(1, "The two PINs are not the same: not changed", NULL);
        else { snprintf(f_pin, sizeof f_pin, "%s", pin_try); set_status(0, "The new PIN is used when you save", NULL); }
        memset(pin_try, 0, sizeof pin_try);
        return;
    }
    if (ime_purpose == IME_ZAP) { zap_number(atoi(b)); return; }
    if (ime_purpose == IME_ADDR) { addr_fix(b); if (b[0]) adr_go(b, NULL); return; }   /* 1.2.14 */
    if (ime_purpose == IME_MARK) { adr_renamed(b); return; }
    search_submit(b);
}

/* 1.5: the last searches (Square shows them first), kept in searches.txt */
#define RECENT_N 5
#define RECENT_FILE DATA_DIR "/searches.txt"
static char recent_q[RECENT_N][64];
static int nrecent = -1, recent_open, recent_sel;
static void recent_load(void)
{
    if (nrecent >= 0) return;
    nrecent = 0;
    FILE *f = fopen(RECENT_FILE, "r");
    if (!f) return;
    char line[128];
    while (nrecent < RECENT_N && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0]) snprintf(recent_q[nrecent++], sizeof recent_q[0], "%s", line);
    }
    fclose(f);
}
static void recent_push(const char *q)
{
    recent_load();
    char tmp[RECENT_N][64];
    int n = 0;
    snprintf(tmp[n++], sizeof tmp[0], "%s", q);
    for (int i = 0; i < nrecent && n < RECENT_N; i++) if (strcasecmp(recent_q[i], q)) memcpy(tmp[n++], recent_q[i], sizeof tmp[0]);
    memcpy(recent_q, tmp, sizeof tmp[0] * (size_t)n);
    nrecent = n;
    FILE *f = fopen(RECENT_FILE, "w");
    if (!f) return;
    for (int i = 0; i < nrecent; i++) fprintf(f, "%s\n", recent_q[i]);
    fclose(f);
}

/* what was typed (or chosen from the last searches) in a list */
static void search_submit(const char *b)
{
    if (web_can_search()) {                                  /* 1.2.8: the site's own search */
        if (!b[0]) return;
        recent_push(b);
        web_go(WEB_SEARCH, NULL, b);
        return;
    }
    int arch = section == SEC_LIVE && cur_src >= 0 && cur_src < nsources && sources[cur_src].type == SRC_ARCHIVE;   /* (1.2.8: a film called "1917") */
    int digits = b[0] != 0 && !arch;                                  /* 0.8.0: a number in a live list: that channel */
    for (const char *q = b; *q; q++) if (*q < '0' || *q > '9') digits = 0;
    if (digits && section == SEC_LIVE && !in_episodes && strlen(b) <= 5) { clear_search(); zap_number(atoi(b)); return; }
    if (b[0] && !digits) recent_push(b);                     /* 1.5 */
    if (arch) {                                              /* 1.5.1 */
        snprintf(ia_words, sizeof ia_words, "%s", b);        /* (empty: the whole list again) */
        ia_all = ia_search_all;
        ia_search_all = 0;
        ia_page = 1;
        search_q[0] = search_fold[0] = 0;
        ia_reload(0);
        return;
    }
    if (section != SEC_LIVE && !in_episodes && b[0]) { vod_search(b); return; }   /* 0.8.0: films / series: every category */
    snprintf(search_q, sizeof search_q, "%s", b);
    if (!search_q[0]) { clear_search(); return; }
    iptv_fold(search_q, search_fold, sizeof search_fold);
    rebuild_visible();
}

/* ---- language ---------------------------------------------------------------- */
static int system_lang = SCE_SYSTEM_PARAM_LANG_ENGLISH_US;

static void apply_language(void)
{
    int tr = settings.lang == 2 || (settings.lang == 0 && system_lang == SCE_SYSTEM_PARAM_LANG_TURKISH);
    lang_set(tr ? LANG_TR : LANG_EN);
}

/* ---- playlist and settings forms ------------------------------------------ */
enum { FORM_NONE, FORM_SOURCE, FORM_SETTINGS };
static int form_kind, form_sel, edit_index;              /* edit_index -1 = new source */
static int f_type;                                        /* 0 Xtream, 1 M3U, 2 single stream */
static char f_name[IPTV_NAME_MAX], f_url[IPTV_URL_MAX], f_user[IPTV_CRED_MAX], f_pass[IPTV_CRED_MAX], f_proxy[IPTV_URL_MAX];
static int f_lang, f_adult, f_hd, f_res;
static int f_theme;                                      /* 0.8.1: shown at once, back if the form is cancelled */
static int f_bg;                                         /* 1.4: the background, the same way */
static int f_srv, f_boost, f_speech, f_level, f_field;            /* 1.1: server off / when needed / always; the sound */
static int f_allf;                                               /* 1.2.17 */
static int f_hevc;                                               /* 1.2.16 */
static int f_webjs;                                              /* 1.2.7 */
static int f_autodl, f_touch;                                   /* 1.2.3 */
static int f_log;                                               /* 1.2.4n */
static const char *const AUTODL_NAMES[3] = { "Off", "1 episode", "2 episodes" };
static int set_scroll, form_about;                       /* 1.1: the settings' first row shown; "About" asked */
static int form_ask;                                     /* 1.1: O with changes: "Save the settings?" / "Save the playlist?" */
static const char *const AUTO_NAMES[3] = { "Off", "When needed", "Always" };
static const char *const BOOST_NAMES[4] = { "Off", "+3 dB", "+6 dB", "+9 dB" };
static const char *const LANG_NAMES[3] = { "Automatic (system)", "English", "Türkçe" };
static const char *const TYPE_NAMES[6] = { "Xtream (server + username + password)", "M3U playlist (link)", "Single stream (link)",
                                           "Internet Archive: free films of archive.org (an address or words)",   /* 1.5 */
                                           "Web page: the videos of a page",
                                           "Jellyfin: your own media server (address + username + password)" };   /* 1.2.13 */
#define NTYPES 6
#define NO_ACCOUNT (f_type == 3 || f_type == 4)

static void open_source_form(int index)
{
    form_kind = FORM_SOURCE;
    form_sel = 0;
    set_scroll = 0;                                          /* (1.1: the cards' first row shown) */
    form_ask = 0;
    status[0] = 0;
    edit_index = index;
    f_type = 0;
    f_name[0] = f_url[0] = f_user[0] = f_pass[0] = 0;
    if (index < 0) snprintf(f_url, sizeof f_url, "%s", ADDR_READY);   /* 1.2.14 */
    if (index >= 0) {
        const Source *s = &sources[index];
        f_type = s->type == SRC_XTREAM ? 0 : s->type == SRC_STREAM ? 2 : s->type == SRC_ARCHIVE ? 3 : s->type == SRC_WEB ? 4 : s->type == SRC_JELLYFIN ? 5 : 1;
        snprintf(f_name, sizeof f_name, "%s", s->name);
        snprintf(f_url, sizeof f_url, "%s", s->url);
        snprintf(f_user, sizeof f_user, "%s", s->user);
        snprintf(f_pass, sizeof f_pass, "%s", s->pass);
    }
}

static void open_settings_form(void)
{
    form_kind = FORM_SETTINGS;
    form_sel = 0;
    status[0] = 0;                                           /* (1.1: the help line of the row) */
    snprintf(f_proxy, sizeof f_proxy, "%s", settings.proxy);
    f_lang = settings.lang;
    f_adult = settings.hide_adult;
    f_hd = settings.hide_4k;
    snprintf(f_pin, sizeof f_pin, "%s", settings.pin);      /* 0.8.0 */
    form_pin_ok = 0;                                         /* 0.8.1: asked again every time the settings open */
    f_res = 0;
    for (int i = 0; i < RES_N; i++) if (RES_VALUES[i] == settings.res_pref) f_res = i;
    f_theme = settings.theme;
    f_bg = settings.bg;
    f_srv = settings.proxy_off || !settings.proxy[0] ? 0 : settings.auto_proxy == 2 ? 2 : 1;   /* 1.1 */
    f_boost = settings.snd_boost & 3;
    f_speech = settings.snd_dialog;
    f_level = settings.snd_level;
    f_field = settings.snd_field;                            /* 1.3 */
    f_autodl = settings.auto_dl;                             /* 1.2.3 */
    f_touch = settings.touch;
    f_allf = settings.all_folders;                           /* 1.2.17 */
    f_hevc = settings.hevc;                                  /* 1.2.16 */
    f_webjs = settings.web_js;                               /* 1.2.7 */
    f_log = settings.log_all;
    set_scroll = 0;
    form_about = 0;
}

/* fields 3 / 4 mean username / password, or Referer / User-Agent for a single stream: clear them when that changes */
static void set_form_type(int type)
{
    if ((type == 2) != (f_type == 2) || type >= 3 || f_type >= 3) f_user[0] = f_pass[0] = 0;
    if (type == 3 && !strcmp(f_url, ADDR_READY)) f_url[0] = 0;   /* 1.2.14 (the archive: words too) */
    if (type != 3 && !f_url[0]) snprintf(f_url, sizeof f_url, "%s", ADDR_READY);
    f_type = type;
}

static int source_field_enabled(int i)
{
    if (f_type == 4 && i == 3) return 1;                     /* 1.2.8: the site's search address */
    return !(NO_ACCOUNT && (i == 3 || i == 4));             /* (1.5: the archive and web pages need no account) */
}

#define SRC_FIELDS 5                                     /* (+1: "Delete playlist" when editing one; 1.1: no Save / Cancel rows) */
/* 1.1: the settings' rows (the address and the test only while the server is on) */
enum { SF_LANG, SF_THEME, SF_BG, SF_RES, SF_ADULT, SF_HD, SF_PIN, SF_BOOST, SF_LEVEL, SF_SPEECH, SF_FIELD, SF_AUTODL, SF_TOUCH, SF_HEVC, SF_WEBJS,
       SF_SERVER, SF_ADDR, SF_TEST, SF_STORAGE, SF_ALLF, SF_LOG, SF_CLR_RECENT, SF_CLR_WATCHED, SF_ABOUT, SF_N };   /* (1.2.4n: SF_LOG) */
static int set_rows(int *ids)
{
    int n = 0;
    for (int k = 0; k < SF_N; k++)
        if ((f_srv || (k != SF_ADDR && k != SF_TEST)) && (k != SF_TOUCH || !is_vita_tv()) && (k != SF_WEBJS || js_web_available()) && (k != SF_HEVC || tsp_hevc_built())) ids[n++] = k;   /* (1.2.3: no touch screen on a Vita TV) */
    return n;
}
static int set_id(void)
{
    int ids[SF_N], n = set_rows(ids);
    return form_sel >= 0 && form_sel < n ? ids[form_sel] : -1;
}
static int set_count(void) { int ids[SF_N]; return set_rows(ids); }
static void set_go(int id)                                  /* the row of setting id selected */
{
    int ids[SF_N], n = set_rows(ids);
    for (int i = 0; i < n; i++) if (ids[i] == id) form_sel = i;
}
static int confirm_delete;                               /* the edit form's "Delete playlist?" box */
static int confirm_clear_recent;                         /* 0.5.0: the settings' "Clear recently watched?" box */
static int confirm_clear_watched;                        /* 0.7.0: "Clear watched episodes?" */
static int clear_watched(void);
static int server_test_pending;                          /* 0.5.0: "Test server" runs after the frame (it draws its own) */
static int filters_changed;                              /* settings saved: 1 adult on, 2 adult off, 4 4K on, 8 4K off */

static int src_field_count(void) { return edit_index >= 0 ? SRC_FIELDS + 1 : SRC_FIELDS; }

static int field_enabled(int i)
{
    if (form_kind == FORM_SOURCE) return source_field_enabled(i);
    return 1;
}

static void form_move(int dir)
{
    int n = form_kind == FORM_SOURCE ? src_field_count() : set_count();
    if (form_kind == FORM_SETTINGS && status[0] && !status_err) status[0] = 0;   /* (1.1: the help line of the row instead) */
    for (int k = 0; k < n; k++) {
        form_sel = (form_sel + dir + n) % n;
        if (field_enabled(form_sel)) return;
    }
}

/* host part of a URL, used as a default name */
static void host_of(const char *url, char *out, size_t n)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t k = 0;
    while (p[k] && p[k] != '/' && p[k] != ':' && p[k] != '?' && k + 1 < n) { out[k] = p[k]; k++; }
    out[k] = 0;
}

static void save_source_form(void)
{
    source_clean_field(f_name);
    source_clean_field(f_url);
    addr_fix(f_url);                                         /* 1.2.14 */
    if ((f_type == 1 || f_type == 2 || f_type == 4) && f_url[0] && !strstr(f_url, "://")) {   /* ("site.com/list.m3u") */
        char full[IPTV_URL_MAX];
        if (addr_full(f_url, full, sizeof full)) snprintf(f_url, sizeof f_url, "%s", full);
    }
    source_clean_field(f_user);
    source_clean_field(f_pass);
    if (!f_url[0]) { set_status(1, f_type == 0 || f_type == 5 ? "Enter the server address" : "Enter the link", NULL); if (f_type != 3) snprintf(f_url, sizeof f_url, "%s", ADDR_READY); form_sel = 2; return; }
    Source s;
    memset(&s, 0, sizeof s);
    char h[IPTV_URL_MAX], u[IPTV_CRED_MAX], p[IPTV_CRED_MAX];
    int converted = 0;
    if ((f_type == 1 || f_type == 4) && (strstr(f_url, "archive.org/details/") || strstr(f_url, "archive.org/search"))) f_type = 3;   /* 1.5 */
    if (f_type == 3) {
        char q[IPTV_URL_MAX + 64], id[96];
        if (ia_query(f_url, q, sizeof q, id, sizeof id) != 0) { set_status(1, "Enter an archive.org address or words to search for", NULL); form_sel = 2; return; }
    }
    if (f_type <= 1 && xtream_from_url(f_url, h, sizeof h, u, sizeof u, p, sizeof p)) {   /* pasted get.php link */
        snprintf(f_url, sizeof f_url, "%s", h);
        snprintf(f_user, sizeof f_user, "%s", u);
        snprintf(f_pass, sizeof f_pass, "%s", p);
        converted = f_type != 0;
        f_type = 0;
    }
    if (f_type == 4) {                                       /* 1.2.8 */
        if (!strcmp(f_user, "https://")) f_user[0] = 0;
        f_pass[0] = 0;
        if (f_user[0] && !strstr(f_user, "%s")) { set_status(1, "Write %s where the search words are", "%s"); form_sel = 3; return; }
    }
    if (f_type == 5 && !f_user[0]) { set_status(1, "Jellyfin needs a username", NULL); form_sel = 3; return; }
    if (f_type == 0 && (!f_user[0] || !f_pass[0])) { set_status(1, "Xtream needs a username and a password", NULL); form_sel = f_user[0] ? 4 : 3; return; }
    s.type = f_type == 0 ? SRC_XTREAM : f_type == 1 ? SRC_M3U_URL : f_type == 3 ? SRC_ARCHIVE : f_type == 4 ? SRC_WEB : f_type == 5 ? SRC_JELLYFIN : SRC_STREAM;
    if (!strncasecmp(f_url, "ux0:", 4) && s.type == SRC_M3U_URL) s.type = SRC_M3U_FILE;
    if (!f_name[0]) host_of(f_url, f_name, sizeof f_name);
    snprintf(s.name, sizeof s.name, "%s", f_name);
    snprintf(s.url, sizeof s.url, "%s", f_url);
    snprintf(s.user, sizeof s.user, "%s", f_user);          /* single stream: Referer and User-Agent */
    snprintf(s.pass, sizeof s.pass, "%s", f_pass);
    if (!strncmp(s.url, "https://", 8) && s.type != SRC_ARCHIVE && (edit_index < 0 || strcmp(sources[edit_index].url, s.url)))
        snprintf(src_check, sizeof src_check, "%s", s.url);   /* 1.2.14: does the server have https? */
    int keep = edit_index;                                   /* the row that stays selected */
    if (edit_index >= 0) {
        char ok[FAV_SRC_MAX], nk[FAV_SRC_MAX];               /* 0.5.0: a new address keeps its favourites */
        fav_source_key(&sources[edit_index], ok, sizeof ok);
        fav_source_key(&s, nk, sizeof nk);
        if (fav_rename_source(&favs, ok, nk)) save_favorites();
        sources[edit_index] = s;
    } else {
        int n = 0;                                           /* new entries go before the auto-found files */
        while (n < nsources && !sources[n].auto_added) n++;
        if (nsources >= MAX_SOURCES) { set_status(1, "Too many sources", NULL); return; }
        memmove(&sources[n + 1], &sources[n], sizeof(Source) * (size_t)(nsources - n));
        sources[n] = s;
        nsources++;
        keep = n;
    }
    form_kind = FORM_NONE;
    if (save_sources(keep) == 0)
        set_status(0, converted ? "Saved as Xtream (faster; live TV, films and series)" : "Saved", NULL);
}

static void test_server(void)
{
    char url[IPTV_URL_MAX + 16], err[160] = "";
    if (!f_proxy[0]) { set_status(1, "Enter the server address first", NULL); return; }
    Settings tmp = settings;
    snprintf(tmp.proxy, sizeof tmp.proxy, "%s", f_proxy);
    tmp.proxy_off = 0;
    if (proxy_url(&tmp, "x", url, sizeof url) != 0) { set_status(1, "Bad server address", NULL); return; }
    char *q = strstr(url, "/play?");
    if (q) strcpy(q, "/ping");
    draw_busy("Testing the server...", f_proxy);
    net_cancel = 0;
    Mem m = {0};
    if (http_get(url, NULL, NULL, &m, err, sizeof err) == 0 && m.buf && !strncmp(m.buf, "ok", 2)) set_status(0, "Server is running", NULL);
    else set_status(1, "No answer from the server: %s", err[0] ? err : "unexpected reply");
    free(m.buf);
}

static void save_settings_form(void)
{
    if (f_srv && !f_proxy[0]) { set_go(SF_ADDR); set_status(1, "Enter the server address first", NULL); return; }   /* 1.1 */
    filters_changed = 0;
    if (settings.hide_adult != f_adult) filters_changed |= f_adult ? 1 : 2;
    if (settings.hide_4k != f_hd) filters_changed |= f_hd ? 4 : 8;
    snprintf(settings.proxy, sizeof settings.proxy, "%s", f_proxy);
    settings.proxy_off = !f_srv;                             /* 1.1: off keeps the address */
    if (f_srv) settings.auto_proxy = f_srv;
    settings.snd_boost = f_boost;
    settings.snd_dialog = f_speech;
    settings.snd_level = f_level;
    settings.snd_field = f_field;
    settings.auto_dl = f_autodl;                             /* 1.2.3 */
    settings.touch = f_touch;
    settings.hevc = f_hevc;                                  /* 1.2.16 */
    tsp_set_hevc(settings.hevc);
    settings.web_js = f_webjs;                               /* 1.2.7 */
    touch_apply();
    if (settings.log_all != f_log) {                             /* 1.2.4n */
        settings.log_all = f_log;
        plog_set_all(1);
        plog("log: %s", f_log ? "everything from here" : "errors only from here");
        plog_set_all(f_log);
    }
    settings.lang = f_lang;
    settings.hide_adult = f_adult;
    settings.hide_4k = f_hd;
    if (strcmp(settings.pin, f_pin)) { plog("pin: %s", f_pin[0] ? "set" : "removed"); pin_ok = 0; }   /* 0.8.1: locked at once */
    snprintf(settings.pin, sizeof settings.pin, "%s", f_pin);
    settings.res_pref = RES_VALUES[f_res];
    settings.theme = f_theme;                                /* 0.8.1 */
    settings.bg = f_bg;                                      /* 1.4 */
    apply_look();
    int allf = settings.all_folders != f_allf;               /* 1.2.17: the app starts again with the other rights */
    settings.all_folders = f_allf;
    save_settings();
    if (allf && f_allf != acc_full) { acc_restart = f_allf ? 2 : 1; plog("access: All folders %s: starting again", f_allf ? "on" : "off"); }
    apply_language();
    for (int i = 0; i < nsources; i++) {                     /* 1.1: (the fixed rows' names in the new language) */
        if (sources[i].type == SRC_MYLIST) snprintf(sources[i].name, sizeof sources[0].name, "%s", T("My List"));
        if (sources[i].type == SRC_DOWNLOADS) snprintf(sources[i].name, sizeof sources[0].name, "%s", T("Downloads"));
    }
    form_kind = FORM_NONE;
    if (!status_err) set_status(0, "Settings saved", NULL);
}

/* the edit form's "Delete playlist" (after its Yes) */
static void delete_source(int i)
{
    if (i < 0 || i >= nsources) return;
    if (sources[i].type == SRC_JELLYFIN) jf_forget(&sources[i]);   /* 1.2.13 */
    if (sources[i].type == SRC_XTREAM || sources[i].type == SRC_M3U_URL) {   /* 1.1: its saved copy goes too */
        char path[128];
        cache_path(&sources[i], path, sizeof path);
        sceIoRemove(path);
    }
    memmove(&sources[i], &sources[i + 1], sizeof(Source) * (size_t)(nsources - i - 1));
    nsources--;
    form_kind = FORM_NONE;
    if (save_sources(i < nsources ? i : nsources - 1) == 0) set_status(0, "Deleted", NULL);
}

static void ask_server_address(void)
{
    ime_open("Transcoding server (e.g. http://192.168.1.20:8090)", f_proxy[0] ? f_proxy : "http://", 0, IME_FIELD, f_proxy, sizeof f_proxy);
}

/* 1.1: a settings row changed: X (cross 1) or left / right (dir) */
static void set_step(int dir, int cross)
{
    switch (set_id()) {
    case SF_LANG: f_lang = (f_lang + (dir < 0 ? 2 : 1)) % 3; break;
    case SF_THEME: f_theme = (f_theme + (dir < 0 ? UI_THEMES - 1 : 1)) % UI_THEMES; ui_set_theme(f_theme); break;   /* (seen at once) */
    case SF_BG: f_bg = (f_bg + (dir < 0 ? UI_BGS - 1 : 1)) % UI_BGS; ui_set_bg(f_bg); break;   /* 1.4 (seen at once) */
    case SF_RES: f_res = (f_res + (dir < 0 ? RES_N - 1 : 1)) % RES_N; break;
    case SF_ADULT:                                           /* (0.8.0: off only with the PIN; 0.8.1: always) */
        if (f_adult && settings.pin[0] && !form_pin_ok) pin_ask(PA_ADULT_OFF, 0);
        else f_adult = !f_adult;
        break;
    case SF_HD: f_hd = !f_hd; break;
    case SF_PIN:                                             /* 0.8.0: the parental lock's PIN (X only) */
        if (!cross) break;
        if (settings.pin[0] && !form_pin_ok) pin_ask(PA_EDIT_PIN, 0);   /* 0.8.1: always the current PIN first */
        else ime_open("New PIN (4-6 digits, empty: no lock)", "", 1, IME_NEWPIN, NULL, 0);
        break;
    case SF_BOOST: f_boost = (f_boost + (dir < 0 ? 3 : 1)) % 4; break;
    case SF_SPEECH: f_speech = !f_speech; break;
    case SF_LEVEL: f_level = (f_level + (dir < 0 ? 2 : 1)) % 3; break;   /* 1.2.2: off, between channels, night */
    case SF_FIELD: f_field = (f_field + (dir < 0 ? 3 : 1)) % 4; break;   /* 1.3 (Auto: 3) */
    case SF_AUTODL: f_autodl = (f_autodl + (dir < 0 ? 2 : 1)) % 3; break;   /* 1.2.3 */
    case SF_TOUCH: f_touch = !f_touch; break;
    case SF_HEVC: f_hevc = !f_hevc; break;
    case SF_ALLF: f_allf = !f_allf; break;
    case SF_WEBJS: f_webjs = !f_webjs; break;
    case SF_LOG: f_log = !f_log; break;                          /* 1.2.4n */
    case SF_STORAGE: if (cross) storage_open(); break;
    case SF_SERVER: {
        int was = f_srv;
        f_srv = (f_srv + (dir < 0 ? 2 : 1)) % 3;
        if (!was && f_srv && !f_proxy[0]) { set_go(SF_ADDR); ask_server_address(); }   /* turned on: its address */
        break;
    }
    case SF_ADDR: if (cross) ask_server_address(); break;
    case SF_TEST: if (cross) server_test_pending = 1; break; /* (0.5.0: not inside the frame: it crashed the app) */
    case SF_CLR_RECENT: if (cross) confirm_clear_recent = 1; break;
    case SF_CLR_WATCHED: if (cross) confirm_clear_watched = 1; break;
    case SF_ABOUT: if (cross) form_about = 1; break;
    default: break;
    }
}

static void form_activate(void)
{
    if (form_kind == FORM_SOURCE) {
        switch (form_sel) {
        case 0: set_form_type((f_type + 1) % NTYPES); break;
        case 1: ime_open("Name", f_name, 0, IME_FIELD, f_name, sizeof f_name); break;
        case 2: ime_open(f_type == 0 ? "Server address (e.g. http://host:8080)" : f_type == 3 ? "archive.org address or words" : f_type == 4 ? "Page link" : f_type == 5 ? "Server address (e.g. http://192.168.1.10:8096)" : "Link",
                         f_url, 0, IME_FIELD, f_url, sizeof f_url); break;
        case 3: if (f_type == 4) { ime_open("Search address (%s = the words)", f_user[0] ? f_user : "https://", 0, IME_FIELD, f_user, sizeof f_user); break; }   /* 1.2.8 */
                if (NO_ACCOUNT) break;
                ime_open(f_type == 2 ? "Referer (e.g. https://site/page)" : "Username", f_type == 2 && !f_user[0] ? ADDR_READY : f_user, 0, IME_FIELD, f_user, sizeof f_user); break;
        case 4: if (NO_ACCOUNT) break;
                ime_open(f_type == 2 ? "User-Agent" : "Password", f_pass, f_type != 2, IME_FIELD, f_pass, sizeof f_pass); break;
        case 5: if (edit_index >= 0) confirm_delete = 1; break;   /* Delete playlist: asks first */
        default: break;
        }
    } else {
        set_step(1, 1);
    }
}

/* 1.1: has the open form been changed (O then asks whether to save) */
static int form_changed(void)
{
    if (form_kind == FORM_SETTINGS) {
        int srv0 = settings.proxy_off || !settings.proxy[0] ? 0 : settings.auto_proxy == 2 ? 2 : 1;
        return f_lang != settings.lang || f_adult != settings.hide_adult || f_hd != settings.hide_4k || strcmp(f_pin, settings.pin) ||
               RES_VALUES[f_res] != settings.res_pref || f_theme != settings.theme || f_bg != settings.bg || strcmp(f_proxy, settings.proxy) ||
               f_srv != srv0 || f_boost != (settings.snd_boost & 3) || f_speech != settings.snd_dialog || f_level != settings.snd_level ||
               f_field != settings.snd_field || f_autodl != settings.auto_dl || f_touch != settings.touch || f_webjs != settings.web_js || f_hevc != settings.hevc || f_allf != settings.all_folders || f_log != settings.log_all;
    }
    if (edit_index < 0) return f_name[0] || (f_url[0] && strcmp(f_url, ADDR_READY)) || f_user[0] || f_pass[0];
    if (edit_index >= nsources) return 0;
    const Source *o = &sources[edit_index];
    int t0 = o->type == SRC_XTREAM ? 0 : o->type == SRC_STREAM ? 2 : o->type == SRC_ARCHIVE ? 3 : o->type == SRC_WEB ? 4 : o->type == SRC_JELLYFIN ? 5 : 1;
    return f_type != t0 || strcmp(f_name, o->name) || strcmp(f_url, o->url) || strcmp(f_user, o->user) || strcmp(f_pass, o->pass);
}

static void form_close(void)                                 /* (without saving) */
{
    if (form_kind == FORM_SETTINGS) apply_look();            /* (0.8.1: the theme as it was) */
    form_kind = FORM_NONE;
    form_ask = 0;
    status[0] = 0;
}

static void draw_form(void)
{
    static const UiHint H[] = { { UI_BTN_CROSS, "Edit / choose" }, { UI_BTN_CIRCLE, "Cancel" },
                                { UI_BTN_SEP, "" }, { UI_BTN_START, "Save" } };
    ScrField f[SF_N > SRC_FIELDS + 1 ? SF_N : SRC_FIELDS + 1];
    char stars[IPTV_CRED_MAX];
    if (form_kind == FORM_SOURCE) {
        size_t np = strlen(f_pass);
        if (np >= sizeof stars) np = sizeof stars - 1;
        memset(stars, '*', np);
        stars[np] = 0;
        static const char *const TYPE_SHORT[NTYPES] = { "Xtream", "M3U playlist", "Single stream", "Internet Archive", "Web page", "Jellyfin" };   /* 1.1: as cards */
        f[0] = (ScrField){ T("Type"), T(TYPE_SHORT[f_type]), SCR_F_CHOICE, 1, 0 };
        f[1] = (ScrField){ T("Name"), f_name, SCR_F_TEXT, 1, 0 };
        f[2] = (ScrField){ T(f_type == 0 || f_type == 5 ? "Server address" : f_type == 1 ? "Playlist link" : f_type == 3 ? "Address or words" :
                             f_type == 4 ? "Page link" : "Stream link"), f_url, SCR_F_TEXT, 1, 0 };
        f[3] = (ScrField){ T(f_type == 2 ? "Referer (if needed)" : f_type == 1 ? "Username (if needed)" : f_type == 4 ? "Search address (if needed)" : NO_ACCOUNT ? "Username (not needed)" : "Username"),
                           f_type == 3 ? "" : f_user, SCR_F_TEXT, f_type != 3, 0 };
        f[4] = (ScrField){ T(f_type == 2 ? "User-Agent (if needed)" : f_type == 1 ? "Password (if needed)" : NO_ACCOUNT ? "Password (not needed)" : "Password"),
                           NO_ACCOUNT ? "" : f_type == 2 ? f_pass : stars, SCR_F_TEXT, !NO_ACCOUNT, 0 };
        f[5] = (ScrField){ T("Delete playlist"), NULL, SCR_F_DANGER, 1, 0 };
        const char *info = NULL;
        switch (form_sel) {
        case 0: info = T(TYPE_NAMES[f_type]); break;
        case 1: info = T("The name in the playlists (empty: made from the address)."); break;
        case 2: info = f_type == 0 ? T("Tip: a pasted get.php link fills everything") :
                       f_type == 5 ? T("Your own Jellyfin server's address, as in its web page: http://192.168.1.10:8096") :
                       f_type == 3 ? T("archive.org/details/... (a collection or a film), archive.org/search?query=... or words (e.g. charlie chaplin).") :
                       f_type == 4 ? T("A page with a video in it. A site that makes its video with JavaScript needs \"JavaScript on web pages\" in Settings.") :
                       T("The address, http:// or https:// (short links work)."); break;
        case 3: case 4: info = f_type == 4 ? T("Only if \"Search the site\" finds nothing: search on the site in a browser, copy the address and write %s where the words are.") : f_type == 0 || f_type == 5 ? T("The account's username and password.") : T("Only if the server or the stream asks for it."); break;
        default: info = T("Removes this playlist (asks first)."); break;
        }
        scr_settings(T(edit_index >= 0 ? "Edit playlist" : "Add playlist"), f, src_field_count(), form_sel, &set_scroll, H, NH(H),
                     status, status_err, info);
        if (confirm_delete && edit_index >= 0 && edit_index < nsources) {
            char line[160];
            snprintf(line, sizeof line, T("\"%s\" will be removed from the list."), sources[edit_index].name);
            scr_confirm(T("Delete this playlist?"), line);
        }
    } else {
        static const UiHint HS[] = { { UI_BTN_CROSS, "Edit / choose" }, { UI_BTN_CIRCLE, "Cancel" },
                                     { UI_BTN_SEP, "" }, { UI_BTN_START, "Save" } };
        static const char *const INFO[SF_N] = {
            "The language of the app. Automatic follows the console's language.",
            "The colour of the selection and the lines (seen at once).",
            "The background: navy, black (OLED: everything black, best on the first Vita's screen), graphite or warm dark.",
            "Channels with several picture sizes open at this one.",
            "Hides adult categories and channels. Turning it off asks for the PIN when one is set.",
            "Hides the channels with 4K or UHD in their name (the Vita cannot play them).",
            "A 4-6 digit PIN: asked before adult channels play and before the lock is changed.",
            "For quiet channels; a limiter keeps it from distorting. Careful with loud sound on headphones.",
            "Between channels: quiet and loud channels about as loud as each other. Night: also loud scenes down and quiet speech up at once.",
            "5.1 films and channels: the voices louder in the stereo mix.",
            "Speakers: wider stereo, less of the deep bass they cannot play, clearer voices. Headphones: more natural stereo, and 5.1 sound around you. Auto: headphones when they are plugged in.",
            "When 40 percent of an episode is watched, the next ones are downloaded. An account with one connection downloads after you stop watching.",
            "In the player: a touch shows or hides the bar, drag the time line to jump; in a film two touches on the left / right third go 10 s back / ahead, in the middle they pause.",
            "Experimental: H.265 (HEVC) up to 1080p, decoded by the processor (uses more battery). Smoother with a plugin that opens the 4th core. Real 50 pictures a second in 1080p are too many.",
            "Web page playlists: the page's own scripts run to find its video. Slower; no DRM, no robot tests. Only for sites whose videos you may watch: that is up to you.",
            "Plays what the Vita cannot (HEVC, 1080i, AC-3...) through tools/vita_iptv_proxy.py on a PC.",
            "The server's address, e.g. http://192.168.1.20:8090",
            "Checks that the server answers.",
            "What the app keeps on the memory card, and clearing it.",
            "Videos on the Vita: also the folders the Vita keeps closed. Needs Enable Unsafe Homebrew in the HENkaku settings. The app starts again when it is changed.",
            "ux0:data/VitaIPTV/log.txt: only errors (the default), or everything the app does, for finding a problem.",
            "Removes the recently watched channels of every playlist. Favorites stay.",
            "Removes the ticks of watched episodes. Where films stopped is kept.",
            "Version, licence and the project's page.",
        };
        char ab[32];
        snprintf(ab, sizeof ab, "%s", APP_VERSION);
        int ids[SF_N], n = set_rows(ids);
        for (int i = 0; i < n; i++) {
            ScrField *x = &f[i];
            memset(x, 0, sizeof *x);
            x->enabled = 1;
            switch (ids[i]) {
            case SF_LANG: *x = (ScrField){ T("Language"), T(LANG_NAMES[f_lang]), SCR_F_CHOICE, 1, 0 }; break;
            case SF_THEME: *x = (ScrField){ T("Colour"), T(ui_theme_name(f_theme)), SCR_F_CHOICE, 1, 0 }; break;   /* (1.4: was "Theme") */
            case SF_BG: *x = (ScrField){ T("Background"), T(ui_bg_name(f_bg)), SCR_F_CHOICE, 1, 0 }; break;   /* 1.4 */
            case SF_RES: *x = (ScrField){ T("Preferred resolution"), T(RES_NAMES[f_res]), SCR_F_CHOICE, 1, 0 }; break;
            case SF_ADULT: *x = (ScrField){ T("Hide adult channels"), T(f_adult ? "On" : "Off"), SCR_F_TOGGLE, 1, 0 }; break;
            case SF_HD: *x = (ScrField){ T("Hide channels named 4K / UHD"), T(f_hd ? "On" : "Off"), SCR_F_TOGGLE, 1, 0 }; break;
            case SF_PIN: *x = (ScrField){ T("Parental lock (PIN)"), f_pin[0] ? "****" : T("Off"), SCR_F_TEXT, 1, 0 }; break;
            case SF_BOOST: *x = (ScrField){ T("Volume boost"), T(BOOST_NAMES[f_boost]), SCR_F_CHOICE, 1, 0 }; break;
            case SF_SPEECH: *x = (ScrField){ T("Clear speech (5.1)"), T(f_speech ? "On" : "Off"), SCR_F_TOGGLE, 1, 0 }; break;
            case SF_LEVEL: *x = (ScrField){ T("Sound levelling"), T(LEVEL_NAMES[f_level < 0 || f_level > 2 ? 0 : f_level]), SCR_F_CHOICE, 1, 0 }; break;
            case SF_FIELD: *x = (ScrField){ T("Sound field"), field_name(f_field), SCR_F_CHOICE, 1, 0 }; break;
            case SF_AUTODL: *x = (ScrField){ T("Download the next episode"), T(AUTODL_NAMES[f_autodl < 0 || f_autodl > 2 ? 0 : f_autodl]), SCR_F_CHOICE, 1, 0 }; break;
            case SF_TOUCH: *x = (ScrField){ T("Touch screen in the player"), T(f_touch ? "On" : "Off"), SCR_F_TOGGLE, 1, 0 }; break;
            case SF_HEVC: *x = (ScrField){ T("H.265 video"), T(f_hevc ? "On" : "Off"), SCR_F_TOGGLE, 1, 0 }; break;   /* 1.2.16 */
            case SF_WEBJS: *x = (ScrField){ T("JavaScript on web pages"), T(f_webjs ? "On" : "Off"), SCR_F_TOGGLE, 1, 0 }; break;   /* 1.2.7 */
            case SF_LOG: *x = (ScrField){ T("Log file"), T(f_log ? "Everything" : "Errors only"), SCR_F_CHOICE, 1, 0 }; break;   /* 1.2.4n (1.2.4o: a choice: the switch shows "On" only) */
            case SF_ALLF: *x = (ScrField){ T("All folders"), T(f_allf ? "On" : "Off"), SCR_F_TOGGLE, 1, 0 }; break;   /* 1.2.17 */
            case SF_STORAGE: *x = (ScrField){ T("Storage"), NULL, SCR_F_ACTION, 1, 0 }; break;
            case SF_SERVER: *x = (ScrField){ T("Transcoding server"), T(AUTO_NAMES[f_srv]), SCR_F_CHOICE, 1, 0 }; break;
            case SF_ADDR: *x = (ScrField){ T("Server address"), f_proxy, SCR_F_TEXT, 1, 1 }; break;
            case SF_TEST: *x = (ScrField){ T("Test server"), NULL, SCR_F_ACTION, 1, 1 }; break;
            case SF_CLR_RECENT: *x = (ScrField){ T("Clear Recently Watched"), NULL, SCR_F_ACTION, 1, 0 }; break;
            case SF_CLR_WATCHED: *x = (ScrField){ T("Clear watched episodes"), NULL, SCR_F_ACTION, 1, 0 }; break;
            default: *x = (ScrField){ T("About"), ab, SCR_F_ACTION, 1, 0 }; break;
            }
        }
        int id = set_id();
        scr_settings(T("Settings"), f, n, form_sel, &set_scroll, HS, NH(HS), status, status_err, id >= 0 ? T(INFO[id]) : NULL);
        if (confirm_clear_recent) scr_confirm(T("Clear recently watched?"), T("The recently watched channels of every playlist are removed. Favorites stay."));
        if (confirm_clear_watched) scr_confirm(T("Clear watched episodes?"), T("The ticks of watched episodes are removed. Where films stopped is kept."));
    }
}
