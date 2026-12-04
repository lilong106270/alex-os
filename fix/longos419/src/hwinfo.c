#include "hwinfo.h"
#include "serial.h"
#include "cpuinfo.h"
#include "memory.h"
#include "pci.h"
#include "block.h"
#include "virtio_gpu.h"
#include "sdhci.h"
#include "acpi.h"

extern u32 acpi_cpu_count(void); /* acpi.c, declared at use sites tree-wide */

/* ---------------- snapshot ---------------- */
typedef struct {
    u8 bus, dev, func;
    u16 vendor, device;
    u8 class_code, subclass, prog_if, revision;
    u64 bar0, bar5;
    bool bar0_io, bar5_io;
} hw_pci_t;

#define HW_PCI_MAX 128
static hw_pci_t hw_pci[HW_PCI_MAX];
static u32 hw_npci;
static u32 hw_gop_w, hw_gop_h;
static u64 hw_free_pg;   /* pmm free pages at collect time (snapshot) */
static bool hw_done;

static u32 rd32_at(u64 base, u32 off) { return *(volatile u32 *)(uptr)(base + off); }
static u16 rd16_at(u64 base, u32 off) { return *(volatile u16 *)(uptr)(base + off); }

void hwinfo_collect(u32 gop_w, u32 gop_h) {
    hw_gop_w = gop_w; hw_gop_h = gop_h;
    hw_free_pg = pmm_free_pages();
    hw_npci = pci_count();
    if (hw_npci > HW_PCI_MAX) hw_npci = HW_PCI_MAX;
    for (u32 i = 0; i < hw_npci; i++) {
        const pci_device_t *p = pci_device(i);
        hw_pci_t *e = &hw_pci[i];
        e->bus = p->bus; e->dev = p->dev; e->func = p->func;
        e->vendor = p->vendor; e->device = p->device;
        e->class_code = p->class_code; e->subclass = p->subclass;
        e->prog_if = p->prog_if; e->revision = p->revision;
        e->bar0 = p->bars[0]; e->bar0_io = p->bar_is_io[0];
        e->bar5 = p->bars[5]; e->bar5_io = p->bar_is_io[5];
    }
    hw_done = true;
    hwinfo_dump_serial();
}

u32 hwinfo_pci_count(void) { return hw_npci; }

/* ---------------- formatting ---------------- */
static u32 ap_str(char *b, u32 n, const char *s) { while (*s) b[n++] = *s++; b[n] = 0; return n; }
static u32 ap_dec(char *b, u32 n, u64 v) {
    char t[20]; u32 k = 0;
    if (!v) t[k++] = '0';
    while (v) { t[k++] = (char)('0' + (v % 10)); v /= 10; }
    while (k) b[n++] = t[--k];
    b[n] = 0; return n;
}
static u32 ap_hex(char *b, u32 n, u64 v, u32 digits) {
    static const char *H = "0123456789abcdef";
    for (int i = (int)digits - 1; i >= 0; i--) b[n++] = H[(v >> (i * 4)) & 15];
    b[n] = 0; return n;
}
static void line(const char *b) { serial_text(b); serial_text("\r\n"); }

/* ---------------- storage kinds ---------------- */
/* kind ids: 0=ide 1=ahci 2=nvme 3=sdhci */
static int kind_of(const hw_pci_t *e) {
    if (e->class_code == 0x01 && e->subclass == 0x01) return 0;
    if (e->class_code == 0x01 && e->subclass == 0x06) return 1;
    if (e->class_code == 0x01 && e->subclass == 0x08) return 2;
    if (e->class_code == 0x08 && e->subclass == 0x05) return 3;
    return -1;
}
static const char *kind_name(int k) {
    return k == 0 ? "ide" : k == 1 ? "ahci" : k == 2 ? "nvme" : "sdhci";
}

