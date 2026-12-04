#!/bin/bash
# Build the full Stage 4 LX renderer (/tmp/sbxrend): the real browser
# renderer (browser_rend.c + jsdom.c + QuickJS + fonts + img) plus the
# LX shims, musl static. -DSBX_LX selects the pixel-present branch
# in sbx_encode_content; -DIMG_HOST makes img.c use malloc/free.
# Sources come from the shadow tree (symlinks to src/, shim headers
# win); lx_shim.c + main_full.c live in tools/sbx-lx/.
#
# Streaming stack (fix26, merged from the host copy's build_full_ext.sh
# split — one canonical script so the source list lives in exactly one
# place; the split was a field expedient during the fix26 seal and is
# how this list went stale in the first place): since G4/G5, src/jsdom.c
# references the streaming stack (fmp4 / av1dec / aacdec_glue / yuv2rgb
# + the vendored dav1d), which the shadow-tree link line below predates.
# Those units are compiled here as extra objects with musl-gcc (real
# musl headers + the port's dav1dinc/config.h only), mirroring the
# source list in tools/build.py, and globbed into the link. dav1d's
# aligned-alloc port is port_align.c (user-space equivalent of
# src/dav1d_shim.c's two functions).
set -e
ROOT=~/workspace/longos-419/fix/longos419
SHADOW="$ROOT/tools/sbx-lx/build"
LX="$ROOT/tools/sbx-lx"
# refresh the shadow tree (cheap; picks up any new/changed src files)
"$LX/setup_shadow.sh" > /dev/null

# --- streaming-stack extra objects (dav1d 51 + glue 5 + port_align) ---
S="$ROOT/src"
EXTRA=/tmp/sbxextra
rm -rf "$EXTRA"; mkdir -p "$EXTRA" "$EXTRA/inc"
cp "$S/dav1dinc/config.h" "$S/dav1dinc/vcs_version.h" "$EXTRA/inc/"
DF="-O2 -DNDEBUG -I$EXTRA/inc -I$S -I$S/dav1d -I$S/dav1d/include -I$S/dav1d/src"
for f in cdf cpu ctx data decode dequant_tables getbits intra_edge itx_1d lf_mask lib log mem msac obu pal picture qm ref refmvs scan tables thread_task warpmv wedge; do
  musl-gcc $DF -c "$S/dav1d/src/$f.c" -o "$EXTRA/dav1d_$f.o"
done
for f in cdef_apply_tmpl cdef_tmpl fg_apply_tmpl filmgrain_tmpl ipred_prepare_tmpl ipred_tmpl itx_tmpl lf_apply_tmpl loopfilter_tmpl looprestoration_tmpl lr_apply_tmpl mc_tmpl recon_tmpl; do
  for bd in 8 16; do
    musl-gcc $DF -DBITDEPTH=$bd -c "$S/dav1d/src/$f.c" -o "$EXTRA/dav1d_${f}_${bd}.o"
  done
done
for f in av1dec yuv2rgb fmp4 aacdec aacdec_glue; do
  musl-gcc $DF -c "$S/$f.c" -o "$EXTRA/$f.o"
done
musl-gcc -O2 -c "$LX/port_align.c" -o "$EXTRA/port_align.o"
echo "streaming-stack ext objects: $(ls "$EXTRA"/*.o | wc -l)"

musl-gcc -static -O2 -DSBX_LX -DIMG_HOST \
  -DCONFIG_VERSION='"2024-01-13"' -DCONFIG_BIGNUM \
  -I "$SHADOW" \
  -o /tmp/sbxrend \
  "$LX/main_full.c" "$LX/lx_shim.c" "$LX/lx_fetch.c" "$LX/lx_media.c" "$LX/lx_audio.c" \
  "$SHADOW/browser_rend.c" "$SHADOW/browser_util.c" "$SHADOW/jsdom.c" \
  "$SHADOW/quickjs.c" "$SHADOW/libbf.c" "$SHADOW/libregexp.c" \
  "$SHADOW/libunicode.c" "$SHADOW/cutils.c" \
  "$SHADOW/ttf.c" "$SHADOW/fontm.c" "$SHADOW/img.c" \
  "$SHADOW/sbx_ipc.c" "$SHADOW/sha256.c" "$SHADOW/urlutil.c" "$SHADOW/wav.c" \
  "$EXTRA"/*.o -lm
ls -la /tmp/sbxrend
