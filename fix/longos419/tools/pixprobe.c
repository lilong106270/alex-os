/* pixprobe - P6b step 6b diagnostic: which gdk-pixbuf formats are
 * registered in this environment, and can a PNG actually load? */
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdio.h>

static const unsigned char PNG1x1[] = {
  0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,
  0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,0x08,0x02,0x00,0x00,0x00,0x90,0x77,0x53,
  0xde,0x00,0x00,0x00,0x0c,0x49,0x44,0x41,0x54,0x08,0xd7,0x63,0xf8,0xff,0xff,0xff,
  0x00,0x05,0x00,0x01,0xff,0x00,0x0f,0xd5,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,
  0xae,0x42,0x60,0x82
};

/* layout of the opaque GdkPixbufFormat in gdk-pixbuf 2.42 (diag only) */
typedef struct { char* prefix; char* mask; int relevance; } Pat;
typedef struct { char* name; Pat* signature; char* domain; } FmtHdr;

int main(void){
  const char* cp = "/usr/lib/x86_64-linux-gnu/gdk-pixbuf-2.0/2.10.0/loaders.cache";
  FILE* cf = fopen(cp, "rb");
  printf("PIXPROBE CACHE %s\n", cf ? "readable" : "MISSING");
  if(cf) fclose(cf);
  printf("PIXPROBE ENV %s\n", g_getenv("GDK_PIXBUF_MODULE_FILE") ? g_getenv("GDK_PIXBUF_MODULE_FILE") : "(unset)");
  fflush(stdout);
  GSList* fmts = gdk_pixbuf_get_formats();
  int n = 0;
  for(GSList* l = fmts; l; l = l->next){
    GdkPixbufFormat* f = l->data;
    printf("PIXPROBE FMT %s\n", gdk_pixbuf_format_get_name(f));
    n++;
  }
  printf("PIXPROBE NFORMATS %d\n", n);
  for(GSList* l = fmts; l; l = l->next){
    GdkPixbufFormat* f = l->data; FmtHdr* fh = (FmtHdr*)f;
    printf("PIXPROBE SIG %s", gdk_pixbuf_format_get_name(f));
    if(fh->signature){
      for(int p = 0; fh->signature[p].prefix && p < 3; p++){
        printf(" [");
        for(int i = 0; fh->signature[p].prefix[i] && i < 10; i++)
          printf("%02x", (unsigned char)fh->signature[p].prefix[i]);
        printf(" r%d]", fh->signature[p].relevance);
      }
    }
    printf("\n"); fflush(stdout);
  }
  for(GSList* l = fmts; l; l = l->next){
    GdkPixbufFormat* f = l->data;
    FmtHdr* fh = (FmtHdr*)f;
    if(!strcmp(gdk_pixbuf_format_get_name(f), "png") && fh->signature){
      printf("PIXPROBE PNGSIG");
      for(int i = 0; fh->signature[0].prefix[i] && i < 16; i++)
        printf(" %02x", (unsigned char)fh->signature[0].prefix[i]);
      fflush(stdout);
      printf(" MASK");
      if(fh->signature[0].mask) for(int i = 0; fh->signature[0].mask[i] && i < 16; i++)
        printf(" %c", fh->signature[0].mask[i]);
      else printf(" (null)");
      printf(" REL %d\n", fh->signature[0].relevance);
      fflush(stdout);
    }
  }
  fflush(stdout);
  GError* err = 0;
  GdkPixbuf* pb = gdk_pixbuf_new_from_data(PNG1x1, GDK_COLORSPACE_RGB, 1, 8, 1, 1, 4, 0, 0);
  (void)pb;
  FILE* f = fopen("/p1.png", "wb");
  if(f){ fwrite(PNG1x1, 1, sizeof PNG1x1, f); fclose(f); }
  GdkPixbuf* pb2 = gdk_pixbuf_new_from_file("/p1.png", &err);
  if(pb2) printf("PIXPROBE PNG LOAD OK w=%d h=%d\n", gdk_pixbuf_get_width(pb2), gdk_pixbuf_get_height(pb2));
  else printf("PIXPROBE PNG LOAD FAIL %s\n", err ? err->message : "?");
  fflush(stdout);
  /* read the file back raw: are the bytes on disk what we wrote? */
  unsigned char back[16]; int nb = 0;
  FILE* rf = fopen("/p1.png", "rb");
  if(rf){ nb = (int)fread(back, 1, 16, rf); fclose(rf); }
  printf("PIXPROBE READBACK n=%d %02x %02x %02x %02x %02x %02x %02x %02x\n", nb,
         back[0], back[1], back[2], back[3], back[4], back[5], back[6], back[7]);
  fflush(stdout);
  /* user-space memcpy fidelity (glibc ifunc vector variants under lx) */
  {
    static const unsigned char pat[8192] = {0}; (void)pat;
    unsigned char* srcb = malloc(8192); unsigned char* dstb = malloc(8192 + 8);
    for(int i = 0; i < 8192; i++) srcb[i] = (unsigned char)(i * 37 + 11);
    int bad = 0;
    const int sizes[] = {8, 16, 32, 67, 100, 256, 1024, 4096, 8192};
    for(unsigned si = 0; si < sizeof(sizes)/sizeof(int); si++){
      for(int al = 0; al < 4; al++){
        memset(dstb, 0xEE, 8192 + 8);
        memcpy(dstb + al, srcb, sizes[si]);
        if(memcmp(dstb + al, srcb, sizes[si])){ bad++; printf("PIXPROBE MEMCPY BAD size=%d al=%d\n", sizes[si], al); }
      }
    }
    printf("PIXPROBE MEMCPY %s\n", bad ? "FAIL" : "OK"); fflush(stdout);
  }
  /* loader API, sniffing path */
  GError* e2 = 0;
  GdkPixbufLoader* ld = gdk_pixbuf_loader_new();
  gboolean wok = gdk_pixbuf_loader_write(ld, PNG1x1, sizeof PNG1x1, &e2);
  gboolean cok = gdk_pixbuf_loader_close(ld, &e2);
  GdkPixbuf* pb3 = gdk_pixbuf_loader_get_pixbuf(ld);
  printf("PIXPROBE LOADER SNIFF write=%d close=%d pixbuf=%s err=%s\n", wok, cok,
         pb3 ? "yes" : "no", e2 ? e2->message : "-");
  fflush(stdout);
  /* loader API, explicit type: skips sniffing entirely */
  GError* e3 = 0;
  GdkPixbufLoader* ld2 = gdk_pixbuf_loader_new_with_type("png", &e3);
  gboolean wok2 = ld2 && gdk_pixbuf_loader_write(ld2, PNG1x1, sizeof PNG1x1, &e3);
  gboolean cok2 = ld2 && gdk_pixbuf_loader_close(ld2, &e3);
  GdkPixbuf* pb4 = ld2 ? gdk_pixbuf_loader_get_pixbuf(ld2) : 0;
  printf("PIXPROBE LOADER TYPED write=%d close=%d pixbuf=%s err=%s\n", wok2, cok2,
         pb4 ? "yes" : "no", e3 ? e3->message : "-");
  fflush(stdout);
  return 0;
}
