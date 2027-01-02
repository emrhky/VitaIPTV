#ifndef WEBSRC_H
#define WEBSRC_H
/* 1.5: two kinds of playlist that are not IPTV lists.
 *
 * Internet Archive (archive.org): a collection, a search or a single item, given as its archive.org address or as
 * words to search for. The list comes from the site's search API (films only, most watched first, 500 at most);
 * each film is "ia:<identifier>" until it is opened: then its metadata says which file to play (an MP4 the Vita
 * can play), and that address is kept (ia_cache_*) so the list, the "continue from" points and the downloads use it.
 *
 * A web page: the videos written in the page itself (a <video> / <source>, the og:video line, the video data for
 * search engines, the data some sites put in the page (__NEXT_DATA__ and the like), any .m3u8 / .mp4... address in
 * it), one step into the pages it shows inside it (iframes). A site that makes its video address with JavaScript has
 * nothing here: jsweb.h runs the page's scripts when the user turned that on; the check says so (with the other reasons: DRM, DASH, H.265, encrypted
 * HLS...).
 *
 * Portable C (the PC tests: tests/test_websrc.c). No network here: main.c downloads, these read. */
#include <stddef.h>
#include "iptv.h"

/* ---- Internet Archive ---- */
#define IA_ROWS 500
/* the search for an address / words: q = the API's query (films only); id = the ID when it is an
 * archive.org/details/ID page ("" otherwise): a collection or one item, tried as a collection first (if that finds
 * nothing: "identifier:(ID)"). 0 = ok, -1 = not an archive.org address */
int  ia_query(const char *addr, char *q, size_t cap, char *id, size_t idcap);
/* 1.5.1: the same with words searched for (Square in the list): inside it (all = 0) or in the whole archive.
 * 1.5.2: field = where: IA_IN_TITLE_START (word beginnings in the title), IA_IN_TITLE (whole words in the title),
 * IA_IN_ALL (every field). No words: ia_query */
enum { IA_IN_TITLE_START, IA_IN_TITLE, IA_IN_ALL };
int  ia_query_words(const char *addr, const char *words, int all, int field, char *q, size_t cap, char *id, size_t idcap);
/* the API address for a query: sorted (IA_SORT_*), page 1, 2... of IA_ROWS */
enum { IA_SORT_POPULAR, IA_SORT_NEW, IA_SORT_YEAR, IA_SORT_TITLE, IA_SORTS };
int  ia_search_url(const char *q, int sort, int page, char *out, size_t cap);
/* the search's answer as films ("ia:<id>", the source's name as their group, poster / year / plot). Returns how
 * many; *found = the API's total (more than IA_ROWS: only the first ones) */
int  ia_parse_search(const char *json, size_t len, const char *group, ChannelList *out, int *found);
/* an item's metadata (archive.org/metadata/ID): the file to play. url = https://archive.org/download/ID/NAME;
 * *dur_s its length (0 = not given), plot (may be NULL) its description. 0 = found, -1 = no file the Vita plays
 * (why: English, for T_msg) */
int  ia_pick_file(const char *json, size_t len, const char *id, char *url, size_t cap, int *dur_s,
                  char *plot, size_t pcap, char *why, size_t wcap);
/* the files chosen before (a small text file: "id|url|length") */
void ia_cache_load(const char *path);
const char *ia_cache_get(const char *id, int *dur_s);
void ia_cache_put(const char *path, const char *id, const char *url, int dur_s);
/* 1.2.1: an item with more than one video (the user's archive.org/details/aaa-archive: 45): each uploaded video once,
 * with the file to play (the archive's H.264 copy, else the upload if it is an MP4), in natural name order.
 * Returns how many; *left = videos with no file the Vita plays. */
typedef struct { char url[IPTV_URL_MAX]; char title[IPTV_NAME_MAX]; int dur_s; } IaVideo;
int  ia_list_videos(const char *json, size_t len, const char *id, IaVideo *out, int max, int *left);