static void dump_storage_kind(int kind) {
    char b[256]; u32 n = 0;
    const hw_pci_t *f = 0;
    for (u32 i = 0; i < hw_npci; i++) if (kind_of(&hw_pci[i]) == kind) { f = &hw_pci[i]; break; }
    n = ap_str(b, n, "[HW] storage "); n = ap_str(b, n, kind_name(kind));
    if (!f) { n = ap_str(b, n, " absent"); line(b); return; }
    n = ap_str(b, n, " present ");
    n = ap_hex(b, n, f->bus, 2); b[n++] = ':'; n = ap_hex(b, n, f->dev, 2);
    b[n++] = '.'; n = ap_dec(b, n, f->func); b[n] = 0;
    n = ap_str(b, n, " "); n = ap_hex(b, n, f->vendor, 4); b[n++] = ':'; n = ap_hex(b, n, f->device, 4); b[n] = 0;
    if (kind == 1 && f->bar5 && !f->bar5_io) {          /* AHCI VS at ABAR+0x08 */
        u32 vs = rd32_at(f->bar5, 0x08);
        /* vs==0 means the device does not report a version (QEMU's
           ich9-ahci leaves VS unimplemented - monitor xp reads 0 at
           the device while CAP is valid); record na, never invent. */
        if (!vs) { n = ap_str(b, n, " ver=na raw="); n = ap_hex(b, n, vs, 8); }
        else {
            n = ap_str(b, n, " ver="); n = ap_dec(b, n, (vs >> 16) & 0xff);
            b[n++] = '.'; n = ap_dec(b, n, (vs >> 8) & 0xff);
            b[n++] = '.'; n = ap_dec(b, n, vs & 0xff);
            n = ap_str(b, n, " raw="); n = ap_hex(b, n, vs, 8);
        }
    } else if (kind == 2 && f->bar0 && !f->bar0_io) {   /* NVMe VS at BAR0+0x08 */
        u32 vs = rd32_at(f->bar0, 0x08);
        if (!vs) { n = ap_str(b, n, " ver=na raw="); n = ap_hex(b, n, vs, 8); }
        else {
            n = ap_str(b, n, " ver="); n = ap_dec(b, n, (vs >> 16) & 0xffff);
            b[n++] = '.'; n = ap_dec(b, n, (vs >> 8) & 0xff);
            b[n++] = '.'; n = ap_dec(b, n, vs & 0xff);
            n = ap_str(b, n, " raw="); n = ap_hex(b, n, vs, 8);
        }
    } else if (kind == 3 && f->bar0 && !f->bar0_io) {   /* SDHCI version at BAR0+0xFE */
        static const char *spec[8] = { "1.0", "2.0", "3.0", "4.0", "4.1", "5.0", "5.1", "6.0" };
        u16 v = rd16_at(f->bar0, 0xFE);
        n = ap_str(b, n, " spec=");
        n = ap_str(b, n, (v & 0xff) < 8 ? spec[v & 0xff] : "?");
        n = ap_str(b, n, " raw="); n = ap_hex(b, n, v, 4);
    }
    line(b);
}

