#!/bin/bash
# Drives real pointer drags and window actions in nested sessions and checks the
# outcome. Each part is independent and has a session of its own.
#   test/run.sh            every part, side by side
#   test/run.sh <part>     geometry | where | columns | sizes | room | full | actions | leaving | anywhere | minimize | titlebar
cd "$(dirname "$(readlink -f "$0")")/.."

if [[ $# -eq 0 ]]; then
  pids=() status=0
  for part in geometry where columns sizes room full actions leaving anywhere minimize titlebar; do
    "$0" "$part" & pids+=($!)
  done
  for pid in "${pids[@]}"; do wait "$pid" || status=1; done
  exit $status
fi

PART=$1 FAILED=0
export LIQUID_TEST=1 LIQUID_LOG=$PWD/build/nested-$PART.log
SIG=$(test/start.sh headless) || exit 1
. test/lib.sh
finish() {
  if ! H version >/dev/null 2>&1; then echo "FAIL $PART: the session crashed, see $LIQUID_LOG"; exit 1; fi
  STATE=$(tr '\0' '\n' <"/proc/$(H instances -j | jq --arg s "$SIG" '.[]|select(.instance==$s)|.pid')/environ" | sed -n 's/^XDG_STATE_HOME=//p')
  H dispatch 'hl.dsp.exit()' >/dev/null
  [[ $STATE == */liquid-state.* ]] && sleep 0.3 && rm -rf "$STATE"
  exit $FAILED
}
trap finish EXIT

state() { H liquid; }
addr() { H clients -j | jq -r --arg c "$1" '.[]|select(.class==$c)|.address'; }
cl() { H clients -j | jq -c --arg c "$1" ".[]|select(.class==\$c)|$2"; }
check() { # name, command: polls for up to 3 seconds
  local i
  for ((i = 0; i < 60; i++)); do
    if [[ $(eval "$2" 2>/dev/null) == true ]]; then echo "ok   $PART: $1"; return; fi
    sleep 0.05
  done
  echo "FAIL $PART: $1"; state; clients; FAILED=1
}
D() { H dispatch "$1" >/dev/null; }
put() { E "hl.dispatch(hl.dsp.window.resize({x=$4,y=$5,relative=false,window=\"class:$1\"})) hl.dispatch(hl.dsp.window.move({x=$2,y=$3,relative=false,window=\"class:$1\"}))" >/dev/null; }
pull() { E 'hl.plugin.testkit.mods(65)' >/dev/null; drag "$@"; E 'hl.plugin.testkit.mods(0)' >/dev/null; }
drag() { mv_ "$1" "$2"; btn true; glide "$1" "$2" "$3" "$4" 14; btn false; }
box() { state | jq -c '.groups[0].box'; }
n() { state | jq '.groups[0].windows|length'; }

mv_ 2000 500
D 'hl.dsp.focus({monitor="TEST"})'
for c in one two three; do win "foot -a $c" 0; done
check "three windows open" "H clients -j | jq 'length==3'"
for c in one two three; do D "hl.dsp.window.move({workspace=\"2\",window=\"class:$c\"})"; done
put one 1160 150 760 520; put two 2200 220 480 360; put three 2480 740 420 260
check "placed" "cl two '.at==[2200,220] and .size==[480,360]'"
sleep 0.4

join_two() { pull 2400 205 2145 205; check "drag joins two windows" "state | jq '(.groups|length)==1 and (.groups[0].windows|length)==2'"; sleep 0.4; }
join_three() { pull 2600 725 2110 705; check "drag stacks a third" "state | jq '.groups[0].windows|length==3'"; sleep 0.4; }

case $PART in
columns)
  # Three columns of 400, joined left to right, then the other way round.
  win "foot -a four" 0; check "a fourth window" "H clients -j | jq 'length==4'"
  D 'hl.dsp.window.move({workspace="2",window="class:four"})'
  pane() { state | jq -c ".groups[0].windows|map(select(.address==\"$(addr "$1")\"))[0].pane"; }
  build() { # the order
    E "for _, g in ipairs({$(state | jq -r '.groups|map(.id)|join(",")')}) do o.liquid.ungroup(g) end" >/dev/null; sleep 0.2
    put one 1160 150 400 500; put two 1568 150 400 500; put three 1976 150 400 500; put four 1500 800 640 200; sleep 0.35
    if [[ $1 == left ]]; then
      D 'hl.dsp.focus({window="class:two"})'; E 'hl.plugin.liquid.merge("l")' >/dev/null; sleep 0.3
      D 'hl.dsp.focus({window="class:three"})'; E 'hl.plugin.liquid.merge("l")' >/dev/null
    else
      D 'hl.dsp.focus({window="class:two"})'; E 'hl.plugin.liquid.merge("r")' >/dev/null; sleep 0.3
      D 'hl.dsp.focus({window="class:one"})'; E 'hl.plugin.liquid.merge("r")' >/dev/null
    fi
    sleep 0.35
  }
  lands() { # pointer, x and width it should get, the columns that should keep their height
    put four $(($1 - 320)) 800 640 200; sleep 0.35
    pull "$1" 860 "$1" 770
    check "$ORDER first, at $1: x $2, $3 wide" "pane four | jq '.[0]==$2 and .[2]==$3 and .[1]>400'"
    local c; for c in one two three; do
      check "  $c keeps its column" "[[ \$(pane $c | jq '.[2]==400') == true && \$(pane $c | jq '.[0]') == $(case $c in one) echo 1160 ;; two) echo 1568 ;; three) echo 1976 ;; esac) ]] && echo true"
    done
    for c in $4; do check "  $c keeps its height" "pane $c | jq '.[3]==500'"; done
    sleep 0.3
  }
  for ORDER in left right; do
    build $ORDER; lands 1360 1160 400 "two three"
    build $ORDER; lands 1564 1160 808 "three"
    build $ORDER; lands 1972 1568 808 "one"
    build $ORDER; lands 1180 1160 1216 "one two three"
  done
  ;;
sizes)
  # Whoever stays in a group keeps the size it has when another one leaves.
  sizes() { H clients -j | jq -c 'map({key:.class,value:.size})|from_entries'; }
  same() { check "$1" "sizes | jq --argjson was '$WAS' 'to_entries|all(.value==\$was[.key])'"; }
  row() {
    E "for _, g in ipairs({$(state | jq -r '.groups|map(.id)|join(",")')}) do o.liquid.ungroup(g) end" >/dev/null; sleep 0.2
    put one 1160 150 500 500; put two 1668 150 300 500; put three 1976 150 400 500; sleep 0.35
    D 'hl.dsp.focus({window="class:two"})'; E 'hl.plugin.liquid.merge("l")' >/dev/null; sleep 0.3
    D 'hl.dsp.focus({window="class:three"})'; E 'hl.plugin.liquid.merge("l")' >/dev/null; sleep 0.35
    check "a row of three" "box | jq '.==[1160,120,1216,530]'"
    WAS=$(sizes)
  }
  out() { D "hl.dsp.focus({window=\"class:$1\"})"; E 'hl.plugin.liquid.eject()' >/dev/null; sleep 0.4; }
  row; out three; same "the last leaves"; check "the group is that much shorter" "box | jq '.==[1160,120,808,530]'"
  row; out two; same "the middle one leaves"; check "the others move up" "box | jq '.==[1160,120,908,530]'"
  row; out one; same "the first leaves"; check "the others stay in place" "box | jq '.==[1668,120,708,530]'"
  row; pull 2150 400 2150 900; same "one dragged out"; check "the same" "box | jq '.==[1160,120,808,530]'"
  out two; same "the last two part"; check "no group" "state | jq '.groups==[]'"
  # Under all of it, and out again.
  row; win "foot -a four" 0; check "a fourth" "H clients -j | jq 'length==4'"
  D 'hl.dsp.window.move({workspace="2",window="class:four"})'
  put four 1170 800 640 200; sleep 0.35; pull 1180 860 1180 770
  check "under all" "state | jq '.groups[0].windows|length==4'"
  sleep 0.4; WAS=$(sizes); kill "$(cl four .pid)"; check "closes" "H clients -j | jq 'length==3'"; sleep 0.3
  same "and nothing else changes"; check "the group is as before" "box | jq '.==[1160,120,1216,530]'"
  # Maximized: what stays does not spread out either.
  D 'hl.dsp.window.fullscreen({mode="maximized",action="toggle",window="class:one"})'; check "maximized" "state | jq '.groups[0].maximized'"; sleep 0.4
  WAS=$(sizes); out three; same "one leaves a maximized group"
  # Sharing a column: the room goes back to the one it came from.
  row; out three; put three 1700 800 640 200; sleep 0.35; BEFORE=$(box); pull 1800 860 1800 770
  check "under the second column" "state | jq '.groups[0].windows|length==3'"; sleep 0.4
  check "in a group of the same size" "box | jq --argjson b '$BEFORE' '.==\$b'"
  out three; check "which it still has after" "box | jq --argjson b '$BEFORE' '.==\$b'"
  check "with the column as it was" "cl two '.size==[300,500]'"
  ;;
