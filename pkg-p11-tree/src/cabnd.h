#ifndef CABND_H
#define CABND_H
/* /CA.BND bundle transport inside the kernel image (P10).
 *
 * The TLS root store bundle (framed DER list: 3-byte BE length ||
 * DER, repeated - see tools/cabnd.py, the single generator shared
 * by tools/make_ext2_root.py and tools/make_uefi_disk.py) travels
 * inside the BOOTX64.EFI file itself:
 *
 *   [ PE image ][ bundle bytes ][ BE64 bundle_len ]
 *
 * The trailer is appended by the image producer at disk-build time.
 * A detached Ed25519 signature OF THE BUNDLE (RFC 8032, LongOS
 * release key, private half in tools/release_key.pem, host-side
 * only) is embedded at file offset CABND_SIG_OFF, produced by
 * tools/cabnd.py. The slot is DERIVED, not reserved in slack (this
 * image's file layout is dense - there is no guaranteed zero page
 * outside section data): the signature occupies the 64 zero bytes
 * the linker leaves in the dedicated arrays of src/cabnd_res.c
 * (cabnd_sig_slot / font_sig_slot, 64 zero bytes + a 0xA5 / 0x5A
 * tail, in .data) - a global in install.c reading g_selfimg +
 * CABND_SIG_OFF / FONT_SIG_OFF and a host tool writing the same
 * file offsets must agree, and both are pinned to the link map.
 * Slot offsets (re-derive on ANY layout shift -- a stale offset is
 * silent until install runs, because tools/build.py only asserts the
 * marker is PRESENT, not where it is; the P10 value 0x528e90 was
 * already stale in every P11 build, o177 vec had the marker at
 * 0x552c90). Derive from the link map (build_map discipline) and
 * cross-check by the marker byte search on the linked EFI; the two
 * methods must agree exactly:
 *   slot RVA from build/cur.map (cabnd_sig_slot / font_sig_slot);
 *   file offset = section rawptr + (slot RVA - section VA).
 * (The old "slot RVA = pubkey RVA + 32" claim does NOT hold: the
 * pubkey lives in .rdata, the slots in .data. Do not use it.)
 * Consumers verify the signature before trusting the bundle:
 *   - src/install.c  cabnd_seed()      (install-time seeding)
 *   - src/efi_main.c try_capture_cabnd() (diagnostic mirror only)
 *
 * The bundle is always located as an offset/length relative to the
 * captured self image (g_selfimg/g_selfimg_size in selfimg.h),
 * never by reading a file from a volume: after boot the kernel has
 * no driver for the boot device, and on dual-disk machines the boot
 * ESP is not the running system's volume (o166 lesson). */
#define CABND_SIG_OFF   0x005a4690u        /* signature slot file offset - map RVA 0x5a6090, marker+section-header agree (o193 final: diagnostics stripped, +0x200 from 0x5a4490) */
#define CABND_SLOT_RVA  0x5a6090u          /* slot RVA in this build (0x140000000 base) */
/* o177: second signature slot, same recipe, for the CJK font file
 * (tools/cabnd.py embed2, 0x5A marker, font_sig_slot in cabnd_res.c).
 * FONT_SIG_OFF is pinned from the link map after the first build
 * that contains font_sig_slot; build.py asserts the marker on
 * every build. Placeholder until then (font_seed fails closed). */
#define FONT_SIG_OFF   0x005a4710u        /* font slot file offset - map RVA 0x5a6110, marker+section-header agree (o193 final: diagnostics stripped, +0x200 from 0x5a4510) */
#define FONT_SLOT_RVA  0x5a6110u
#endif
