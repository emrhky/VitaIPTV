#ifndef IPTV_H
#define IPTV_H
#include <stddef.h>
#include <stdint.h>

#define IPTV_NAME_MAX     96
#define IPTV_GROUP_MAX    48
#define IPTV_URL_MAX      512
#define IPTV_CRED_MAX     256                /* also holds a user agent (single streams) */
#define IPTV_MAX_CHANNELS 30000

typedef struct {
    char name[IPTV_NAME_MAX];
    char group[IPTV_GROUP_MAX];
    char url[IPTV_URL_MAX];
    unsigned char adult;        /* the server marked it as adult (Xtream is_adult) */
    unsigned char kind;         /* CH_LIVE, CH_FILM (a file: pause, jump, resume) or CH_SERIES (opens its episodes) */
    unsigned short episode;     /* episode number (series), 0 = none; 1.1: My List's live channels: its entry + 1 */
    unsigned char archive;      /* 0.8.0: days the server keeps for catch-up (0 = none) */
    unsigned char cu_mode;      /* 0.8.0: how its catch-up address is made (CU_...) */
    unsigned short src_ix;      /* 1.1: a channel of My List: its playlist (sources[] index + 1), 0 = none / deleted */
    unsigned int extra;         /* 0.8.0: its extra fields in the list's pool (channel_extra), 0 = none */
} Channel;

enum { CH_LIVE = 0, CH_FILM = 1, CH_SERIES = 2 };
/* 0.8.0: catch-up (an earlier programme of a live channel) */
enum { CU_NONE = 0, CU_DEFAULT, CU_APPEND, CU_SHIFT, CU_FLUSSONIC, CU_XC };

/* 0.8.0: extra fields of a channel (channel_extra): EPG id and name, catch-up address, and for films / series
 * the poster, rating, year, genre, plot, cast, director, length */
enum { CX_TVG_ID = 'i', CX_TVG_NAME = 'n', CX_CATCHUP = 'c', CX_POSTER = 'p', CX_RATING = 'r', CX_YEAR = 'y',
       CX_GENRE = 'g', CX_PLOT = 'd', CX_CAST = 'a', CX_DIRECTOR = 'D', CX_DURATION = 't' };
#define IPTV_POOL_MAX (8 * 1024 * 1024)

typedef struct {
    Channel *items;
    int count;
    int cap;
    char *pool;                 /* 0.8.0: the channels' extra fields (offset 0 = none) */
    unsigned pool_len, pool_cap;
    char tvg_url[IPTV_URL_MAX]; /* 0.8.0: M3U: the EPG (XMLTV) address of the list (url-tvg / x-tvg-url), "" = none */
    char cu_src[IPTV_URL_MAX];  /* 0.8.0: M3U: the list's catch-up template (#EXTM3U catchup-source) */
} ChannelList;

typedef enum {
    SRC_M3U_URL,   /* M3U list on HTTP(S), optional Basic/Digest auth */
    SRC_XTREAM,    /* host + username + password (get.php style)      */
    SRC_STREAM,    /* single direct stream link, played immediately   */
    SRC_M3U_FILE,  /* local M3U file on the Vita memory card          */
    SRC_MYLIST,    /* 1.1: "My List", live channels gathered from the other playlists (mylist.h); never saved */
    SRC_DOWNLOADS, /* 1.3: "Downloads" (dl.h); 1.3.1: shown while there is one, can be moved; never saved */
    SRC_DEVICE,    /* 1.3.1: "Videos on the Vita": the video files on the memory cards, folder by folder */
    SRC_ARCHIVE,   /* 1.5: Internet Archive (archive.org): a collection, a search or an item (websrc.h) */
    SRC_WEB,       /* 1.5: a web page: the videos found in it (websrc.h) */
    SRC_JELLYFIN,  /* 1.2.13: the user's own media server */
    SRC_ADDRESS,   /* 1.2.14: "Open an address" (addr.h): a row of the home screen; never saved */
    SRC_DLNA       /* 1.2.14: the home network's media servers (dlna.h), opened from there; never saved */
} SourceType;