/* ---- web pages ---- */
#define WEB_MAX_VIDEOS 300                  /* 1.2.1: 24 -> 300 (a folder's list of files: archive.org/download/ID/) */
#define WEB_MAX_SUBS 4
#define WEB_MAX_FRAMES 8                    /* 1.2.4y: 3 -> 8 (two steps deep: a player page inside an embed page) */
enum { WV_FILE = 1, WV_HLS, WV_DASH };
typedef struct {
    char url[IPTV_URL_MAX];
    int kind;                               /* WV_* */
    char title[IPTV_NAME_MAX];              /* from the page (og:title / <title> / the video data), may be "" */
    int page;                               /* 1.2.4y: found in the page itself (0) or in frames[page - 1] (its Referer) */
} WebVideo;
typedef struct {
    WebVideo v[WEB_MAX_VIDEOS];
    int n;
    char title[IPTV_NAME_MAX];              /* the page's own title */
    char poster[IPTV_URL_MAX];              /* og:image */
    char plot[480];                         /* og:description */
    char frames[WEB_MAX_FRAMES][IPTV_URL_MAX];   /* iframes to look into */
    int nframes;
    int frame_from[WEB_MAX_FRAMES];         /* 1.2.4y: the page each was found in (0 = the page, k = frames[k - 1]) */
    int cur_page;                           /* 1.2.4y: set by the caller before web_scan: the page being scanned */
    int max_depth;                          /* 1.2.4y: frames inside frames this deep are looked into (0 = 1, as before) */
    int scripts;                            /* <script> tags */
    int js_player;                          /* a known JavaScript player is named (jwplayer, video.js, hls.js...) */
    int drm;                                /* DRM is named (widevine, playready, fairplay...) */
    int skipped_formats;                    /* 1.5.1: WebM / Ogg videos seen (VP8 / VP9 / Theora: left out) */
    char subs[WEB_MAX_SUBS][IPTV_URL_MAX];  /* 1.2.10: subtitle files named (.vtt, .srt): not videos */
    int nsubs;
    char part[2][IPTV_URL_MAX];             /* 1.2.16: addresses a script adds something to ("https://...m3u8?t=" + key): */
    int nparts, part_page[2];               /* ... tried when nothing else is found (web_parts) */
    int youtube;                            /* 1.2.10: YouTube players shown in it (not looked into: the app does not play them) */
} WebScan;
/* the videos of a page (base: its address, for relative ones); more pages (iframes) may be added to the same scan */
void web_scan(const char *html, size_t len, const char *base, WebScan *out);
/* 1.2.7: a video / an inner page found by the page's scripts (jsweb.h), as if written in the page cur_page */
void web_add_video(WebScan *s, const char *url, int kind);
void web_add_frame(WebScan *s, const char *url);
/* 1.2.17: a page without a video: the places in its own scripts that speak of one, for webcheck.txt (at most 60 lines) */
int  web_hints(const char *html, size_t len, char *out, size_t cap);
/* 1.2.18: the page's scripts ask its own site for the video's address ("$.post('/ajax/stream', { video_id: 5 }, function(r) { ... source:
 * r.video_url") and that question is written out in the page: it can be asked without running them (one big script file took 37 s on the
 * Vita). Only what goes to the same site and whose answer is given to a player. General: no site is known by name. Returns how many. */
typedef struct { char url[IPTV_URL_MAX]; char body[512]; int post; char field[48]; } WebAsk;   /* body: "a=1&b=2" (a GET has it in url); field: of the answer */
int  web_asks(const char *html, size_t len, const char *base, WebAsk *out, int max);
int  web_ask_answer(WebScan *s, const char *json, size_t len, const char *base, const char *field);   /* 1 = its video is in s */
int  web_csrf(const char *html, size_t len, char *out, size_t cap);   /* 1 = the page gives its scripts a token to send along (<meta name="csrf-token">) */
void web_parts(WebScan *s);                 /* 1.2.16: those of part[] as videos */
/* 1.2.8: a page without a video: the pages it leads to, as a visitor sees them (picture + title), for a list.
 * General rules, no site is known by name: links to the same site; the menus, the footer, login / privacy pages and
 * files are left out; the two links of one card (picture, title) are one. With three or more pictured links only those
 * and the episodes ("3. Bölüm", "Episode 3") stay. Returns how many. */
#define WEB_MAX_CARDS 200
typedef struct {
    char url[IPTV_URL_MAX];
    char title[IPTV_NAME_MAX];
    char img[IPTV_URL_MAX];                 /* "" = none */
    unsigned char q;                        /* how sure the title is (3 = its title / heading ... 0 = none yet) */
    unsigned char menu;                     /* from the page's top part */
    int pos;                                /* where in the page (inner use) */
} WebCard;
int  web_cards(const char *html, size_t len, const char *base, WebCard *out, int max);
int  web_card_episode(const char *title);   /* the title is an episode's / a season's */
int  web_card_match(const char *title, const char *words);   /* how many of the words are in it (letters folded) */
/* the site's own search as an address with "%s" for the words: from the page's data for search engines
 * (SearchAction) or its search form (GET). 1 = found; 2 = out is its OpenSearch description's address: download that
 * and web_opensearch it; 0 = none */
