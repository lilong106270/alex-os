/* urlutil.c — o214: pure URL/site/origin helpers (no kernel deps). */
#include "urlutil.h"

static u32 u_strlen(const char *s){ u32 n=0; while(s && s[n]) n++; return n; }
static void u_copy(char *d, const char *s, u32 cap){
    if(!d || cap==0) return; u32 i=0;
    while(i+1<cap && s && s[i]){ d[i]=s[i]; i++; }
    d[i]=0;
}
static bool u_eq(const char *a, const char *b){
    if(!a || !b) return false;
    u32 i=0; while(a[i] && b[i]){ if(a[i]!=b[i]) return false; i++; }
    return a[i]==0 && b[i]==0;
}
static void u_lower(char *s){ for(u32 i=0; s[i]; i++) if(s[i]>='A' && s[i]<='Z') s[i]=(char)(s[i]-'A'+'a'); }
static bool u_is_digit(char c){ return c>='0' && c<='9'; }

u16 url_default_port(const char *scheme){
    if(u_eq(scheme,"https") || u_eq(scheme,"wss")) return 443;
    return 80; /* http, ws, h2c */
}

bool url_parse(const char *url, url_parts_t *out){
    if(!url || !out) return false;
    out->ok=false; out->scheme[0]=0; out->host[0]=0; out->port=0; out->path[0]=0;
    /* scheme: up to ':' */
    u32 i=0;
    while(url[i] && url[i]!=':' && i<15){ out->scheme[i]=url[i]; i++; }
    if(!url[i] || url[i]!=':') return false;
    out->scheme[i]=0; u_lower(out->scheme);
    if(!u_eq(out->scheme,"http") && !u_eq(out->scheme,"https") &&
       !u_eq(out->scheme,"h2c") && !u_eq(out->scheme,"ws") && !u_eq(out->scheme,"wss"))
        return false;
    if(url[i+1]!='/' || url[i+2]!='/') return false;
    const char *p = url + i + 3;
    /* strip userinfo */
    const char *at = 0, *q = p;
    while(*q && *q!='/'){ if(*q=='@') at=q; q++; }
    if(at) p = at + 1;
    /* host: [v6] or up to ':' or '/' */
    u32 h=0;
    if(*p=='['){
        p++;
        while(*p && *p!=']' && h<255){ out->host[h++]=*p++; }
        if(*p==']') p++;
    } else {
        while(*p && *p!=':' && *p!='/' && h<255){ out->host[h++]=*p++; }
    }
    out->host[h]=0; u_lower(out->host);
    if(!h) return false;
    /* port */
    u32 port = url_default_port(out->scheme);
    if(*p==':'){
        p++; u32 v=0; bool any=false;
        while(u_is_digit(*p)){ v = v*10 + (u32)(*p-'0'); any=true; p++; }
        if(any && v>0 && v<65536) port = v;
    }
    out->port = (u16)port;
    /* path */
    if(*p=='/') u_copy(out->path, p, sizeof(out->path));
    else u_copy(out->path, "/", sizeof(out->path));
    out->ok = true;
    return true;
}

/* Registrable domain: last two labels; IP literals / single-label /
 * localhost are their own domain. No PSL — approximation, documented. */
bool url_reg_domain(const char *host, char *out, u32 cap){
    if(!host || !out || cap==0) return false;
    out[0]=0;
    u32 len = u_strlen(host);
    if(!len) return false;
    /* IPv4 literal: digits and dots only */
    bool ipv4 = true;
    for(u32 i=0;i<len;i++) if(!u_is_digit(host[i]) && host[i]!='.'){ ipv4=false; break; }
    if(ipv4 || host[0]==':'){ u_copy(out, host, cap); return true; }
    /* count dots; last two labels */
    int last=-1, prev=-1;
    for(int i=(int)len-1;i>=0;i--){
        if(host[i]=='.'){
            if(last<0) last=i;
            else { prev=i; break; }
        }
    }
    if(last<0){ u_copy(out, host, cap); return true; }   /* single label */
    if(prev<0){ u_copy(out, host, cap); return true; }   /* two labels already */
    u_copy(out, host + prev + 1, cap);
    return true;
}

bool url_site(const char *url, char *out, u32 cap){
    url_parts_t p;
    if(!url_parse(url, &p) || !out || cap==0) return false;
    char dom[256];
    if(!url_reg_domain(p.host, dom, sizeof(dom))) return false;
    u32 i=0;
    const char *s = p.scheme;
    while(*s && i+1<cap){ out[i++]=*s++; }
    const char *sep = "://";
    while(*sep && i+1<cap){ out[i++]=*sep++; }
    s = dom;
    while(*s && i+1<cap){ out[i++]=*s++; }
    out[i]=0;
    return true;
}

bool url_same_origin(const char *a, const char *b){
    url_parts_t pa, pb;
    if(!url_parse(a, &pa) || !url_parse(b, &pb)) return false;
    return u_eq(pa.scheme, pb.scheme) && u_eq(pa.host, pb.host) && pa.port==pb.port;
}

bool url_same_site(const char *a, const char *b){
    char sa[280], sb[280];
    if(!url_site(a, sa, sizeof(sa)) || !url_site(b, sb, sizeof(sb))) return false;
    return u_eq(sa, sb);
}