room)
  # A group stays where it is when something is added. What is added fits in.
  again() { # the height of the two, and where the third starts
    E "for _, g in ipairs({$(state | jq -r '.groups|map(.id)|join(",")')}) do o.liquid.ungroup(g) end" >/dev/null; sleep 0.2
    put one 1160 "$2" 600 "$1"; put two 1768 "$2" 500 "$1"; sleep 0.3
    D 'hl.dsp.focus({window="class:two"})'; E 'hl.plugin.liquid.merge("l")' >/dev/null; sleep 0.35
  }
  three() { state | jq -c ".groups[0].windows|map(select(.address==\"$(addr three)\"))[0].pane"; }
  again 600 45; put three 1140 700 500 300; sleep 0.3; pull 1175 730 1175 690
  check "with room it goes under at its own height" "[[ \$(box | jq -c .) == '[1160,15,1108,938]' && \$(three | jq '.[3]') == 300 ]] && echo true"
  again 600 45; put three 1140 700 500 700; sleep 0.3; pull 1175 730 1175 690
  check "with less it takes what there is" "box | jq '.==[1160,15,1108,1052]'"
  check "and the group is as it was" "cl one '.at==[1160,45] and .size==[600,600]'"
  again 900 45; put three 1140 960 500 700; sleep 0.3; pull 1175 990 1175 980
  check "with next to none the group stays in place" "box | jq '.==[1160,15,1108,1052]'"
  check "and gives up a quarter of the screen" "three | jq '.[3]>=262 and .[3]<=266'"
  again 500 560; put three 1140 100 500 700; sleep 0.3; pull 1175 700 1175 430
  check "the same above: the bottom stays" "box | jq '.[1]>=13 and .[1]+.[3]==1060'"
  check "and the group as it was" "cl one '.at==[1160,560] and .size==[600,500]'"
  # One that won't be smaller than 600, as browsers and the like have it.
  E "for _, g in ipairs({$(state | jq -r '.groups|map(.id)|join(",")')}) do o.liquid.ungroup(g) end" >/dev/null
  put two 2500 45 400 300; kill "$(cl one .pid)"; check "a window closes" "H clients -j | jq 'length==2'"
  win "env MIN_H=600 qs -p $PWD/test/minsize.qml" 0; check "a stiff one opens" "H clients -j | jq 'length==3'"
  S='map(select(.title=="stiff"))[0]'
  E 'hl.dispatch(hl.dsp.window.resize({x=600,y=700,relative=false,window="title:stiff"})) hl.dispatch(hl.dsp.window.move({x=1160,y=45,relative=false,window="title:stiff"}))' >/dev/null
  put two 1768 45 500 700; sleep 0.35
  D 'hl.dsp.focus({window="class:two"})'; E 'hl.plugin.liquid.merge("l")' >/dev/null; sleep 0.35
  put three 1140 805 500 700; sleep 0.3; pull 1175 825 1175 790; sleep 0.5
  check "under a stiff one the group stays in place" "box | jq '.==[1160,15,1108,1052]'"
  check "with the stiff one at its least or more" "H clients -j | jq '$S|.size[1]>=600 and .at[1]==45'"
  # One under it, where the two need more than there is: the titlebar stays in reach.
  D 'hl.dsp.focus({window="class:three"})'; E 'hl.plugin.liquid.eject()' >/dev/null; sleep 0.3
  put three 1200 800 500 700; sleep 0.3; pull 1460 850 1460 780; sleep 0.5
  check "sharing its column keeps the least too" "H clients -j | jq '$S|.size[1]>=600'"
  check "with the group on the screen" "box | jq '.[1]>=13 and .[1]+.[3]<=1067'"
  ;;
