/* Host unit test for urlutil.c (o214). Pure C, no kernel deps.
 * Compile: cc -I src tools/test_urlutil_host.c src/urlutil.c -o /tmp/test_urlutil_host
 * Oracle: Python urllib for origin/site semantics + hand cases. */
#include <stdio.h>
#include <string.h>
#include "urlutil.h"

static int fails = 0;
#define CK(cond, label) do { \
    if (!(cond)) { printf("FAIL %s\n", label); fails++; } \
    else { printf("ok %s\n", label); } } while (0)

int main(void){
    url_parts_t p;
    char out[300];

    CK(url_parse("http://10.0.2.2:21401/echo", &p) && p.ok
       && !strcmp(p.scheme,"http") && !strcmp(p.host,"10.0.2.2")
       && p.port==21401 && !strcmp(p.path,"/echo"), "parse http ip:port");
    CK(url_parse("https://EXAMPLE.com/a", &p) && p.port==443
       && !strcmp(p.host,"example.com"), "parse https default port + lowercase");
    CK(url_parse("http://a.b.c.com/", &p) && p.port==80, "parse http default port");
    CK(url_parse("h2c://x.local:80/y", &p) && p.port==80, "parse h2c");
    CK(!url_parse("ftp://x/y", &p), "reject ftp");
    CK(!url_parse("about:blank", &p), "reject about:");
    CK(url_parse("http://u:p@h.example.com:8080/p?q=1", &p)
       && !strcmp(p.host,"h.example.com") && p.port==8080, "parse userinfo strip");

    CK(url_reg_domain("www.example.co.uk", out, sizeof(out)) && !strcmp(out,"co.uk"),
       "reg domain last-two-labels approx (co.uk)");
    CK(url_reg_domain("a.b.example.com", out, sizeof(out)) && !strcmp(out,"example.com"),
       "reg domain example.com");
    CK(url_reg_domain("10.0.2.2", out, sizeof(out)) && !strcmp(out,"10.0.2.2"), "reg domain ip");
    CK(url_reg_domain("localhost", out, sizeof(out)) && !strcmp(out,"localhost"), "reg domain localhost");
    CK(url_reg_domain("example.com", out, sizeof(out)) && !strcmp(out,"example.com"), "reg domain two labels");

    CK(url_site("http://www.example.com:8080/x", out, sizeof(out)) && !strcmp(out,"http://example.com"),
       "site strips port + www");
    CK(url_site("https://10.0.2.2:21403/a", out, sizeof(out)) && !strcmp(out,"https://10.0.2.2"),
       "site ip https");

    CK(url_same_origin("http://a.com/x","http://a.com:80/y"), "origin default port equal");
    CK(!url_same_origin("http://a.com/x","https://a.com/y"), "origin scheme differs");
    CK(!url_same_origin("http://a.com:81/x","http://a.com/y"), "origin port differs");
    CK(url_same_site("http://www.example.com/a","https://api.example.com/b") == 0,
       "site scheme differs");
    CK(url_same_site("http://a.example.com/x","http://b.example.com/y"), "site same reg domain");
    CK(!url_same_site("http://a.example.com/x","http://a.other.com/y"), "site different reg domain");
    CK(url_same_site("http://10.0.2.2:21401/a","http://10.0.2.2:21402/b"), "site ip ignores port");
    CK(url_same_origin("http://10.0.2.2:21401/a","http://10.0.2.2:21401/b"), "origin ip same port");

    printf(fails ? "URLUTIL HOST: %d FAILURES\n" : "URLUTIL HOST: ALL PASS\n", fails);
    return fails ? 1 : 0;
}
