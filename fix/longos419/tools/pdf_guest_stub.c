/* pdf_guest_stub.c - freestanding compile check for the P1 PDF parser.
   No UI, no app is embedded in P1: this TU only proves that
   user/pdfparse.inc compiles under the exact B-1 guest flags
   (--target=x86_64-unknown-none-elf -ffreestanding -mcmodel=large
   -mno-sse/-sse2/-mmx) and that pdf_open / pdf_page_text codegen cleanly
   there. The real viewer (user/pdfview.c, P2) includes the same .inc with
   the kernel's memcpy/memset. build.py compiles this file with -c only;
   it is never linked or embedded. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef int i32;
typedef long long i64;
typedef unsigned char bool;
#define true 1
#define false 0
extern void *memcpy(void *, const void *, unsigned long);
extern void *memset(void *, int, unsigned long);
#define PDF_MEMCPY memcpy
#define PDF_MEMSET memset
#include "../user/pdfparse.inc"

/* Called by no one in P1; exists so the whole parser TU is codegen'd
   under the guest flags (pdf_open pulls in xref/ObjStm/inflate;
   pdf_page_text pulls in ToUnicode + the content interpreter). */
int pdf_guest_probe(const u8 *data, u32 len, u8 *arena, u32 arena_len,
                    u8 *out, u32 cap, u32 *outlen) {
    pdf_doc_t doc;
    int rc = pdf_open(&doc, data, len, arena, arena_len);
    if (rc != PDF_OK) return rc;
    u32 nf = 0, no = 0, nfr = 0;
    pdf_xref_counts(&doc, &nf, &no, &nfr);
    if (pdf_page_count(&doc) == 0) return PDF_ERR_PAGE;
    pdf_page_stats_t st;
    return pdf_page_text(&doc, 0, out, cap, outlen, &st);
}
