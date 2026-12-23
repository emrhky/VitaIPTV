#ifndef SYSCOOKIE_H
#define SYSCOOKIE_H
/* 1.2.6: the web page type's cookies (curlio's jar) on the Vita's own HTTP too, where it stands in for the app's
 * (its socket could not connect; the stream analysis). A request with cookies does not follow a redirect by itself:
 * the system would send them on to the other site; it is then asked once more without them. */
#include <psp2/net/http.h>
#include "curlio.h"

/* before sceHttpSendRequest */
static inline void sysck_send(int req, CioJar *jar, const char *url)
{
    char v[4096];
    if (jar && cio_jar_for_url(jar, url, v, sizeof v) >= 0 && v[0]) sceHttpAddRequestHeader(req, "Cookie", v, SCE_HTTP_HEADER_ADD);
}

/* after the answer: its Set-Cookie lines kept. 1 = a redirect: ask again without cookies */
static inline int sysck_keep(int req, CioJar *jar, const char *url, int status)
{
    char *h = NULL;
    unsigned int n = 0;
    if (!jar) return 0;
    if (sceHttpGetAllResponseHeaders(req, &h, &n) >= 0 && h && n) cio_jar_take(jar, url, h, n);
    return status >= 300 && status < 400;
}
#endif
