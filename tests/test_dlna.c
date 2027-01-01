/* 1.2.14: the home network's media servers (src/dlna.c): the parsing (the rest: run_jsweb_test.py) */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dlna.h"
static const char D[] = "<root><URLBase>http://10.0.0.1:80/x/</URLBase><device><friendlyName>NAS</friendlyName><serviceList><service><serviceType>urn:schemas-upnp-org:service:ContentDirectory:2</serviceType><controlURL>cd</controlURL></service></serviceList></device></root>";
static const char R[] = "<e:Envelope><NumberReturned>4</NumberReturned><TotalMatches> 9 </TotalMatches><Result>&lt;DIDL-Lite&gt;&lt;item id=&quot;1&quot;&gt;&lt;dc:title&gt;A &amp;amp; B &amp;#199;&lt;/dc:title&gt;&lt;upnp:class&gt;object.item.videoItem.videoBroadcast&lt;/upnp:class&gt;&lt;res protocolInfo=&quot;http-get:*:video/mpeg:*&quot;&gt;http://h/1&lt;/res&gt;&lt;/item&gt;"
    "&lt;item id=&quot;2&quot;&gt;&lt;dc:title&gt;Foto&lt;/dc:title&gt;&lt;upnp:class&gt;object.item.imageItem&lt;/upnp:class&gt;&lt;res protocolInfo=&quot;http-get:*:image/jpeg:*&quot;&gt;http://h/2&lt;/res&gt;&lt;/item&gt;"
    "&lt;container id=&quot;3&quot; childCount=&quot;0&quot;&gt;&lt;dc:title&gt;K&lt;/dc:title&gt;&lt;/container&gt;&lt;item id='4'&gt;&lt;dc:title&gt;S&lt;/dc:title&gt;&lt;upnp:class&gt;object.item.audioItem&lt;/upnp:class&gt;&lt;res protocolInfo='http-get:*:audio/mpeg:*' duration='0:03:05'&gt;http://h/4.mp3&lt;/res&gt;&lt;/item&gt;&lt;/DIDL-Lite&gt;</Result></e:Envelope>";
int main(void)
{
    char o[IPTV_URL_MAX], id[400], ctl[600], body[4096];
    DlnaServer s;
    DlnaItem *it = malloc(sizeof *it * 10);
    int a, b;
    assert(dlna_location("HTTP/1.1 200 OK\r\nLOCATION:http://1.2.3.4:5/d.xml\r\n", 49, o, sizeof o) && !strcmp(o, "http://1.2.3.4:5/d.xml"));
    assert(!dlna_location("NOTIFY\r\nLocation: ftp://x/yyyyyyy\r\n", 35, o, sizeof o));
    assert(dlna_server(D, strlen(D), "http://q/", &s) && s.ver == 2 && !strcmp(s.name, "NAS") && !strcmp(s.ctl, "http://10.0.0.1:80/x/cd"));
    char *x = strdup(R);
    int n = dlna_items(x, strlen(x), "http://h/", it, 10, &a, &b);
    assert(n == 3 && a == 4 && b == 9 && !strcmp(it[0].title, "A & B \xC3\x87") && it[0].live && it[1].dir && !strcmp(it[1].id, "3") && it[2].dur_s == 185 && !strcmp(it[2].url, "http://h/4.mp3"));
    free(x);
    assert(dlna_pack(o, sizeof o, 100, 1, "a:b%c \xC3\x87/1$2", "http://h:8/c?d") && dlna_unpack(o, &a, &b, id, sizeof id, ctl, sizeof ctl) && a == 100 && b == 1 && !strcmp(id, "a:b%c \xC3\x87/1$2") && !strcmp(ctl, "http://h:8/c?d"));
    assert(!dlna_unpack("dlna:1:2:", &a, &b, id, sizeof id, ctl, sizeof ctl) && !dlna_unpack("dlna:1:2:%4:", &a, &b, id, sizeof id, ctl, sizeof ctl) && !dlna_pack(o, 20, 0, 1, "aaaaaaaaaaa", "http://h"));
    assert(dlna_browse("a<b&c", 5, 1, body, sizeof body) && strstr(body, "<ObjectID>a&lt;b&amp;c</ObjectID>") && strstr(body, "<StartingIndex>5<"));
    for (size_t k = 0; k < sizeof R; k++) {                  /* cut anywhere */
        char *z = malloc(k + 1);
        memcpy(z, R, k); z[k] = 0;
        dlna_items(z, k, "http://h/", it, 10, &a, &b);
        memcpy(z, R, k);
        if (k < sizeof D) { memcpy(z, D, k); dlna_server(z, k, "http://q/", &s); dlna_location(z, k, o, sizeof o); }
        free(z);
    }
    free(it);
    puts("all dlna tests passed");
    return 0;
}
