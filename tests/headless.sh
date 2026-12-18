#!/bin/sh
# tam-taos on a real compositor, without touching the desktop: tam-pane
# runs on wlroots' headless backend with a private XDG_RUNTIME_DIR,
# renders the fixture PDFs offscreen to PPMs (the plain page, the
# plain page at a 1.5 device scale, and page 1,000 of the PH02
# acceptance fixture), then maps the real window over the 1,000-page
# document (which closes itself after a moment, while its worker
# may still be rendering). Modelled on tam-atom's tests/headless.sh.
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
thousand="$(pwd)/tests/fixtures/thousand.pdf"
dir=$(mktemp -d "${TMPDIR:-/tmp}/tam-taos-headless.XXXXXX") || exit 1
chmod 700 "$dir"
cleanup() { rm -rf "$dir"; }
trap cleanup EXIT

cat >"$dir/run.sh" <<EOF
#!/bin/sh
"$taos" --screenshot "$dir/shot.ppm" "$plain" 2>"$dir/taos.err" &&
"$taos" --screenshot "$dir/shot150.ppm" --scale 150 "$plain" 2>>"$dir/taos.err" &&
"$taos" --screenshot "$dir/shot1000.ppm" --page 1000 "$thousand" 2>>"$dir/taos.err" &&
"$taos" --exit-after 1500 "$thousand" 2>>"$dir/taos.err"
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
if [ "$status" = 0 ] && [ -s "$dir/shot.ppm" ] &&
	[ -s "$dir/shot150.ppm" ] && [ -s "$dir/shot1000.ppm" ]; then
	echo "headless: screenshots (incl. scale 150, page 1000) and --exit-after run: ok"
else
	echo "headless: tam-taos run FAILED (status '${status:-none}')"
	fail=1
fi
if [ "$fail" -ne 0 ]; then
	sed 's/^/  | taos: /' "$dir/taos.err" 2>/dev/null | head -10
	grep -E 'tam-taos|mapped|ERROR|error' "$dir/log" | head -20 | sed 's/^/  | /'
fi
exit "$fail"