/* ---------------- dump ---------------- */
void hwinfo_dump_serial(void) {
    char b[320]; u32 n;
    if (!hw_done) { line("[HW] not collected"); return; }
    line("[HW] begin");
    /* CPU */
    n = 0;
    n = ap_str(b, n, "[HW] cpu vendor="); n = ap_str(b, n, cpu_vendor());
    n = ap_str(b, n, " brand="); n = ap_str(b, n, cpu_brand());
    n = ap_str(b, n, " family="); n = ap_dec(b, n, cpu_family());
    n = ap_str(b, n, " model="); n = ap_dec(b, n, cpu_model());
    n = ap_str(b, n, " stepping="); n = ap_dec(b, n, cpu_stepping());
    n = ap_str(b, n, " cores="); n = ap_dec(b, n, acpi_cpu_count());
    line(b);
    n = 0;
    n = ap_str(b, n, "[HW] cpu phys_bits=");
    if (cpu_phys_bits()) n = ap_dec(b, n, cpu_phys_bits()); else n = ap_str(b, n, "na");
    n = ap_str(b, n, " virt_bits=");
    if (cpu_virt_bits()) n = ap_dec(b, n, cpu_virt_bits()); else n = ap_str(b, n, "na");
    n = ap_str(b, n, " features="); n = ap_str(b, n, cpu_features());
    line(b);
    /* memory: span = top of the EFI map, usable = conventional pages */
    n = 0;
    n = ap_str(b, n, "[HW] mem span_mib="); n = ap_dec(b, n, (pmm_total_pages() * 4096ULL) >> 20);
    n = ap_str(b, n, " usable_mib="); n = ap_dec(b, n, (pmm_usable_pages() * 4096ULL) >> 20);
    n = ap_str(b, n, " free_mib="); n = ap_dec(b, n, (hw_free_pg * 4096ULL) >> 20);
    n = ap_str(b, n, " regions="); n = ap_dec(b, n, mem_usable_regions());
    line(b);
    /* PCI: the unified device list (the Wi-Fi self-report 8086:095a
       style entries are folded in here by class 02) */
    n = 0; n = ap_str(b, n, "[HW] pci count="); n = ap_dec(b, n, hw_npci); line(b);
    for (u32 i = 0; i < hw_npci; i++) {
        const hw_pci_t *e = &hw_pci[i];
        n = 0;
        n = ap_str(b, n, "[HW] pci ");
        n = ap_hex(b, n, e->bus, 2); b[n++] = ':'; n = ap_hex(b, n, e->dev, 2);
        b[n++] = '.'; n = ap_dec(b, n, e->func); b[n] = 0;
        n = ap_str(b, n, " "); n = ap_hex(b, n, e->vendor, 4);
        b[n++] = ':'; n = ap_hex(b, n, e->device, 4); b[n] = 0;
        n = ap_str(b, n, " class="); n = ap_hex(b, n, e->class_code, 2);
        b[n++] = '/'; n = ap_hex(b, n, e->subclass, 2);
        b[n++] = '/'; n = ap_hex(b, n, e->prog_if, 2); b[n] = 0;
        n = ap_str(b, n, " rev="); n = ap_hex(b, n, e->revision, 2);
        line(b);
    }
    /* storage: controllers by kind first (present-with-version vs
       absent is a first-class distinction - the eMMC precedent),
       then the block devices that actually materialised */
    for (int k = 0; k < 4; k++) dump_storage_kind(k);
    {
        u32 nctrl = 0;
        for (u32 i = 0; i < hw_npci; i++) if (kind_of(&hw_pci[i]) >= 0) nctrl++;
        for (u32 i = 0; i < block_count(); i++) {
            const block_device_t *d = block_get(i);
            if (!d) continue;
            n = 0;
            n = ap_str(b, n, "[HW] disk "); n = ap_dec(b, n, i);
            n = ap_str(b, n, " blocks="); n = ap_dec(b, n, d->block_count);
            n = ap_str(b, n, " block_size="); n = ap_dec(b, n, d->block_size);
            n = ap_str(b, n, " mib="); n = ap_dec(b, n, (d->block_count * (u64)d->block_size) >> 20);
            line(b);
        }
        n = 0;
        n = ap_str(b, n, "[HW] storage controllers="); n = ap_dec(b, n, nctrl);
        n = ap_str(b, n, " disks="); n = ap_dec(b, n, block_count());
        if (nctrl && !block_count()) n = ap_str(b, n, " (controllers present, no disks attached)");
        line(b);
    }
    /* display / render node */
    n = 0;
    n = ap_str(b, n, "[HW] gpu gop=");
    if (hw_gop_w && hw_gop_h) {
        n = ap_dec(b, n, hw_gop_w); b[n++] = 'x'; n = ap_dec(b, n, hw_gop_h); b[n] = 0;
    } else n = ap_str(b, n, "none");
    n = ap_str(b, n, " virtio_gpu="); n = ap_dec(b, n, virtio_gpu_present() ? 1 : 0);
    n = ap_str(b, n, " virgl="); n = ap_dec(b, n, virtio_gpu_virgl() ? 1 : 0);
    line(b);
    line("[HW] end");
}

/* ---------------- real-hardware probe report ----------------
 * On-screen diagnostics for machines with no serial cable: the ush
 * `hwprobe` command prints this text on the display (and serial).
 * Sections: SDHCI init trace per controller (from sdhci.c's passive
 * records), keyboard three-stage counters (LONGOS_DIAG_INPUT builds),
 * and a scan of the ACPI AML tables for touchpad/controller _HIDs. */
static char probe_buf[8192];

static const char *sd_fail_name(u32 f) {
    switch (f) {
        case 0: return "OK-registered";
        case 1: return "SKIP-claimed";
        case 2: return "FAIL-bar0";
        case 3: return "FAIL-nobaseclk";
        case 4: return "FAIL-nocard";
        case 5: return "FAIL-clock400";
        case 6: return "FAIL-novolts";
        case 7: return "FAIL-init-preid";
        case 8: return "FAIL-init-postid";
        case 9: return "FAIL-registry";
    }
    return "FAIL-?";
}

/* AML _HID byte patterns: vendor HIDs are stored as plain strings in
 * AML; PNP0C50 (I2C-HID) may also appear EISA-compressed. */
