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
/* GPU accel 2026-11-21 build bfe74fd2 (5,851,136 B): slots re-derived by marker search (CABND 0x590e90/RVA 0x593090, FONT 0x590f10/RVA 0x593110; .data VA 0x593000 rawptr 0x590e00 delta 0x2200). cabnd.h was left at the JIT values 0x590c90/0x590d10 (claimed update never landed); install o177 caught it 11/17. build.py only asserts marker presence, never the offset. */
/* Dev-platform N2 2026-11-21 build 4dd76f28 (5,864,448 B; native mmap/munmap/mprotect 46-48 + mmapq embed): slots re-derived by marker search on the linked EFI, each pattern exactly 1 hit -- CABND fileoff 0x594290 / RVA 0x596090, FONT fileoff 0x594310 / RVA 0x596110 (.data VA 0x596000, rawptr 0x594200, delta 0x1E00). */
/* Dev-platform N1 2026-11-21 build fd82ed92 (5,853,184 B; api_query case 28 + apiq embed): slots re-derived by marker search on the linked EFI, each pattern exactly 1 hit -- CABND fileoff 0x591690 / RVA 0x593090, FONT fileoff 0x591710 / RVA 0x593110 (.data VA 0x593000, rawptr 0x591600, delta 0x1A00; RVAs unchanged from the GPU build, file offsets +0x800 with the rawptr). */
/* Dev-platform N3 2026-11-21 build 2ea5092a (5,877,248 B; native sockets 60-68 + sockq embed + G11 fd bound): slots re-derived by marker search on the linked EFI, each pattern exactly 1 hit -- CABND fileoff 0x597490 / RVA 0x599090, FONT fileoff 0x597510 / RVA 0x599110 (.data VA 0x599000, rawptr 0x597400, delta 0x1C00). */
/* Dev-platform N4 2026-11-21 build f8ac7ca0 (5,891,584 B; native canvas + extended GUI events 80-84 + guiq embed): slots re-derived by marker search on the linked EFI, each pattern exactly 1 hit -- CABND fileoff 0x59ac90 / RVA 0x59d090, FONT fileoff 0x59ad10 / RVA 0x59d110 (.data VA 0x59d000, rawptr 0x59ac00, delta 0x2400). */
#define CABND_SIG_OFF   0x0066f5c0u        /* composite-stall hunt 2026-11-29: re-derived by marker search on build 214a0a1d (6,766,592 B), exactly 1 hit in .data; RVA 0x6711c0 unchanged (.data VA 0x671000, rawptr 0x66f400, delta 0x1C00); prior streaming-G5 fileoff 0x66f3c0 stale by +0x200 (sbx encode overflow-degrade retry). Prior: streaming-G5 2026-11-29: re-derived by marker search on the G5 build (6,766,080 B), exactly 1 hit in .data; RVA 0x6711c0 (.data VA 0x671000, rawptr 0x66f200, delta 0x1E00); prior G3-leg2 fileoff 0x66cdc0 stale by +0x2600 (G5 presentation engine + yuv2rgb into the kernel). */        /* streaming-G3 leg2 2026-11-29: re-derived by marker search on build 6957f34d (6,756,352 B), exactly 1 hit; RVA 0x66f1c0 (.data VA 0x66f000, rawptr 0x66cc00, delta 0x2400); prior G2 fileoff 0x662dc0 stale by +0xA000 (aacdec + glue into the kernel). */        /* streaming-G2 2026-11-29: re-derived by marker search on build 155fed0e (6,715,392 B), exactly 1 hit; RVA 0x6641c0 (.data VA 0x664000, rawptr 0x662c00, delta 0x1A00); prior G4 fileoff 0x5cffc0 stale by +0x92E00 (dav1d vendored into the kernel). */        /* streaming-G4 2026-11-29: re-derived by marker search on build 571732cf (6,113,792 B), exactly 1 hit; RVA 0x5d21c0 (.data VA 0x5d2000, rawptr 0x5cfe00, delta 0x2200); prior getrandom fileoff 0x5c77c0 stale by +0x8800 (fmp4.c into the kernel + jsdom MSE section growth). */        /* getrandom-csprng 2026-11-28: re-derived by marker search on build e9685b83 (6,078,976 B), exactly 1 hit; RVA 0x5c91c0 (.data VA 0x5c9000, rawptr 0x5c7600, delta 0x1A00); prior o228 fileoff 0x5c69c0 stale by +0xE00 (rng.c DRBG growth). */        /* o120perm 2026-11-28: re-derived by marker search on build 1099e622 (6,065,152 B), exactly 1 hit; RVA 0x5c61c0 (.data VA 0x5c6000, rawptr 0x5c4c00, delta 0x1400); prior o225 fileoff 0x5c3dc0/RVA 0x5c51c0 stale by +0x1000 (LX permission-cluster growth pushed .data a page). */        /* o225-lx-recv-timeout 2026-11-27: re-derived by marker search on build 3f9a4d47 (6,061,056 B), exactly 1 hit; RVA 0x5c51c0 (.data VA 0x5c5000, rawptr 0x5c3c00, delta 0x1900); prior o224 fileoff 0x5c31c0/RVA 0x5c41c0 stale by +0xC00 fileoff / +0x1000 VA (recv-wait growth pushed .data a page). */
#define CABND_SIG_OFF_OLD_597490 0x00597490u        /* signature slot file offset - marker search, exactly 1 hit (JS JIT: re-derived 2026-11-21 build ba009583 (5,850,624 B, kernel QuickJS -O2): CABND marker fileoff 0x590c90 / RVA 0x593090, FONT fileoff 0x590d10 / RVA 0x593110 (.data VA 0x593000, rawptr 0x590c00); old 0x5fd090/0x5fd110 stale by -O2 shrink, see below. B-1: layout shift, re-derived 2026-11-20 build 71c9763e (6,253,056 B), 64-zero+0xA5 marker at 0x5f2e90; .data rawptr moved +0xA00 to 0x5f2e00 so the file offset moved with it while RVA stays 0x5f4090. o200 pump-race: 0x5f2490, build cb57b4ce (6,250,496 B). NOTE: build/cur.map + build/BOOTX64.map are STALE - never derive from them; only the fresh EFI's own section headers + marker search count. Re-derived 2026-11-20 for LX Stage 5 build a4277c6f (6,294,528 B): CABND marker fileoff 0x5fd090 / RVA 0x5fe090, FONT fileoff 0x5fd110 / RVA 0x5fe110 (.data VA 0x5fe000, rawptr 0x5fd000, delta 0x1000); the 0x5fbc90/0x5fbd10 values were stale by 0x1400 (LX growth) and install would have read the wrong 64 bytes. */
#define CABND_SLOT_RVA  0x6711c0u          /* streaming-G5: follows the file offset */          /* streaming-G3 leg2: follows the file offset */          /* streaming-G2: follows the file offset */          /* streaming-G4: follows the file offset */          /* getrandom-csprng: follows the file offset */          /* o120perm: +0x1000 with the file offset (same .data page shift) */          /* slot RVA in this build (0x140000000 base) - fresh PE .data arithmetic, see CABND_SIG_OFF note */
/* o177: second signature slot, same recipe, for the CJK font file
 * (tools/cabnd.py embed2, 0x5A marker, font_sig_slot in cabnd_res.c).
 * FONT_SIG_OFF is pinned from the link map after the first build
 * that contains font_sig_slot; build.py asserts the marker on
 * every build. Placeholder until then (font_seed fails closed). */