full)
  # Full screen and back: everything where it was, also after the group changed.
  sizes() { H clients -j | jq -c 'map({key:.class,value:[.at,.size]})|from_entries'; }
  put one 1160 150 500 500; put two 1668 150 300 500; put three 1976 150 400 500; sleep 0.35
  D 'hl.dsp.focus({window="class:two"})'; E 'hl.plugin.liquid.merge("l")' >/dev/null; sleep 0.3
  D 'hl.dsp.focus({window="class:three"})'; E 'hl.plugin.liquid.merge("l")' >/dev/null; sleep 0.35
  put two 1668 150 420 640; sleep 0.35
  check "a row of three, resized since" "box | jq '.[3]==670'"
  there_and_back() { # mode, what it does meanwhile
    local c m; for c in one two three; do
      D "hl.dsp.focus({window=\"class:$c\"})"; sleep 0.2; WAS=$(sizes); WASBOX=$(box)
      D "hl.dsp.window.fullscreen({mode=\"$1\"})"; check "$c goes $1" "[[ \$(sizes) != '$WAS' ]] && echo true"; sleep 0.3
      D "hl.dsp.window.fullscreen({mode=\"$1\"})"; sleep 0.5
      check "$c comes back from $1, and all is where it was" "[[ \$(sizes) == '$WAS' && \$(box) == '$WASBOX' ]] && echo true"
    done
  }
  there_and_back fullscreen
  there_and_back maximized
  drag 1900 135 2000 235; sleep 0.3
  there_and_back fullscreen
  # One closes while another is in fullscreen.
  D 'hl.dsp.focus({window="class:two"})'; D 'hl.dsp.window.fullscreen({mode="fullscreen"})'; sleep 0.3
  kill "$(cl one .pid)"; check "one closes meanwhile" "H clients -j | jq 'length==2'"; sleep 0.3; WASBOX=$(box)
  D 'hl.dsp.window.fullscreen({mode="fullscreen",window="class:two"})'; sleep 0.5
  check "the other comes back to its place in what is left" "[[ \$(box) == '$WASBOX' && \$(cl two .size[1]) == 640 ]] && echo true"
  ;;
