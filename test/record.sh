#!/bin/bash
# Records the demo of the original video, performed in a nested session.
#   test/record.sh out.mp4
cd "$(dirname "$(readlink -f "$0")")/.."
export LIQUID_TEST=1 LIQUID_LOG=$PWD/build/nested-record.log
SIG=$(test/start.sh headless) || exit 1
. test/lib.sh
D() { H dispatch "$1" >/dev/null; }
FRAMES=$(mktemp -d "$PWD/build/frames.XXXX")
trap 'H dispatch "hl.dsp.exit()" >/dev/null; rm -rf "$FRAMES"' EXIT
put() { E "hl.dispatch(hl.dsp.window.resize({x=$4,y=$5,relative=false,window=\"class:$1\"})) hl.dispatch(hl.dsp.window.move({x=$2,y=$3,relative=false,window=\"class:$1\"}))" >/dev/null; }
ease() { # x0 y0 x1 y1 seconds
  python3 -I -c '
import sys
a=[float(v) for v in sys.argv[1:]]; n=max(2,int(a[4]*60))
for i in range(n+1):
    t=i/n; t=t*t*(3-2*t)
    print(round(a[0]+(a[2]-a[0])*t), round(a[1]+(a[3]-a[1])*t))' "$@" | while read -r x y; do mv_ "$x" "$y"; sleep 0.010; done
}
mv_ 2000 900; D 'hl.dsp.focus({monitor="TEST"})'; D 'hl.dsp.focus({workspace="2"})'
printf '# January newsletter\n\n  [x] Thank everyone for a good year\n  [ ] The new studio, with photos\n  [ ] Five books for the winter\n  [ ] Open evening, 21 January\n  [ ] Ask for replies\n  [ ] Keep it to one page\n' >build/notes.md
WL=$(wl)
H dismissnotify >/dev/null
( i=0; while [[ -d $FRAMES && ! -e $FRAMES/stop ]]; do
    WAYLAND_DISPLAY=$WL grim -c -o TEST -t jpeg -q 92 "$FRAMES/$(date +%s%N).jpg" 2>/dev/null; done ) &
REC=$!
win "foot -a editor -o main.font=monospace:size=12 bash -c 'less -R +1 $PWD/src/model.hpp'" 0.5; put editor 1200 170 900 640; sleep .5
win "foot -a notes -o main.font=monospace:size=13 bash -c 'less $PWD/build/notes.md'" 0.5; put notes 2330 230 480 380; sleep .5
win "foot -a stats -o main.font=monospace:size=12 bash -c 'cal; read'" 0.5; put stats 2490 750 460 270; sleep .9
ease 2100 900 2500 215 .5; E 'hl.plugin.testkit.mods(65)' >/dev/null; btn true; ease 2500 215 2330 215 1.0; sleep .5; ease 2330 215 2285 205 .5; sleep .3; btn false; sleep .9
ease 2285 205 2650 735 .5; btn true; ease 2650 735 2280 865 1.0; sleep .4; ease 2280 865 2280 838 .4; sleep .3; btn false; E 'hl.plugin.testkit.mods(0)' >/dev/null; sleep 1.0
ease 2280 838 2104 500 .5; sleep .3; btn true; ease 2104 500 1850 500 .8; ease 1850 500 2220 500 1.0; btn false; sleep .5
ease 2220 500 1600 155 .5; btn true; ease 1600 155 1760 230 .7; ease 1760 230 1640 130 .7; btn false; sleep .5
for c in notes stats editor; do D "hl.dsp.focus({window=\"class:$c\"})"; sleep .7; done
D 'hl.dsp.window.move({workspace="special:minimized",follow=false,window="class:editor"})'; sleep 1
D 'hl.dsp.window.move({workspace="2",follow=false,window="class:editor"})'; sleep 1.2
touch "$FRAMES/stop"; wait $REC
clients; H liquid
# Frames are taken as fast as they come, so each keeps its own duration.
( cd "$FRAMES"; prev=; for f in *.jpg; do t=${f%.jpg}; [[ -n $prev ]] && echo "duration $(python3 -I -c "print(($t-$prev)/1e9)")"; echo "file '$FRAMES/$f'"; prev=$t; done >list )
echo "frames: $(ls "$FRAMES"/*.jpg | wc -l)"
ffmpeg -v error -y -f concat -safe 0 -i "$FRAMES/list" -vf "fps=30,format=yuv420p" -c:v libx264 -crf 18 -preset veryfast "$1"
