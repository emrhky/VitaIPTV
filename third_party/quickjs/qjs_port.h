/* VitaIPTV: put before every QuickJS source (-include): its settings for a system without threads of its own (the
 * engine runs in one thread of the app, nothing is shared). The sources themselves are unchanged (v0.18.0). */
#ifndef QJS_PORT_H
#define QJS_PORT_H
#ifndef __DJGPP
#define __DJGPP 1           /* QuickJS' own name for "no pthreads, no atomics, gettimeofday as the clock" */
#endif
#include <stdint.h>
#include <inttypes.h>
#ifndef PRId64
#define PRId64 "lld"
#endif
#ifndef PRIu64
#define PRIu64 "llu"
#endif
#ifndef PRIx64
#define PRIx64 "llx"
#endif
#ifndef __linux__
#define NO_TM_GMTOFF 1      /* newlib's struct tm has no tm_gmtoff */
#endif
#endif