where)
  # The pointer picks the pane. How wide the window is makes no difference.
  join_two
  pane() { state | jq -c ".groups[0].windows|map(select(.address==\"$(addr "$1")\"))[0].pane"; }
  under() { # width, pointer x, what to expect, check of the panes
    put three $(($2 - $1 / 2)) 790 "$1" 260; sleep 0.35
    pull "$2" 850 "$2" 770
    check "$3" "$4"
    sleep 0.4
    D 'hl.dsp.focus({window="class:three"})'; E 'hl.plugin.liquid.eject()' >/dev/null
    check "and out again" "state | jq '.groups[0].windows|length==2'"
    E "o.liquid.ungroup($(state | jq '.groups[0].id'))" >/dev/null; sleep 0.2
    put one 1160 150 760 520; put two 2200 220 480 360; put three 2480 760 420 260; sleep 0.35; join_two
  }
  FIRST="[[ \$(pane three | jq '.[0]==1160 and .[2]==760') == true && \$(pane two | jq '.[3]==520') == true ]] && echo true"
  SECOND="[[ \$(pane three | jq '.[0]==1928 and .[2]==480') == true && \$(pane one | jq '.[3]==520') == true ]] && echo true"
  BOTH="[[ \$(pane three | jq '.[0]==1160 and .[2]==1248') == true && \$(pane one | jq '.[1]') == \$(pane two | jq '.[1]') ]] && echo true"
  under 300 1500 "a narrow one under the first column" "$FIRST"
  under 1300 1500 "a wide one under the first column" "$FIRST"
  under 300 2200 "a narrow one under the second" "$SECOND"
  under 1300 2200 "a wide one under the second" "$SECOND"
  under 300 1924 "a narrow one at the seam goes under both" "$BOTH"
  under 1300 1924 "a wide one at the seam too" "$BOTH"
  ;;