typedef struct { const char *pat; u32 plen; const char *label; u32 hits; u32 tmask; } aml_pat_t;
static aml_pat_t aml_pats[] = {
    { "ATML",     4, "ATML (Atmel maXTouch)",      0, 0 },
    { "ELAN",     4, "ELAN (Elan touchpad)",       0, 0 },
    { "808622C1", 8, "808622C1 (DesignWare I2C)",  0, 0 },
    { "80860F14", 8, "80860F14 (SDHCI ACPI)",      0, 0 },
    { "PNP0C50",  7, "PNP0C50 (I2C-HID)",          0, 0 },
    { "\x41\xf0\x50\x0c", 4, "PNP0C50 EISA form",   0, 0 },
};
#define AML_NPAT (sizeof(aml_pats) / sizeof(aml_pats[0]))

static void aml_scan(void) {
    for (u32 p = 0; p < AML_NPAT; p++) { aml_pats[p].hits = 0; aml_pats[p].tmask = 0; }
    u32 nt = acpi_aml_table_count();
    for (u32 t = 0; t < nt && t < 16; t++) {
        u32 len = 0;
        const u8 *tab = acpi_aml_table(t, &len);
        if (!tab || len < 36) continue;
        for (u32 p = 0; p < AML_NPAT; p++) {
            const u8 *pat = (const u8 *)aml_pats[p].pat;
            u32 pl = aml_pats[p].plen;
            if (pl > len) continue;
            for (u32 i = 0; i + pl <= len; i++) {
                u32 k = 0;
                while (k < pl && tab[i + k] == pat[k]) k++;
                if (k == pl) { aml_pats[p].hits++; aml_pats[p].tmask |= (1u << t); }
            }
        }
    }
}

