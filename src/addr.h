#ifndef ADDR_H
#define ADDR_H
/* 1.2.14: "Open an address": an address typed by the user, without making a playlist of it: what it is (from the address
 * itself, else from the first bytes the server sends), the last ones opened and the bookmarks (addresses.txt). No Vita
 * calls here: tests/test_addr.c. */
#include <stddef.h>
#include "iptv.h"

#define ADDR_RECENT_MAX 30
#define ADDR_MARK_MAX 100
typedef struct { char name[IPTV_NAME_MAX], url[IPTV_URL_MAX]; } AddrItem;
typedef struct { AddrItem recent[ADDR_RECENT_MAX], mark[ADDR_MARK_MAX]; int nrecent, nmark; } AddrBook;

/* what was typed after a ready "https://": blanks go, "https://http://x" is http://x, a scheme alone is "" */
void addr_fix(char *u);
/* a whole address of what was typed ("site.com" -> https://site.com, "192.168.1.5:8080" -> http://...); 0 = it is none */
int  addr_full(const char *in, char *out, size_t cap);
/* its name in the lists: the host and the path, never the user, the password or the query */
void addr_name(const char *url, char *out, size_t cap);
enum { ADDR_ASK = 0, ADDR_STREAM, ADDR_M3U, ADDR_WEB, ADDR_XTREAM, ADDR_ARCHIVE, ADDR_FILE };
int  addr_kind_url(const char *url);                       /* ADDR_ASK: the server must be asked */
int  addr_kind_data(const unsigned char *b, size_t n, int *film);   /* the first bytes: STREAM (film: a file), M3U, WEB */

int  addr_parse(const char *text, AddrBook *b);            /* "R<tab>name<tab>address" / "M<tab>..." lines */
char *addr_format(const AddrBook *b);                      /* (the caller frees it) */
void addr_recent(AddrBook *b, const char *name, const char *url);   /* on top; an address once */
int  addr_mark(AddrBook *b, const char *name, const char *url);     /* 1 added, 0 there already (the name changes), -1 full */
int  addr_marked(const AddrBook *b, const char *url);      /* its place, -1 */
void addr_remove(AddrBook *b, int mark, int i);
#endif