geometry)
  pull 2400 205 2290 205; sleep 0.3
  check "a drop out of reach does not join" "state | jq '.groups==[] and .pulls==0'"
  put two 2200 220 480 360; sleep 0.4
  drag 2400 205 2145 205; sleep 0.3
  check "nor does a drag without the keys" "state | jq '.groups==[] and .pulls==0'"
  put two 2200 220 480 360; sleep 0.4
  E 'hl.plugin.testkit.mods(64)' >/dev/null; drag 2400 300 2145 300; E 'hl.plugin.testkit.mods(0)' >/dev/null; sleep 0.3
  check "or with super alone" "state | jq '.groups==[]'"
  put two 2200 220 480 360; sleep 0.4
  E 'hl.plugin.testkit.mods(65)' >/dev/null; mv_ 2400 400; btn true; glide 2400 400 2145 400 14
  E 'hl.plugin.testkit.mods(0)' >/dev/null; btn false
  check "super and shift join from inside a window, even let go before the button" "state | jq '.groups[0].windows|length==2'"
  sleep 0.3
  E "o.liquid.ungroup($(state | jq '.groups[0].id'))" >/dev/null
  put one 1160 150 760 520; put two 2200 220 480 360; sleep 0.4
  join_two; join_three
  check "the outer box stays" "box | jq '.==[1160,120,1248,550]'"
  drag 1924 400 1700 400
  check "divider moves both columns" "state | jq '.groups[0].windows|map(.pane)|.[0][2]==536 and .[1][0]==1704 and .[2][0]==1704'"
  drag 2000 135 2100 235
  check "a titlebar drag moves the group" "box | jq '.==[1260,220,1248,550]'"
  check "every window came along" "cl one '.at==[1260,250]'"
  D 'hl.dsp.window.resize({x=100,y=0,relative=true,window="class:three"})'
  check "resizing a member keeps the panes flush" "state | jq '.groups[0]|(.windows|map(.pane)) as \$p | \$p[1][2]==\$p[2][2] and (\$p[1][0]+\$p[1][2])==(.box[0]+.box[2])'"
  ;;