typedef struct {
    char name[IPTV_NAME_MAX];
    SourceType type;
    char url[IPTV_URL_MAX];     /* url, file path, or Xtream host */
    char user[IPTV_CRED_MAX];   /* single stream: Referer */
    char pass[IPTV_CRED_MAX];   /* single stream: User-Agent */
    int auto_added;             /* found in the data folder, not saved to sources.txt */
    int addr;                   /* 1.2.14: the "Open an address" row; type / url: what was opened from it last */
} Source;

typedef struct {
    char proxy[IPTV_URL_MAX];   /* transcoding server, e.g. http://192.168.1.20:8090 ("" = none) */
    int auto_proxy;             /* 0 off, 1 for channels the Vita cannot play, 2 (0.4.5) always: every channel through it */
    int proxy_off;              /* 1.1: the server turned off in the settings (its address is kept for later) */
    int lang;                   /* 0 = like the console, 1 = English, 2 = Turkish */
    int hide_adult;             /* leave adult channels out of the lists */
    int hide_4k;                /* leave channels labelled 4K / UHD / 2160p / 8K out (the Vita cannot play them) */
    int res_pref;               /* HLS picture size: 0 automatic (about 540p, else 720p), 1080/720/540/480, -1 the smallest */
    int plain_letters;          /* 0.4.5: 1 = Turkish letters drawn as plain ones (g s i c o u) as before; only in settings.txt */
    char pin[8];                /* 0.8.0: parental lock (adult categories and channels), digits; "" = off */
    /* 0.8.1: subtitles: size 0-3 (1 = medium, as before), colour 0-3 (white, yellow, green, blue),
     * place 0-2 (bottom, a little higher, top), background 0-2 (light band, dark box, none); the theme 0-3
     * (blue, green, purple, orange). Written to settings.txt only when not the default. */
    int sub_size, sub_color, sub_pos, sub_bg, theme;
    int bg;                             /* 1.4: the background scheme 0-3 (navy, black OLED, graphite, warm dark); theme: the colour 0-5 */
    /* 1.1: sound: boost 0-3 (off, +3, +6, +9 dB), speaker mode 0/1, clear dialogue for 5.1 0/1 (audiofx.h,
     * a52dec.h); written only when not off */
    int snd_boost, snd_speaker, snd_dialog, snd_level;   /* (1.2: snd_level, one level on every channel; 1.2.2: 0 off,
                                         * 1 between channels, 2 night (loud scenes down at once). snd_speaker: kept in the
                                         * file, no longer used: the speakers' sound goes with the sound field) */
    int adelay_sp, adelay_hp, adelay_bt;   /* 1.2.1: the sound delay in ms, 0..1000 (the sound comes later: the picture
                                         * waits for it); 1.2.2: kept for each output: speakers / headphones / Bluetooth */
    int snd_field;                      /* 1.3: sound field: 0 off, 1 speakers, 2 headphones, 3 auto (the default:
                                         * headphones when they are plugged in, else speakers) */
    int auto_dl;                        /* 1.2.3: the next episodes downloaded when 40% of one is watched: 0 off, 1, 2 */
    int web_js;                         /* 1.2.7: web pages: 1 = their JavaScript runs (jsweb.h); 0 = no (the default) */
    int hevc;                           /* 1.2.16: H.265 video decoded on the ARM: 0 = no (the default), 1 = yes */
    int all_folders;                    /* 1.2.17: the folders the Vita keeps closed (app/access.c): 0 = no (the default), 1 = yes */
    int touch;                          /* 1.2.3: the front touch screen in the player: 0 off (the default), 1 on */
    int log_all;                        /* 1.2.4n: log.txt: 0 the errors only (the default), 1 everything */
} Settings;

void channel_list_init(ChannelList *l);
void channel_list_free(ChannelList *l);
int  channel_list_push(ChannelList *l, const Channel *c);   /* 0.6.0 (films / series favourites); -1 full (extra is cleared) */
/* 1.5: c added with its extra fields: tags[k] (CX_...) = vals[k] (NULL / "" left out), at most maxlen each */
int  channel_list_add(ChannelList *l, const Channel *c, const char *tags, const char *const *vals, size_t maxlen);
/* 0.8.0: an extra field of channel c of list l (CX_...), NULL if it has none */
const char *channel_extra(const ChannelList *l, const Channel *c, char tag);
/* 0.8.0: the catch-up template of channel c (its own, else the list's), "" if none */
const char *channel_catchup_src(const ChannelList *l, const Channel *c);

