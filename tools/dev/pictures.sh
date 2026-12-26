#!/bin/bash
# Takes the pictures of the README in running systems, as docs/pictures/*.jpg (needs build/demo.iso, see tools/dev/demo.py): pictures.sh [NAME…]
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R" || exit 1; export ISO=demo.iso OUT=$R/build/dev/pictures TAIL=3 LIMIT=100; mkdir -p "$OUT" docs/pictures
D="cp /system/share/demo/* ~/Documents/ && cp /system/share/demo/* ~/Downloads/"          # a terminal is open: copy the documents, start something, leave
declare -A S
S[forge]="type $D && editor ~/Documents/orbits.py & exit\n; sleep 3; key super+up; sleep 1; click 27 51; sleep 0.5; key f5; sleep 2.5; move 1000 640; sleep 0.3; shot forge.png"
S[veil]="type $D && browser ~/Downloads/Night-Sky.html & exit\n; sleep 3.5; shot veil.png"
S[office]="type $D && writer ~/Documents/Lake-Report.html & sleep 2.5 && sheets ~/Documents/Expedition.xlsx & exit\n; sleep 5.5; key super+right; sleep 1; key alt+tab; sleep 0.6; key super+left; sleep 1.2; shot office.png"
S[launcher]="type exit\n; sleep 1; key alt+f4; sleep 1; key super; sleep 1.2; shot launcher.png"
S[installer]="type installer & exit\n; sleep 2; click 950 614; sleep 1; click 950 614; sleep 1; click 950 614; sleep 1; click 977 211; sleep 0.8; type a long passphrase\t; type a long passphrase; sleep 0.6; shot installer.png"
S[settings]="type settings wallpaper & exit\n; sleep 2; shot settings.png"
S[themes]="type settings themes & exit\n; sleep 2; shot themes.png"
T="key alt+f4; sleep 0.6; key alt+f4; sleep 0.6"                                    # Settings and Welcome are closed again
look() { echo "type $D && settings themes & exit\n; sleep 2.5; click $1; sleep 1.5; $T; key super+enter; sleep 1; type $2 & exit\n; sleep 3; shot $3.png"; }
S[look1]=$(look "722 245" "files ~/Documents" look1); S[look2]=$(look "487 435" "terminal -e top" look2); S[look3]=$(look "487 620" "calendar" look3); S[look4]=$(look "953 620" "images ~/Documents/planet.png" look4)
S[desktop]="type $D && files ~/Documents & exit\n; sleep 2.5; key alt+tab; sleep 0.4; key alt+f4; sleep 0.6; drag 500 130 300 100; sleep 0.4; key super+enter; sleep 1; type clear && vfetch\n; sleep 1; drag 1049 636 940 432; sleep 0.5; drag 500 138 770 436; sleep 0.6; move 1180 700; sleep 0.5; shot desktop.png"
S[monitor]="type monitor & exit\n; sleep 4; shot monitor.png"
[ $# = 0 ] && set -- "${!S[@]}"; a=(); for n in "$@"; do a+=("512 --cpu max,model-id=x86-64 --disk $OUT/disk-$n.img" "${S[$n]}"); [ -e "$OUT/disk-$n.img" ] || truncate -s 32G "$OUT/disk-$n.img"; done
tools/dev/live.sh "${a[@]}"
python3 - "$@" <<'PY'
import sys, pathlib
from PIL import Image
for n in sys.argv[1:]:
    p = pathlib.Path("build/dev/pictures") / f"{n}.png"
    if p.exists() and not n.startswith("look"): Image.open(p).convert("RGB").save(f"docs/pictures/{n}.jpg", quality=90, subsampling=0, optimize=True, progressive=True)
looks = [pathlib.Path(f"build/dev/pictures/look{i}.png") for i in (1, 2, 3, 4)]
if all(p.exists() for p in looks):                                                # four themes on one picture
    w, h, g = 640, 400, 8; m = Image.new("RGB", (2 * w + g, 2 * h + g), (255, 255, 255))
    for i, p in enumerate(looks): m.paste(Image.open(p).convert("RGB").resize((w, h), Image.LANCZOS), (i % 2 * (w + g), i // 2 * (h + g)))
    m.save("docs/pictures/looks.jpg", quality=90, subsampling=0, optimize=True, progressive=True)
PY
ls -la docs/pictures