actions)
  join_two; join_three
  B=$(box)
  D 'hl.dsp.window.fullscreen({mode="maximized",action="toggle",window="class:two"})'
  check "maximize fills the screen with the group" "state | jq '.groups[0]|.maximized and .box[2]>1850 and .box[3]>1000'"
  sleep 0.4
  D 'hl.dsp.window.fullscreen({mode="maximized",action="toggle",window="class:one"})'
  check "and again restores it" "box | jq --argjson b '$B' '.==\$b'"
  sleep 0.4
  D 'hl.dsp.window.tag({tag="+omarchy-minimized-from-2",window="class:one"})'
  D 'hl.dsp.window.move({workspace="special:minimized",follow=false,window="class:one"})'
  check "minimize takes the whole group" "H clients -j | jq 'all(.[]; .workspace.name==\"special:minimized\")'"
  check "with the dock's tag" "cl three '(.tags|index(\"omarchy-minimized-from-2\"))!=null'"
  D 'hl.dsp.window.move({workspace="2",follow=false,window="class:three"})'
  check "restoring one restores all" "H clients -j | jq 'all(.[]; .workspace.id==2)'"
  check "still a group, in place" "box | jq --argjson b '$B' '.==\$b'"
  D 'hl.dsp.window.move({workspace="3",follow=false,window="class:two"})'
  check "another workspace takes the group" "H clients -j | jq 'all(.[]; .workspace.id==3)'"
  D 'hl.dsp.window.move({workspace="2",follow=false,window="class:two"})'
  check "and back" "H clients -j | jq 'all(.[]; .workspace.id==2)'"
  win "foot -a other" 0
  check "another window opens" "H clients -j | jq 'length==4'"
  # What Super + W and Super + Q do.
  D 'hl.dsp.focus({window="class:two"})'; D 'hl.dsp.window.close()'
  check "closing closes the window in focus only" "H clients -j | jq 'map(.class)|sort==[\"one\",\"other\",\"three\"]'"
  check "and the others stay a group" "state | jq '.groups[0].windows|length==2'"
  D 'hl.dsp.window.close({window="class:three"})'
  check "with one left there is no group" "[[ \$(state | jq '.groups==[]') == true && \$(H clients -j | jq 'map(.class)|sort==[\"one\",\"other\"]') == true ]] && echo true"
  ;;
anywhere)
  # Groups are made of floating windows, whatever the workspace does.
  D 'hl.dsp.window.float({action="off",window="class:three"})'
  check "one window tiles" "cl three '.floating|not'"
  sleep 0.4
  put one 1160 150 760 520; put two 2200 220 480 360; sleep 0.3
  join_two
  check "floating ones join above a tiled one" "state | jq '.groups[0].windows|length==2'"
  D 'hl.dsp.focus({window="class:three"})'
  check "a tiled one does not join" "[[ \$(E 'if hl.plugin.liquid.can() or hl.plugin.liquid.merge(\"l\") then error() end') == ok ]] && state | jq '.groups[0].windows|length==2'"
  D 'hl.dsp.focus({window="class:one"})'
  check "a floating one can" "[[ \$(E 'if not hl.plugin.liquid.can() then error() end') == ok ]] && echo true"
  # As the list on the bar does it, by number.
  ID=$(state | jq '.groups[0].id'); B=$(box)
  D 'hl.dsp.focus({workspace="5"})'
  E "o.liquid.minimize($ID)" >/dev/null
  check "minimize from another workspace" "state | jq '.groups[0].minimized>0'"
  check "leaves that one in front" "H activeworkspace -j | jq '.id==5'"
  D 'hl.dsp.focus({workspace="2"})'
  E "o.liquid.show($ID)" >/dev/null
  check "showing it brings it back" "state | jq '.groups[0]|.minimized==0 and .workspace==2'"
  check "in place" "box | jq --argjson b '$B' '.==\$b'"
  D 'hl.dsp.focus({workspace="5"})'
  E "o.liquid.show($ID)" >/dev/null
  check "or goes to it" "H activeworkspace -j | jq '.id==2'"
  E "o.liquid.minimize(9999) o.liquid.show(9999) o.liquid.ungroup(9999) o.liquid.close(9999)" >/dev/null
  check "a number that is no group does nothing" "state | jq '.groups|length==1'"
  E "o.liquid.ungroup($ID)" >/dev/null
  check "ungroup" "state | jq '.groups==[]'"
  check "keeps the windows" "H clients -j | jq 'length==3'"
  sleep 0.4
  E 'hl.config({plugin={liquid={single=false}}})' >/dev/null
  check "without glass around single windows" "state | jq '.blobs==0'"
  drag 1500 130 1502 132; put one 1160 150 760 520; put two 2200 220 480 360; sleep 0.4
  join_two
  check "which still group" "state | jq '.blobs==1'"
  ID=$(state | jq '.groups[0].id')
  E "o.liquid.close($ID)" >/dev/null
  check "close by number" "H clients -j | jq 'map(.class)==[\"three\"]'"
  ;;