#define FONT_SIG_OFF   0x0066f640u        /* composite-stall hunt 2026-11-29: marker search on build 214a0a1d, exactly 1 hit in .data adjacent (+0x80) to CABND; RVA 0x671240 unchanged (same .data arithmetic as CABND). Prior: streaming-G5 2026-11-29: marker search on the G5 build; the .data hit adjacent (+0x80) to CABND (a second 64-zero+0x5A pattern at 0x5fa8c6 sits in .rdata and is not the slot); RVA 0x671240 (same .data arithmetic as CABND). */        /* streaming-G3 leg2 2026-11-29: marker search on build 6957f34d, exactly 1 hit; RVA 0x66f240 (same .data arithmetic as CABND). */        /* streaming-G2 2026-11-29: marker search on build 155fed0e, exactly 1 hit; RVA 0x664240 (same .data arithmetic as CABND). */        /* streaming-G4 2026-11-29: marker search on build 571732cf, exactly 1 hit; RVA 0x5d2240 (same .data arithmetic as CABND). */        /* getrandom-csprng 2026-11-28: marker search on build e9685b83, exactly 1 hit; RVA 0x5c9240 (same .data arithmetic as CABND). */        /* o120perm 2026-11-28: marker search on build 1099e622, exactly 1 hit; RVA 0x5c6240 (same .data arithmetic as CABND); prior o225 fileoff 0x5c3e40 stale by +0x1000. */        /* o225-lx-recv-timeout 2026-11-27: marker search on build 3f9a4d47, exactly 1 hit; RVA 0x5c5240 (same .data arithmetic as CABND); prior o224 fileoff 0x5c3240 stale by +0xC00. */
#define FONT_SIG_OFF_OLD_597510 0x00597510u        /* font slot file offset - marker search (JS JIT: re-derived 2026-11-21 build ba009583, 64-zero+0x5A marker at 0x590d10, exactly 1 hit; RVA 0x593110. B-1: re-derived 2026-11-20 build 71c9763e, 64-zero+0x5A marker at 0x5f2f10, exactly 1 hit; RVA unchanged at 0x5f4110. o200 pump-race: 0x5f2510, build cb57b4ce) */
#define FONT_SLOT_RVA  0x671240u          /* streaming-G5: follows the file offset */          /* streaming-G3 leg2: follows the file offset */          /* streaming-G2: follows the file offset */          /* streaming-G4: follows the file offset */          /* getrandom-csprng: follows the file offset */          /* o120perm: +0x1000 with the file offset */
#endif
