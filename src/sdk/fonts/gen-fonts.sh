#!/bin/sh
# Generate shared C font headers into $1 (default: build/sdk/include).
# Sources:
#   - src/mackerel-linux/lib/fonts/font_{6x10,6x11,7x14,8x16}.c
#   - src/sdk/fonts/X6x13.c (public domain 6x13 fixed font)
set -e
REPO="${REPO:-$(cd "$(dirname "$0")/../../.." && pwd)}"
OUT="${1:-$REPO/build/sdk/include}"
KFONT="$REPO/src/mackerel-linux/lib/fonts"
mkdir -p "$OUT"

awk 'BEGIN{print "static const unsigned char font6x11[] = {"}
     /^\t0x[0-9a-f][0-9a-f],/{print $1}
     END{print "};"}' "$KFONT/font_6x11.c" > "$OUT/font6x11.h"

awk 'BEGIN{print "static const unsigned char font6x13[] = {"}
     /_X6x13_bits\[\]/{on=1; next}
     on && /^};/{on=0}
     on && /^0x[0-9a-f][0-9a-f][0-9a-f][0-9a-f],/{ if (n >= 32*13 && n < 127*13) print "0x" substr($1,3,2) ","; n++ }
     END{print "};"}' "$REPO/src/sdk/fonts/X6x13.c" > "$OUT/font6x13.h"

for f in 6x10 7x14 8x16; do
  h=${f#*x}
  awk -v h=$h -v f=$f 'BEGIN{print "static const unsigned char font" f "[] = {"}
       /^\t0x[0-9a-fA-F][0-9a-fA-F],/{ if (n >= 32*h && n < 127*h) print $1; n++ }
       END{print "};"}' "$KFONT/font_$f.c" > "$OUT/font$f.h"
done