minimize)
  away() { H clients -j | jq "[.[]|select(.workspace.name==\"special:minimized\")|.class]|sort==$1"; }
  join_two
  B=$(box)
  D 'hl.dsp.focus({window="class:one"})'
  E 'o.liquid.minimize()' >/dev/null
  check "minimize takes the group alone" "away '[\"one\",\"two\"]'"
  check "focus stays on the workspace" "H activeworkspace -j | jq '.id==2'"
  E 'o.liquid.restore()' >/dev/null
  check "restore brings it back" "away '[]'"
  check "in place" "box | jq --argjson b '$B' '.==\$b'"
  check "and in front" "H activewindow -j | jq '.class==\"one\" or .class==\"two\"'"
  # Two groups, so the order matters.
  win "foot -a four" 0
  check "a fourth window" "H clients -j | jq 'length==4'"
  D 'hl.dsp.window.move({workspace="2",window="class:four"})'
  put three 2480 700 300 260; put four 1300 780 400 240; sleep 0.4
  D 'hl.dsp.focus({window="class:four"})'
  E 'hl.plugin.liquid.merge("r")' >/dev/null
  check "a second group" "state | jq '.groups|length==2'"
  E 'o.liquid.minimize()' >/dev/null
  check "goes first" "away '[\"four\",\"three\"]'"
  D 'hl.dsp.focus({window="class:one"})'
  E 'o.liquid.minimize()' >/dev/null
  check "both are away" "away '[\"four\",\"one\",\"three\",\"two\"]'"
  E "o.liquid.restore($(state | jq '.groups|min_by(.minimized).id'))" >/dev/null
  check "the older one can come back first" "away '[\"one\",\"two\"]'"
  D 'hl.dsp.focus({workspace="4"})'
  E 'o.liquid.restore()' >/dev/null
  check "restores to the workspace in front" "H clients -j | jq 'all(.[]|select(.class==\"one\" or .class==\"two\"); .workspace.id==4)'"
  check "still as groups" "state | jq '(.groups|length)==2 and all(.groups[]; .minimized==0)'"
  D 'hl.dsp.focus({window="class:one"})'
  E 'o.liquid.minimize()' >/dev/null
  check "away once more" "away '[\"one\",\"two\"]'"
  kill "$(cl one .pid)" "$(cl two .pid)"
  check "a group closed while away is gone" "state | jq '.groups|length==1'"
  ;;
