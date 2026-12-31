#!/bin/sh
# Test of "rsos-net wifi scan" (Settings > Network > WiFi network): the real
# script, with its folders in a temporary one and stand-ins for the driver,
# wpa_supplicant and wpa_cli. Run on any Linux PC, as any user:
#   sh buildroot-external/board/common/tests/wifi-scan-test.sh
set -u
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
T=$(cd "$(dirname "$0")/../rootfs-overlay/usr/bin" && pwd)/rsos-net
W=$(mktemp -d)
cleanup() { for p in "$W"/pids/*; do [ -e "$p" ] && kill "${p##*/}" 2> /dev/null; done; rm -rf "$W"; }
trap cleanup EXIT
mkdir -p "$W/bin" "$W/pids" "$W/sys/module" "$W/sys/class/net" "$W/run" "$W/data/rsos"
R=$W/run/rsos-net S=$W/data/rsos/settings.ini C=$W/data/rsos/wpa_supplicant.conf
sed -e "s#/sys/#$W/sys/#g" -e "s#/run/rsos#$W/run/rsos#g" -e "s#/data/rsos#$W/data/rsos#g" \
	-e "s#^PATH=.*#PATH=$W/bin:$PATH#" -e "s#' /data '#' / '#" \
	-e "s#^\[ -r .*board.sh \].*#:#" "$T" > "$W/rsos-net"

pass=0; fail=0
check() { if eval "$2"; then echo "  ok: $1"; pass=$((pass+1)); else echo "  FAIL: $1"; fail=$((fail+1)); fi; }