const char *hwinfo_probe_text(void) {
    char *b = probe_buf;
    u32 n = 0;
    /* --- SDHCI init trace --- */
    n = ap_str(b, n, "--- hwprobe: SDHCI init trace ---\n");
    u32 nc = sdhci_diag_count();
    if (!nc) n = ap_str(b, n, "sd: no class 08/05 controller was offered to the driver\n");
    for (u32 i = 0; i < nc; i++) {
        const sdhci_diag_t *g = sdhci_diag_get(i);
        if (!g) continue;
        n = ap_str(b, n, "sd#"); n = ap_dec(b, n, i);
        n = ap_str(b, n, " ");
        n = ap_hex(b, n, g->bus, 2); b[n++] = ':'; n = ap_hex(b, n, g->dev, 2);
        b[n++] = '.'; n = ap_dec(b, n, g->func); b[n] = 0;
        n = ap_str(b, n, " ");
        n = ap_hex(b, n, g->vendor, 4); b[n++] = ':'; n = ap_hex(b, n, g->device, 4); b[n] = 0;
        n = ap_str(b, n, " stage="); n = ap_dec(b, n, g->stage);
        n = ap_str(b, n, "/16 out="); n = ap_str(b, n, sd_fail_name(g->fail));
        b[n++] = '\n'; b[n] = 0;
        n = ap_str(b, n, "  caps="); n = ap_hex(b, n, g->caps_lo, 8);
        n = ap_str(b, n, "/"); n = ap_hex(b, n, g->caps_hi, 8);
        n = ap_str(b, n, " base="); n = ap_dec(b, n, g->base_mhz);
        n = ap_str(b, n, "MHz ver="); n = ap_hex(b, n, g->version, 4);
        n = ap_str(b, n, " present="); n = ap_hex(b, n, g->present, 8);
        b[n++] = '\n'; b[n] = 0;
        n = ap_str(b, n, "  cmd8 ok="); n = ap_dec(b, n, g->cmd8_ok);
        n = ap_str(b, n, " r7="); n = ap_hex(b, n, g->cmd8_r7, 8);
        n = ap_str(b, n, " acmd41 rounds="); n = ap_dec(b, n, g->acmd_rounds);
        n = ap_str(b, n, " ocr="); n = ap_hex(b, n, g->acmd_ocr_last, 8);
        b[n++] = '\n'; b[n] = 0;
        n = ap_str(b, n, "  cmd1 rounds="); n = ap_dec(b, n, g->cmd1_rounds);
        if (g->fail == 0 || g->stage >= 12) {
            n = ap_str(b, n, " blocks="); n = ap_dec(b, n, g->blocks);
            n = ap_str(b, n, " type="); n = ap_str(b, n, g->mmc ? "MMC" : (g->sdhc ? "SDHC" : "SDSC"));
        }
        n = ap_str(b, n, " pwr="); n = ap_hex(b, n, g->power, 2);
        n = ap_str(b, n, " fb="); n = ap_dec(b, n, g->fb_mmc);
        n = ap_str(b, n, "/"); n = ap_dec(b, n, g->fb_cmd0);
        n = ap_str(b, n, " quirk="); n = ap_dec(b, n, g->mmc_quirk);
        n = ap_str(b, n, " lastcmd="); n = ap_dec(b, n, g->cmd_last);
        n = ap_str(b, n, " rc="); n = ap_dec(b, n, g->cmd_rc);
        n = ap_str(b, n, " nis="); n = ap_hex(b, n, g->cmd_nis, 4);
        n = ap_str(b, n, " eis="); n = ap_hex(b, n, g->cmd_eis, 4);
        b[n++] = '\n'; b[n] = 0;
        if (g->cmd1_ocr_n) {
            n = ap_str(b, n, "  cmd1 ocr:");
            for (u32 k = 0; k < g->cmd1_ocr_n; k++) {
                if (k && (k % 6) == 0) { b[n++] = '\n'; b[n] = 0; n = ap_str(b, n, "    "); }
                b[n++] = ' '; n = ap_hex(b, n, g->cmd1_ocr[k], 8);
            }
            b[n++] = '\n'; b[n] = 0;
        }
    }
    /* --- keyboard three-stage counters --- */
    n = ap_str(b, n, "--- hwprobe: keyboard counters ---\n");
#ifdef LONGOS_DIAG_INPUT
    {
        extern volatile u32 diag_irq1, diag_ps2_bytes;
        extern u32 diag_key_events(void);
        n = ap_str(b, n, "kbd irq1="); n = ap_dec(b, n, diag_irq1);
        n = ap_str(b, n, " ps2bytes="); n = ap_dec(b, n, diag_ps2_bytes);
        n = ap_str(b, n, " keyev="); n = ap_dec(b, n, diag_key_events());
        n = ap_str(b, n, " (stages: IRQ hits / bytes drained / events queued)\n");
    }
#else
    n = ap_str(b, n, "kbd counters unavailable (not a LONGOS_DIAG_INPUT build)\n");
#endif
    /* --- touchpad ACPI AML scan --- */
    n = ap_str(b, n, "--- hwprobe: touchpad ACPI scan ---\n");
    aml_scan();
    {
        u32 nt = acpi_aml_table_count();
        n = ap_str(b, n, "aml tables=");
        n = ap_dec(b, n, nt);
        for (u32 t = 0; t < nt && t < 16; t++) {
            u32 len = 0;
            const u8 *tab = acpi_aml_table(t, &len);
            n = ap_str(b, n, t == 0 ? " dsdt=" : " ssdt=");
            n = ap_dec(b, n, tab ? len : 0);
        }
        b[n++] = '\n'; b[n] = 0;
        for (u32 p = 0; p < AML_NPAT; p++) {
            n = ap_str(b, n, "hid ");
            n = ap_str(b, n, aml_pats[p].label);
            n = ap_str(b, n, " hits="); n = ap_dec(b, n, aml_pats[p].hits);
            if (aml_pats[p].hits) {
                n = ap_str(b, n, " in=");
                u32 nt2 = acpi_aml_table_count();
                for (u32 t = 0; t < nt2 && t < 16; t++)
                    if (aml_pats[p].tmask & (1u << t)) n = ap_str(b, n, t == 0 ? "dsdt " : "ssdt ");
            }
            b[n++] = '\n'; b[n] = 0;
        }
        n = ap_str(b, n, "touchpad verdict: ");
        if (aml_pats[0].hits) n = ap_str(b, n, "Atmel maXTouch (ATMLxxxx present)");
        else if (aml_pats[1].hits) n = ap_str(b, n, "Elan touchpad (ELANxxxx present)");
        else if (aml_pats[4].hits || aml_pats[5].hits) n = ap_str(b, n, "I2C-HID device (PNP0C50), vendor HID not found");
        else n = ap_str(b, n, "no touchpad HID found in AML (absence is not proof)");
        b[n++] = '\n'; b[n] = 0;
    }
    b[n] = 0;
    return probe_buf;
}

void hwinfo_probe_dump_serial(void) {
    const char *t = hwinfo_probe_text();
    char lb[192];
    while (*t) {
        u32 k = 0;
        while (t[k] && t[k] != '\n' && k < 190) { lb[k] = t[k]; k++; }
        lb[k] = 0;
        serial_text("[HWP] ");
        serial_text(lb);
        serial_text("\r\n");
        t += k + (t[k] == '\n' ? 1 : 0);
    }
}