titlebar)
  # A window's box starts below its own titlebar, so pane and box tell them apart.
  bars() { check "$1" "H clients -j | jq '[.[]|select((.tags//[])|index(\"liquid-pane\"))]|length==$2'"; }
  bars "windows start with their own" 0
  join_two; join_three
  bars "none in a group" 3
  check "the panes fill the group under its titlebar" "state | jq '.groups[0]|.box[1]==120 and .windows[0].pane==[1160,150,760,520] and (.windows[2].pane|.[1]+.[3])==670'"
  check "without room for one" "cl one '.at==[1160,150] and .size==[760,520]'"
  E 'hl.plugin.testkit.mods(64)' >/dev/null
  drag 2100 550 2130 560
  drag 2130 560 2100 550
  E 'hl.plugin.testkit.mods(0)' >/dev/null
  check "super and a drag inside a window keep the group" "state | jq '.groups[0]|.box==[1160,120,1248,550] and (.windows|length)==3'"
  drag 1500 135 1540 175
  check "dragging it moves the group" "box | jq '.==[1200,160,1248,550]'"
  E 'hl.plugin.testkit.mods(65)' >/dev/null
  drag 1540 175 1500 135
  E 'hl.plugin.testkit.mods(0)' >/dev/null
  check "all of it, with super and shift too" "state | jq '.groups[0]|.box==[1160,120,1248,550] and (.windows|length)==3'"
  sleep 0.5
  click() { mv_ "$1" "$2"; sleep 0.05; btn true; sleep 0.02; btn false; }
  click 2351 135
  check "its button maximizes" "state | jq '.groups[0]|.maximized and .box[2]>1850'"
  sleep 0.4
  read -r X Y < <(box | jq -r '"\(.[0]+300) \(.[1]+15)"')
  click "$X" "$Y"; sleep 0.05; click "$X" "$Y"
  check "a double click restores" "box | jq '.==[1160,120,1248,550]'"
  sleep 0.5
  click 1500 135; sleep 0.6; mv_ 1510 140; mv_ 1600 300
  check "a click alone moves nothing" "box | jq '.==[1160,120,1248,550]'"
  click 2323 135
  check "its button minimizes" "H clients -j | jq 'all(.[]; .workspace.name==\"special:minimized\")'"
  E 'o.liquid.restore()' >/dev/null
  check "and back" "H clients -j | jq 'all(.[]; .workspace.id==2)'"
  sleep 0.4
  D 'hl.dsp.focus({window="class:three"})'
  E 'hl.plugin.liquid.eject()' >/dev/null
  bars "who leaves gets a titlebar again" 2
  E "o.liquid.ungroup($(state | jq '.groups[0].id'))" >/dev/null
  bars "and so do all when the group ends" 0
  check "where they stood" "cl one '.at==[1160,150] and .size==[760,520]'"
  D 'hl.dsp.window.close({window="class:three"})'
  check "one is gone" "H clients -j | jq 'length==2'"
  D 'hl.dsp.focus({window="class:two"})'
  E 'hl.plugin.liquid.merge("l")' >/dev/null
  check "a pair again" "state | jq '.groups[0].windows|length==2'"
  sleep 0.5
  read -r X Y < <(box | jq -r '"\(.[0]+.[2]-28) \(.[1]+15)"')
  click "$X" "$Y"
  check "its button closes them" "H clients -j | jq 'length==0'"
  ;;
leaving)
  join_two; join_three
  D 'hl.dsp.focus({window="class:three"})'
  E 'hl.plugin.liquid.eject()' >/dev/null
  check "eject takes one out" "state | jq '.groups[0].windows|length==2'"
  check "the rest close the hole" "state | jq '.groups[0]|.windows[1].pane[3]==.box[3]-30'"
  sleep 0.4
  D 'hl.dsp.focus({window="class:three"})'
  E 'hl.plugin.liquid.merge("u")' >/dev/null
  check "merge by key" "state | jq '.groups[0].windows|length==3'"
  sleep 0.4
  E 'hl.plugin.testkit.mods(65)' >/dev/null
  drag 2100 550 2450 900
  E 'hl.plugin.testkit.mods(0)' >/dev/null
  check "super, shift and a drag inside a window pull it out" "state | jq '.groups[0].windows|length==2'"
  sleep 0.3
  D 'hl.dsp.focus({window="class:three"})'
  E 'hl.plugin.liquid.merge("u")' >/dev/null
  check "and it can go back" "state | jq '.groups[0].windows|length==3'"
  sleep 0.4
  P=$(cl two .pid)
  kill "$P"
  check "a member that dies leaves cleanly" "state | jq '.groups[0].windows|length==2'"
  D 'hl.dsp.window.float({action="off",window="class:three"})'
  check "tiling a member ends a pair" "state | jq '.groups==[]'"
  D 'hl.dsp.window.float({action="on",window="class:three"})'
  sleep 0.3
  SO=$PWD/build/liquid.so
  for _ in 1 2 3; do
    H plugin unload "$SO" >/dev/null; sleep 0.1
    H plugin load "$SO" >/dev/null; sleep 0.1
  done
  check "survives reloading the plugin" "H plugin list -j | jq 'any(.[]; .name==\"liquid-groups\")'"
  H reload >/dev/null
  check "and the config" "state | jq '.build==\"dev\"'"
  ;;
esac
