#!/bin/sh
# Regenerates components/muse/fonts/muse_font_cjk_tc_16.c
# (CONFIG_MUSE_CJK_FONT_TC_SUBSET): the same GNU Unifont 16x16 bitmaps and
# symbol name (muse_font_cjk_16) as gen_cjk_font.sh, but only CJK punctuation,
# kana, fullwidth forms and Big5's 5401 frequently used hanzi. About a fifth
# of the full font, so on boards whose rodata runs from PSRAM (StickS3) the
# avatar clips still have room to play. Needs curl, python3 and npx.
set -eu

VERSION=16.0.04
HERE="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$HERE/components/muse/fonts/muse_font_cjk_tc_16.c"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

SHA256=0e3981ab552231b5a2a870f2b61741903a4bf25c23ef5aeb05fdced1b3c7af4d
curl -fsSL -o "$TMP/unifont.otf" \
    "https://unifoundry.com/pub/unifont/unifont-$VERSION/font-builds/unifont-$VERSION.otf"
echo "$SHA256  $TMP/unifont.otf" | shasum -a 256 -c - >/dev/null
# Big5 level 1 (0xA440-0xC67E): the frequently used hanzi.
HANZI=$(python3 -c '
cps = set()
for hi in range(0xA4, 0xC7):
    for lo in list(range(0x40, 0x7F)) + list(range(0xA1, 0xFF)):
        try:
            c = ord(bytes([hi, lo]).decode("big5"))
        except UnicodeDecodeError:
            continue
        if 0x4E00 <= c <= 0x9FFF:
            cps.add(c)
print(",".join(hex(c) for c in sorted(cps)))')
npx -y lv_font_conv@1.5.3 --font "$TMP/unifont.otf" --size 16 --bpp 1 \
    --format lvgl --lv-font-name muse_font_cjk_16 --no-compress \
    -r 0x3000-0x30FF -r 0xFF00-0xFFEF -r "$HANZI" -o "$TMP/font.c"
sed -e 's|#include "lvgl/lvgl.h"|#include "lvgl.h"|' -e "s|$TMP/||g" "$TMP/font.c" > "$OUT"
echo "wrote $OUT"