# ---------------------------------------------------------- the stand-ins
stub() { { echo "#!/bin/sh"; echo "W=$W"; cat; } > "$W/bin/$1"; chmod +x "$W/bin/$1"; }
stub modprobe <<'S'
echo "modprobe $*" >> "$W/log"
if [ "$1" = -r ]; then rmdir "$W/sys/module/$2" "$W/sys/class/net/wlan0"
elif [ -e "$W/nochip" ]; then exit 1
else mkdir -p "$W/sys/module/$1" "$W/sys/class/net/wlan0"; fi
S
stub ip <<'S'
echo "ip $*" >> "$W/log"
S
stub udhcpc <<'S'
echo "udhcpc $*" >> "$W/log"
S
# a daemon: a sleeping process whose pid goes where -P says
stub wpa_supplicant <<'S'
echo "wpa_supplicant $*" >> "$W/log"
while [ $# -gt 0 ]; do [ "$1" = -P ] && f=$2; shift; done
sleep 1000 > /dev/null 2>&1 &
echo $! > "$f"
: > "$W/pids/$!"
S
stub wpa_cli <<'S'
for a; do last=$a; done
echo "wpa_cli $last" >> "$W/log"
[ -e "$W/noscan" ] && [ "$last" = scan ] && exit 1
[ -e "$W/killed" ] && [ "$last" = scan ] && kill -"$(cat "$W/killed")" "$PPID" && exec /bin/sleep 0.3
[ "$last" = scan_results ] && cat "$W/air"
exit 0
S
stub sleep <<'S'
[ "$1" = 1000 ] && exec /bin/sleep 1000
exit 0
S
stub usleep <<'S'
exec /bin/sleep 0.01
S
for t in modprobe ip wpa_cli sleep; do
	[ "$(PATH="$W/bin:$PATH" sh -c "command -v $t")" = "$W/bin/$t" ] || {
		echo "wifi-scan-test: this computer's sh runs its own $t instead of the test's: not run" >&2
		exit 2
	}
done

air() { printf 'bssid / frequency / signal level / flags / ssid\n' > "$W/air"; n=0; while [ $# -gt 0 ]; do
	n=$((n+1)); printf '02:00:00:00:00:%02x\t2412\t%s\t%s\t%s\n' $n "$1" "$2" "$3" >> "$W/air"; shift 3; done; }
scan() { rm -f "$W/list" "$W/log"; : > "$W/log"; sh "$W/rsos-net" wifi scan "$W/list" 2> "$W/err"; }
net() { sh "$W/rsos-net" "$@" 2> "$W/err"; }
row() { grep -qxF "$(printf '%s\t%s\t%s' "$1" "$2" "$3")" "$W/list"; }
up() { [ -e "$W/sys/class/net/wlan0" ]; }
alive() { [ -f "$1" ] && kill -0 "$(cat "$1")" 2> /dev/null; }
running() { r=0; for p in "$W"/pids/*; do [ -e "$p" ] && kill -0 "${p##*/}" 2> /dev/null && r=$((r+1)); done; echo $r; }

echo "wifi scan: the kinds of networks"
air -60 '[WPA2-PSK-CCMP][WPS][ESS]' 'Home' \
	-80 '[WPA2-PSK-CCMP][ESS]' 'Home' \
	-45 '[ESS]' 'Home' \
	-70 '[WPA-PSK-CCMP+TKIP][WPA2-PSK-CCMP+TKIP][ESS]' 'Old router' \
	-72 '[WPA2-PSK+SAE-CCMP][ESS]' 'Both' \
	-74 '[WPA2-PSK+PSK-SHA256+FT/PSK-CCMP-preauth][ESS]' 'Mixed' \
	-30 '[WPA2-SAE-CCMP][ESS]' 'WPA3 only' \
	-40 '[WPA2-SAE-CCMP][ESS]' 'Old router' \
	-50 '[WPA2-EAP-CCMP][ESS]' 'Office' \
	-51 '[WPA2-EAP+EAP-SHA256-CCMP][ESS]' 'Office 2' \
	-52 '[WEP][ESS]' 'Ancient' \
	-53 '[WPA2-PSK-SHA256-CCMP][ESS]' 'Strict' \
	-54 '[WPA2-FT/PSK-CCMP][ESS]' 'Roaming only' \
	-56 '[WPA2-OWE-CCMP][ESS]' 'Enhanced open' \
	-88 '[OWE-TRANS-OPEN][ESS]' 'Cafe' \
	-90 '[WPS][ESS]' 'Printer' \
	-20 '[ESS]' '' \
	-21 '[ESS]' '\x00\x00\x00' \
	-55 '[ESS]' 'Tab\there \"x\"'
scan; check "the search works" "[ $? = 0 ]"
check "a secured network, its best signal" "row 80 1 Home"
check "an open one of the same name is a row of its own" "row 100 0 Home"
check "WPA and WPA2" "row 60 1 'Old router'"
check "WPA2 and WPA3: joined with WPA2" "row 56 1 Both && row 52 1 Mixed"
check "WPA3 only, WEP, a company's, PSK-SHA256 or FT only: cannot be joined" \
	"row 100 2 'WPA3 only' && row 96 2 Ancient && row 100 2 Office && row 98 2 'Office 2' && row 94 2 Strict && row 92 2 'Roaming only' && row 88 2 'Enhanced open'"
check "not when the same name can be joined too" "! row 100 2 'Old router'"
check "open: no lock, WPS is none" "row 20 0 Printer && row 24 0 Cafe"
check "names stay as wpa_cli prints them" "row 90 0 'Tab\\there \\\"x\\\"'"
check "hidden networks are left out" "[ \$(wc -l < '$W/list') = 15 ]"
check "strongest first, the ones that cannot be joined last" \
	"[ \"\$(cut -f 1,2 '$W/list' | tr '\t\n' '/ ')\" = '100/0 90/0 80/1 60/1 56/1 52/1 24/0 20/0 100/2 100/2 98/2 96/2 94/2 92/2 88/2 ' ]"

echo "wifi scan: WiFi was off"
check "it is off again" "! up && [ \"\$(net wifi status)\" = off ]"
check "and stays off: nothing is saved" "! grep -qs wifi= '$S'"
check "no program is left" "[ \$(running) = 0 ] && [ ! -e '$R/wpa_scan.pid' ]"
printf 'network={\n\tssid="Home"\n\tpsk="12345678"\n}\n' > "$C"
printf 'wifi=0\nlanguage=en\n' > "$S"
scan; check "with a saved network" "[ $? = 0 ] && row 80 1 Home"
check "it is not joined" "! grep -q udhcpc '$W/log' && ! grep -q '$C' '$W/log'"
check "off again, the settings as before" "! up && [ \"\$(cat '$S')\" = \"\$(printf 'wifi=0\nlanguage=en')\" ]"
: > "$W/noscan"
scan; check "a search that fails says so" "[ $? != 0 ] && [ -s '$W/err' ]"
check "and leaves WiFi off" "! up && [ \$(running) = 0 ]"
rm "$W/noscan"; : > "$W/nochip"
scan; check "no WiFi chip: an error, and off" "[ $? != 0 ] && ! up"
rm "$W/nochip"

echo "wifi scan: WiFi was on"
net wifi on; check "WiFi on, joined to the saved network" "alive '$R/wpa_supplicant.pid' && grep -q '^wifi=1' '$S'"
P=$(cat "$R/wpa_supplicant.pid")
scan; check "the search uses the connection's own program" "[ $? = 0 ] && ! grep -q '^wpa_supplicant' '$W/log' && row 80 1 Home"
check "WiFi stays on and joined" "up && alive '$R/wpa_supplicant.pid' && [ \$(cat '$R/wpa_supplicant.pid') = $P ]"
net wifi off
rm "$C"; net wifi on; scan
check "on, with no network saved: it stays on" "up && grep -q '^wifi=1' '$S' && [ \$(running) = 0 ]"
net wifi off

echo "wifi scan: killed halfway"
printf 'network={\n\tssid="Home"\n\tpsk="12345678"\n}\n' > "$C"
echo TERM > "$W/killed"
scan; check "asked to stop: it puts WiFi off again" "! up && [ \$(running) = 0 ]"
echo KILL > "$W/killed"
scan; check "killed: its program is left behind" "up && [ \$(running) = 1 ]"
rm "$W/killed"
net wifi off; check "WiFi off ends it" "! up && [ \$(running) = 0 ] && [ ! -e '$R/wpa_scan.pid' ]"
echo KILL > "$W/killed"; scan; rm "$W/killed"
net wifi on; check "WiFi on ends it too, and joins" "alive '$R/wpa_supplicant.pid' && [ \$(running) = 1 ]"
net wifi off
echo KILL > "$W/killed"; scan; rm "$W/killed"
scan; check "the next search works, and puts WiFi off" "[ $? = 0 ] && row 80 1 Home && ! up && [ \$(running) = 0 ]"

echo "wifi-scan-test: $pass ok, $fail failed"
[ $fail = 0 ]
