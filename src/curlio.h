#ifndef CURLIO_H
#define CURLIO_H
/* HTTPS with the app's own TLS (mbedTLS in third_party/, built in with HAVE_TLS). The Vita's own TLS
 * (sceHttp/sceSsl) fails on most sites today (handshake error 0x80431075), so https:// addresses go
 * through here. Without HAVE_TLS cio_available() is 0 and the app stays on sceHttp.
 * 0.6.0: plain http:// too (films, channels, lists): its own socket asks for a 1 MB receive buffer, the
 * system HTTP library keeps a small one, and with a long round trip the speed stops near buffer / time. */
#include <stddef.h>
#include <stdint.h>

/* 1.2.4p: a connection kept open between requests to the same server (posters: one connection, and with https one
 * TLS handshake, for many pictures). Owned by one thread at a time. */
typedef struct CioKeep CioKeep;
CioKeep *cio_keep_new(void);
void     cio_keep_free(CioKeep *k);          /* (closes what it holds; NULL is fine) */
int      cio_keep_reused(const CioKeep *k);  /* the last request went over the kept connection */
const char *cio_keep_why(const CioKeep *k);  /* 1.2.4t: why the last request's connection was not kept ("": it was) */
void     cio_keep_close(CioKeep *k);         /* 1.2.4q: closes what it holds, keeps the holder (NULL is fine) */
/* 1.2.4r: the shared connections (CioRequest.shared): closes those unused for 30 s (call now and then), closes all
 * (a video starts), and how many are open or in use */
void     cio_pool_idle(void);
void     cio_pool_close(void);
void     cio_pool_keep(int on);              /* 0: none kept open after a request (while a video plays) */
int      cio_pool_open(void);                /* 1.2.4r: connections made to an earlier address (its lookup failed) */

/* 1.2.4z: cookies as a browser keeps them, in memory only (never on the card) and only for the requests given one
 * (CioRequest.jar): each goes only to its own site and path, and to https only when it says Secure */
typedef struct CioJar CioJar;
CioJar *cio_web_jar(void);              /* the web page type's: its pages, their inner pages and the videos found */
void cio_jar_clear(CioJar *j);
int  cio_jar_count(CioJar *j);
void cio_jar_set(CioJar *j, const char *host, const char *path, const char *set_cookie);   /* one Set-Cookie value */
int  cio_jar_header(CioJar *j, int tls, const char *host, const char *path, char *out, size_t cap);   /* -1: not all fit */

/* 1.2.6: the same by address, for the system's HTTP: the "Cookie:" value to send; every Set-Cookie line of an answer kept */
int  cio_jar_for_url(CioJar *j, const char *url, char *out, size_t cap);
void cio_jar_take(CioJar *j, const char *url, const char *headers, size_t n);

/* 1.2.4z: a site's robot test ("check your browser first"). cio_get answers an error status (403/429/503) that is
 * one with err = CIO_CHECK_MSG (the status kept); the app only says so, it never tries to pass it */
#define CIO_CHECK_MSG "The site wants a browser check first (a robot test): the Vita cannot do it"
int  cio_check_page(const char *page, size_t n);     /* the page is such a test */
const char *cio_check_why(const char *page, size_t n);   /* 1.2.6: what in it says so (NULL: it is not one) */

/* called with every piece of the body; return non-zero to stop the transfer */
typedef int (*CioData)(void *ctx, const uint8_t *data, size_t len);
/* polled while waiting; return non-zero to abort (e.g. the player is stopping) */
typedef int (*CioStop)(void *ctx);

typedef struct {
    const char *url;
    const char *user, *pass;            /* HTTP basic authentication (may be NULL) */
    int connect_timeout_s;              /* 0 = 15 */
    int idle_timeout_s;                 /* no data for this long ends the transfer; 0 = 15 */
    CioData data;
    CioStop stop;
    void *ctx;
    int range;                          /* 1: ask only for bytes range_from..range_to (range_to 0 = to the end) */
    uint64_t range_from, range_to;
    uint64_t *total;                    /* out, may be NULL: the whole file's size when the server tells it */
    const char *ua, *referer;           /* User-Agent / Referer to send (NULL or "" = the app's own / none) */
    char *final_url;                    /* out, may be NULL: the address that answered, after redirects */
    size_t final_cap;
    CioKeep *keep;                      /* 1.2.4p: NULL = one connection a request ("Connection: close") as before */
    int shared;                         /* 1.2.4r: the server's one connection, shared by the app's threads (not keep) */
    int *reused;                        /* 1.2.4r: out, may be NULL: it went over an open connection */
    int gzip;                           /* 1.2.5: 1 = ask for the body gzipped (lists: text); data() gets it unpacked */
    uint64_t *wire;                     /* 1.2.5: out, may be NULL: the body's bytes as they came, when it was gzipped (else 0) */
    const char *method;                 /* 1.2.7: NULL = GET; else "POST"... with body (body_len bytes, may be none) */
    const void *body;
    size_t body_len;
    const char *headers;                /* 1.2.7: more header lines, each with its "\r\n" (NULL = none) */
    CioJar *jar;                        /* 1.2.4z: NULL = no cookies (as before); else sent and kept */
} CioRequest;

#define CIO_ERR_GZIP (-1011)            /* the gzipped body could not be unpacked: ask again without gzip */
int  cio_available(void);
void cio_init(void);                    /* once, at start-up (curl_global_init) */
/* Returns 0 when the body ended (or data() stopped it), or a negative error. status = HTTP status
 * (0 if none arrived); err gets a short English description of a failure. */
int  cio_get(const CioRequest *rq, int *status, char *err, size_t errsz);
/* 0.6.0: the receive buffer the last connection got from the system, in bytes (0 = unknown) */
int  cio_last_rcvbuf(void);
/* 0.6.0 (diagnosis): how long the last connect took in ms (about one round trip), and the receive buffer the
 * system gave ("512 KB", or "512 KB refused (105), using 256 KB"): returned once, then "" until it changes */
int  cio_last_connect_ms(void);
int  cio_last_connect_tries(void);   /* 1.5.1: sockets the last connect took (2, 3: the first stayed silent) */
const char *cio_rcvbuf_note(void);
/* 1.2.4f: the TLS suite of the last https connection ("" none / not yet) */
const char *cio_last_suite(void);

#endif
