#!/bin/sh
# tam-taos on a real compositor, without touching the desktop: tam-pane
# runs on wlroots' headless backend with a private XDG_RUNTIME_DIR,
# renders the fixture PDF offscreen to a PPM, then maps the real
# window (which closes itself after a moment). Modelled on
# tam-atom's tests/headless.sh.
#
#   tests/headless.sh TAM_TAOS TAM_PANE
#
# Skipped (not failed) when the tam-pane build is missing.
set -u
taos=$1
pane=$2

if [ ! -x "$pane" ]; then
	echo "headless: skipped (no tam-pane build at $pane)"
	exit 0
fi
case $taos in /*) ;; *) taos="$(pwd)/$taos" ;; esac
plain="$(pwd)/tests/fixtures/plain.pdf"
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-taos-headless.XXXXXX") || exit 1
chmod 700 "$dir"
cleanup() { rm -rf "$dir"; }
trap cleanup EXIT

cat >"$dir/run.sh" <<EOF
#!/bin/sh
"$taos" --screenshot "$dir/shot.ppm" "$plain" 2>"$dir/taos.err" &&
"$taos" --exit-after 1500 "$plain" 2>>"$dir/taos.err"
echo \$? > "$dir/status"
EOF
chmod +x "$dir/run.sh"

env -u WAYLAND_DISPLAY -u DISPLAY XDG_RUNTIME_DIR="$dir" \
	WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
	"$pane" -d -s "$dir/run.sh" \
	>"$dir/log" 2>&1 &
pid=$!
i=0
while [ ! -s "$dir/status" ] && [ "$i" -lt 60 ]; do
	sleep 0.2
	i=$((i + 1))
done
kill -TERM "$pid" 2>/dev/null
wait "$pid"

fail=0
if grep -q 'window mapped:.*tam-taos' "$dir/log" 2>/dev/null; then
	echo "headless: tam-taos window mapped: ok"
else
	echo "headless: tam-taos window mapped: FAILED"
	fail=1
fi
status=$(cat "$dir/status" 2>/dev/null)
if [ "$status" = 0 ] && [ -s "$dir/shot.ppm" ]; then
	echo "headless: screenshot and --exit-after run: ok"
else
	echo "headless: tam-taos run FAILED (status '${status:-none}')"
	fail=1
fi
if [ "$fail" -ne 0 ]; then
	sed 's/^/  | taos: /' "$dir/taos.err" 2>/dev/null | head -10
	grep -E 'tam-taos|mapped|ERROR|error' "$dir/log" | head -20 | sed 's/^/  | /'
fi
exit "$fail"