/* An http(s) link to a film file (.mkv, .mp4, ... or Xtream /movie/ and /series/ links): played as a film.
 * 1.3: also a video file on the memory card (ux0:...mkv / .mp4 / .ts ...): played as a film (pause, jumps). */
int  iptv_is_film_url(const char *url);
/* 1.3: a path on the Vita (ux0:, ur0:, uma0:...), not a link */
int  iptv_is_local_path(const char *url);
/* Parses M3U/M3U8 text (extended or plain list of links). Returns channel count. */
int  m3u_parse(const char *text, size_t len, ChannelList *out);
extern int iptv_headers_dropped;     /* links whose User-Agent/Referer did not fit (they play without them) */

/* 1.2.4z: entries in a list's answer without building it: an Xtream JSON array of objects (json 1), whole; or the
 * links of an M3U (json 0). -1: not whole (cut or broken) */
int  iptv_list_check(const char *buf, size_t len, int json);

/* True if the text is an HLS media/master playlist (a single stream, not a channel list). */
int  m3u_is_hls(const char *text);

/* Parses sources.txt. Returns number of sources read. */
int  sources_parse(const char *text, Source *out, int max);

/* Builds the list URL of an Xtream source. Returns 0 on success, -1 if it did not fit. */
int  source_xtream_url(const Source *s, char *out, size_t outsz);

/* ---- Xtream Codes JSON API (live channels, films, series) ---- */
#define XT_MAX_CATS 2048
typedef struct { char id[24]; char name[IPTV_GROUP_MAX]; } XtCategory;

/* "http://host:port" without trailing slash (adds http:// when missing). */
int  source_xtream_base(const Source *s, char *out, size_t outsz);
/* .../player_api.php?username=U&password=P&action=<action> (no action: the account information) */
int  xtream_api_url(const Source *s, const char *action, char *out, size_t outsz);
/* 0.6.0: .../movie/USER/PASS/<file> (file "ID.ext"), the address of a film saved as a favourite */
int  xtream_movie_url(const Source *s, const char *file, char *out, size_t outsz);
/* 1.1: .../live/USER/PASS/<file> (file "ID.ts"), a live channel of My List with the playlist's current password */
int  xtream_live_url(const Source *s, const char *file, char *out, size_t outsz);
/* The account part of player_api.php's answer ("user_info"). Returns -1 if there is none. */
typedef struct {
    int found, auth;                    /* auth 0: wrong username or password */
    char status[24];                    /* "Active", "Expired", "Banned", "Disabled" */
    long exp;                           /* expiry, Unix time (0 = none given) */
    int active, max;                    /* connections in use / allowed */
    int srv_known;                      /* 0.8.0: the server's clock was given: */
    long srv_off;                       /* ... its local time - UTC, seconds (catch-up addresses use its local time) */
} XtAccount;
int  xtream_parse_account(const char *json, size_t len, XtAccount *a);
/* Parse get_live_categories JSON. Returns category count. */
int  xtream_parse_categories(const char *json, size_t len, XtCategory *out, int max);
/* Parse get_live_streams JSON into channels (group = category name). Returns channel count. */
int  xtream_parse_live(const char *json, size_t len, const Source *s,
                       const XtCategory *cats, int ncats, ChannelList *out);
/* get_vod_streams: films (kind CH_FILM, url .../movie/U/P/ID.EXT) */
int  xtream_parse_vod(const char *json, size_t len, const Source *s,
                      const XtCategory *cats, int ncats, ChannelList *out);
/* get_series: series (kind CH_SERIES, url = the series id) */
int  xtream_parse_series(const char *json, size_t len, const Source *s,
                         const XtCategory *cats, int ncats, ChannelList *out);
/* 0.8.0: get_vod_streams / get_series of every category, only the names matching the folded query (iptv_match),
 * at most max of them */
int  xtream_parse_vod_match(const char *json, size_t len, const Source *s, const XtCategory *cats, int ncats,
                            ChannelList *out, int series, const char *folded_query, int max);
