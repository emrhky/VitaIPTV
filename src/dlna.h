#ifndef DLNA_H
#define DLNA_H
/* 1.2.14: media servers of the home network (DLNA / UPnP: a modem with a USB disk, a NAS, a TV box): found with SSDP,
 * read with the ContentDirectory service's Browse. Only reads; the parsing is tested on a PC (tests/test_dlna.c). */
#include <stddef.h>
#include "iptv.h"

#define DLNA_SERVERS 16
#define DLNA_PAGE 100
typedef struct { char name[IPTV_NAME_MAX], ctl[IPTV_URL_MAX], icon[IPTV_URL_MAX]; int ver; } DlnaServer;   /* ctl: the service's address */
typedef struct { int dir, live, dur_s; char id[320], title[IPTV_NAME_MAX], url[IPTV_URL_MAX], img[IPTV_URL_MAX]; } DlnaItem;

/* asks the network for `ms` milliseconds: the addresses of the servers' descriptions (each once). -1: no socket */
int  dlna_find(char (*loc)[256], int max, int ms, int (*stop)(void *), void *ctx);
int  dlna_location(const char *answer, size_t len, char *out, size_t cap);   /* one SSDP answer's LOCATION */
int  dlna_server(const char *xml, size_t len, const char *loc, DlnaServer *out);   /* 1 = it has a ContentDirectory */
int  dlna_browse(const char *id, int start, int ver, char *body, size_t cap);      /* the request; 0 = the id is too long */
int  dlna_items(char *xml, size_t len, const char *base, DlnaItem *out, int max, int *returned, int *total);   /* (xml is changed) */
/* a folder as a row's address "dlna:START:VER:ID:CTL" and back */
int  dlna_pack(char *out, size_t cap, int start, int ver, const char *id, const char *ctl);
int  dlna_unpack(const char *in, int *start, int *ver, char *id, size_t icap, char *ctl, size_t ccap);
#endif