int  web_search_template(const char *html, size_t len, const char *base, char *out, size_t cap);
int  web_search_page(const char *html, size_t len, const char *base, char *out, size_t cap);   /* 1.2.10: 1 = out: the page its "search" link opens */
int  web_opensearch(const char *xml, size_t len, const char *base, char *out, size_t cap);   /* 1 = found */
int  web_search_fill(const char *tmpl, const char *words, char *out, size_t cap);   /* 0 = ok, -1 = no %s / too long */
int  web_item_page(const char *html, size_t len);   /* 1.2.9: it says it is one film's / episode's page (og:type video..., VideoObject) */
int  web_same_page(const char *a, const char *b);   /* 1.2.9: the same address ("https://h" and "https://h/" too) */
void web_home(const char *url, char *out, size_t cap);   /* "https://host/" of an address */
int  web_next_page(const char *html, size_t len, const char *base, char *out, size_t cap);   /* 1 = there is one */
/* an address made whole against base ("/a.mp4", "//host/a", "../a" ...) */
void web_resolve(const char *base, const char *rel, char *out, size_t cap);
/* 1.2.11: the open, documented ways in (no site is known by name; PeerTube is a program that many sites run):
 * providers' embed addresses, PeerTube's interface, feeds (RSS / Atom, podcasts) */
int  web_provider(const char *url, char *out, size_t cap);   /* 0 none, 1 out = an HLS playlist, 2 out = the provider's data (JSON, a list of files), 3 out = a file (1.2.12) */
int  pt_site(const char *html, size_t len);         /* the page says it is a PeerTube site's */
int  pt_api(const char *url, char *out, size_t cap);         /* a page's address there: 0 none, 1 out = its list's, 2 out = its video's */
int  pt_search(const char *url, char *out, size_t cap);      /* the search's, with "%s" */
int  pt_index(const char *url);                     /* 1.2.12: PeerTube's own search over all its sites (Sepia Search) */
int  pt_is_list(const char *json, size_t len);
int  pt_list(const char *json, size_t len, const char *url, WebCard *out, int max, char *next, size_t ncap);   /* how many; next "" = the end */
int  pt_video(const char *json, size_t len, const char *url, WebScan *s);       /* 1 = its video is in s */
void pt_captions(const char *json, size_t len, const char *url, WebScan *s);
typedef struct { char url[IPTV_URL_MAX], title[IPTV_NAME_MAX], img[IPTV_URL_MAX], plot[400], date[24]; int kind, dur_s; } WebFeedItem;   /* kind: WV_*, 0 = url is a page */
#define WEB_MAX_FEED 200
int  web_is_feed(const char *b, size_t len);
int  web_feed(const char *xml, size_t len, const char *base, WebFeedItem *out, int max, char *title, size_t tcap);   /* how many */
int  web_feed_link(const char *html, size_t len, const char *base, char *out, size_t cap);   /* 1 = the page names one */
/* 1.2.14: open archives with an interface of their own, when the user writes their address: the NASA library
 * (images.nasa.gov) and media.ccc.de; as pt_* (oa_api: 1 a list, 2 a video, 0 neither) */
enum { OA_NASA = 1, OA_CCC };
int  oa_site(const char *url);
int  oa_api(const char *url, char *out, size_t cap);
int  oa_search(const char *url, char *out, size_t cap);
int  oa_is_api(const char *url);
int  oa_list(const char *json, size_t len, const char *url, WebCard *out, int max, char *next, size_t ncap);
int  oa_video(const char *json, size_t len, const char *url, WebScan *s);
/* 1.2.15: the scripts a page names (src), in its order, without advert / statistics / robot test ones: to fetch early */
int  web_scripts(const char *html, size_t len, const char *base, char (*out)[IPTV_URL_MAX], int max);
/* 1.2.13: MediaCMS (a program many video sites run), as pt_*; Owncast (one live channel) */
int  mc_site(const char *html, size_t len);
int  mc_api(const char *url, char *out, size_t cap);
int  mc_search(const char *url, char *out, size_t cap);
int  mc_is_list(const char *json, size_t len);
int  mc_list(const char *json, size_t len, const char *url, WebCard *out, int max, char *next, size_t ncap);
int  mc_video(const char *json, size_t len, const char *url, WebScan *s);
int  oc_site(const char *html, size_t len);
int  oc_status(const char *json, size_t len);       /* 1 on, 0 off, -1 not Owncast's answer */
/* 1.2.13: Jellyfin: the user's own media server, with its account */
#define JF_PAGE 100
void jf_base(const char *url, char *out, size_t cap);
void jf_login_body(const char *user, const char *pass, char *out, size_t cap);
int  jf_login(const char *json, size_t len, char *tok, size_t tc, char *uid, size_t uc);
int  jf_items(const char *json, size_t len, const char *base, const char *uid, const char *url, WebCard *out, int max, char *next, size_t ncap);
int  jf_item(const char *json, size_t len, const char *base, const char *key, WebScan *s, char *why, size_t wcap);
/* an HLS playlist's problems for the Vita (WH_* bits; 0 = none seen) */
enum { WH_AES = 1, WH_DRM = 2, WH_HEVC = 4, WH_FMP4 = 8, WH_MASTER = 16, WH_VOD = 32 };
int  web_hls_check(const char *m3u8, size_t len);
/* the reason a page gave nothing, for the screen (English, for T_msg); http_err = the download's error ("" = ok) */
const char *web_reason(const WebScan *s, const char *http_err, int hls_bits);

#endif