/* 1.4.1: get_vod_streams / get_series made small for searching again: the fields a search result uses (name, id,
 * category, adult, extension, rating, year, genre; the picture only for series: 1.5.1) as JSON of the same shape (xtream_parse_vod_match
 * reads it). *out is malloc'd (the caller frees it); returns its length, 0 = none. */
size_t xtream_compact(const char *json, size_t len, int series, char **out);
/* get_series_info: the episodes (kind CH_FILM, group "Season N", url .../series/U/P/ID.EXT) */
int  xtream_parse_episodes(const char *json, size_t len, const Source *s, ChannelList *out);

/* 0.8.0: a film's or series' details (get_vod_info / the "info" of get_series_info); fields "" when not given */
typedef struct {
    char name[IPTV_NAME_MAX];
    char poster[IPTV_URL_MAX];
    char year[16];                      /* "2023" */
    char genre[96];
    char rating[16];                    /* "7.4" (out of 10) */
    char plot[700];
    char cast[256];
    char director[128];
    int dur_s;                          /* length in seconds, 0 = not given */
} VodInfo;
int  xtream_parse_vodinfo(const char *json, size_t len, VodInfo *out);   /* 0 = found */
/* 0.8.0: the year of a date ("2023-05-01" / "2023") or of a name ending in "(2023)"; "" if none */
void vod_year(const char *date, char *out, size_t outsz);

/* Writes sources.txt content (entries with auto_added are skipped). Returns length, -1 if it did not fit. */
int  sources_format(const Source *s, int n, char *out, size_t outsz);
/* Removes characters that would break the sources.txt format ('|', line breaks) and trims spaces. */
void source_clean_field(char *s);

/* Recognises an Xtream list link (.../get.php?username=U&password=P...) and splits it.
 * Returns 1 if it was one. */
int  xtream_from_url(const char *url, char *host, size_t hn, char *user, size_t un, char *pass, size_t pn);

void settings_defaults(Settings *st);
void settings_parse(const char *text, Settings *st);
int  settings_format(const Settings *st, char *out, size_t outsz);
/* Address of a channel through the transcoding server. 0 = ok, -1 = no server / too long. */
int  proxy_url(const Settings *st, const char *url, char *out, size_t outsz);
/* The same for a film started start_s seconds in (the server cuts it there). */
int  proxy_url_at(const Settings *st, const char *url, int start_s, char *out, size_t outsz);

/* Adult channel: marked by the server, or its category/name says so. */
int  iptv_is_adult(const Channel *c);
/* Removes adult channels from the list; returns how many were removed. */
int  iptv_remove_adult(ChannelList *l);
int  iptv_is_4k(const Channel *c);                   /* name or group says 4K / UHD / 2160p / 8K */
int  iptv_remove_4k(ChannelList *l);

/* ---- search helpers ---- */
/* Lower-cases and folds accents, Turkish letters included (Ç->c, Ğ->g, İ/ı->i, Ö->o, Ş->s, Ü->u),
 * so a search typed without special letters still matches. Returns the output length. */
size_t iptv_fold(const char *in, char *out, size_t outsz);
/* 1 if every space-separated word of the (already folded) query appears in name. */
int    iptv_match(const char *name, const char *folded_query);
/* UTF-8 <-> UTF-16 for the on-screen keyboard. Return the number of units written (without terminator). */
int    utf8_to_utf16(const char *in, uint16_t *out, int max_units);
int    utf16_to_utf8(const uint16_t *in, char *out, int outsz);

/* ---- where films and episodes were left ---- */
typedef struct { char url[IPTV_URL_MAX]; int pos_ms, dur_ms; } ResumeEntry;
int  resume_parse(const char *text, ResumeEntry *out, int max);
int  resume_format(const ResumeEntry *e, int n, char *out, size_t outsz);
int  resume_find(const ResumeEntry *e, int n, const char *url);       /* index or -1 */
int  resume_worth(int pos_ms, int dur_ms);   /* 0: barely started or watched to the end */
/* The film moves to the front with its new position (or is dropped when not worth keeping). Returns the count. */
int  resume_update(ResumeEntry *e, int n, int max, const char *url, int pos_ms, int dur_ms);

/* Percent-encodes src into dst. Returns 0 on success, -1 if it did not fit. */
int  url_encode(char *dst, size_t dstsz, const char *src);

#endif
