#!/bin/bash
# Render presets with libmilkdrop3 and with projectM (reference) and build a side-by-side sheet.
# usage: compare.sh out.png frame preset...
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
N="$(cd "$HERE/.." && pwd)"
DEPS="$(cd "$N/../../.." && pwd)/Claude Enviroment/deps/prefix"
[ -d "$DEPS" ] || DEPS="/mnt/STORE/REA/WINAMP/Claude Enviroment/deps/prefix"
OUT="$1"; FRAME="$2"; shift 2
T=$(mktemp -d)
if [ ! -x /tmp/md3_pm_ref ] || [ "$HERE/pm_ref.c" -nt /tmp/md3_pm_ref ]; then
  gcc -O2 -I"$DEPS/include" "$HERE/pm_ref.c" -o /tmp/md3_pm_ref -L"$DEPS/lib" -lprojectM-4 -lEGL -lm \
      -Wl,-rpath,"$DEPS/lib" || exit 1
fi
i=0
for p in "$@"; do
  printf '%s\n' "$p" > "$T/list.txt"
  LD_LIBRARY_PATH="$N/build" "$N/build/md3_render_test" -w 640 -h 360 -list "$T/list.txt" -n $((FRAME+1)) \
      -o "$T/md3_$i" -shot "$FRAME" ${MD3_ARGS:-} > "$T/md3_$i.log" 2>&1
  /tmp/md3_pm_ref "$p" "$T/pm_$i" 640 360 "$FRAME" > "$T/pm_$i.log" 2>&1
  i=$((i+1))
done
python3 - "$T" "$OUT" "$FRAME" "$@" <<'EOF'
import sys, os
from PIL import Image, ImageDraw
T, out, frame, presets = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4:]
rows = []
for i, p in enumerate(presets):
    a = os.path.join(T, 'md3_%d_%05d.ppm' % (i, frame))
    b = os.path.join(T, 'pm_%d_%05d.ppm' % (i, frame))
    row = Image.new('RGB', (1280, 380), (40, 40, 40))
    for k, f in enumerate((a, b)):
        if os.path.exists(f):
            row.paste(Image.open(f), (k * 640, 20))
    d = ImageDraw.Draw(row)
    d.text((6, 4), 'libmilkdrop3: ' + os.path.basename(p)[:70], fill=(255, 255, 0))
    d.text((646, 4), 'projectM 4.1.8 (reference)', fill=(0, 255, 255))
    rows.append(row)
sheet = Image.new('RGB', (1280, 380 * len(rows)))
for i, r in enumerate(rows):
    sheet.paste(r, (0, i * 380))
sheet.save(out)
print('sheet', out, len(rows))
EOF
rm -rf "$T"
