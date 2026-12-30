# Source with SIG set to the nested instance.
OUT=${OUT:-/tmp}
H() { hyprctl -i "$SIG" "$@"; }
E() { H eval "$1"; }
mv_() { E "hl.plugin.testkit.move($1,$2)" >/dev/null; }
btn() { E "hl.plugin.testkit.button($1)" >/dev/null; }
glide() { # x0 y0 x1 y1 [steps]
  local n=${5:-24} i
  for ((i = 0; i <= n; i++)); do
    mv_ $(($1 + ($3 - $1) * i / n)) $(($2 + ($4 - $2) * i / n)); sleep 0.012
  done
}
win() { E "hl.exec_cmd([[$1]])" >/dev/null; sleep "${2:-1}"; }
wl() { H instances -j | jq -r --arg s "$SIG" '.[]|select(.instance==$s)|.wl_socket'; }
shot() { WAYLAND_DISPLAY=$(wl) grim ${MON:+-o "$MON"} "$OUT/$1.png"; }
clients() { H clients -j | jq -c '.[]|[.address,.class,.workspace.name,.at,.size,.floating]'; }
