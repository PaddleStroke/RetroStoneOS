#!/bin/sh
# Test of the RetroStone2's rsos-cpuspeed (Settings > Power > CPU speed): the
# real script, with stand-ins for the U-Boot environment, the chip's serial
# number, the clock and the CPU check. Run on any Linux PC, as any user:
#   sh buildroot-external/board/common/tests/cpuspeed-test.sh
set -u
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
T=$(cd "$(dirname "$0")/../../retrostone2/rootfs-overlay/usr/bin" && pwd)/rsos-cpuspeed
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
mkdir -p "$W/bin" "$W/env" "$W/run" "$W/nvmem/sunxi-sid0"
sed -e "s#^PATH=.*#PATH=$W/bin:$PATH#" -e "s#^FREQ=.*#FREQ=$W/freq#" -e "s#^CPUTEST=.*#CPUTEST=$W/bin/cputest#" \
	-e "s#/dev/kmsg#$W/kmsg#" "$T" > "$W/rsos-cpuspeed"
export RSOS_RUN="$W/run" RSOS_NVMEM="$W/nvmem"

pass=0; fail=0
check() { if [ "$2" = "$3" ]; then echo "  ok: $1"; pass=$((pass+1)); else echo "  FAIL: $1: '$2', not '$3'"; fail=$((fail+1)); fi; }
stub() { { echo "#!/bin/sh"; echo "W=$W"; cat; } > "$W/bin/$1"; chmod +x "$W/bin/$1"; }
# the environment: a file for each variable
stub fw_printenv <<'S'
cat "$W/env/$2" 2> /dev/null
S
stub fw_setenv <<'S'
put() { if [ -n "$2" ]; then echo "$2" > "$W/env/$1"; else rm -f "$W/env/$1"; fi; }
if [ "$1" = -s ]; then while read -r n v; do put "$n" "$v"; done; else put "$1" "${2:-}"; fi
S
stub cputest <<'S'
echo "checked for $1 s"
[ ! -e "$W/bad-cpu" ]
S
stub reboot <<'S'
echo reboot >> "$W/reboots"
S
cs() { sh "$W/rsos-cpuspeed" "$@" 2> /dev/null; }
env_() { cat "$W/env/$1" 2> /dev/null; }
# the four words as the chip has them, lowest byte first
console_a() { printf '\005\146\121\026\000\000\000\000\001\000\120\100\357\276\255\336' > "$W/nvmem/sunxi-sid0/nvmem"; }
console_b() { printf '\005\146\121\026\000\000\000\000\001\000\120\100\001\000\000\000' > "$W/nvmem/sunxi-sid0/nvmem"; }
no_number() { head -c 16 /dev/zero > "$W/nvmem/sunxi-sid0/nvmem"; }

echo 960000 > "$W/freq"
console_a
check "nothing chosen" "$(cs get)" "0 none 960"
cs set 1
check "chosen: for the next start" "$(cs get)" "1 pending 960"
check "with the chip's number, as boot.cmd writes it" "$(env_ rsos_cpuchip)" "16516605-0-40500001-deadbeef"
# U-Boot applied it
echo 1008000 > "$W/freq"; echo trial > "$W/env/rsos_cpuoc"
check "running" "$(cs get)" "1 on 1008"
cs verify
check "the check at the first start" "$(env_ rsos_cpuverified) $(cat "$W/run/cputest.txt")" "1 checked for 20 s"
cs shutdown
check "an orderly shutdown ends the trial" "$(env_ rsos_cpuoc)" ""

echo 960000 > "$W/freq"; echo trial > "$W/env/rsos_cpuoc"
console_b
check "the card in another console: the normal speed" "$(cs get)" "0 none 960"
cs shutdown
check "it leaves the first console's trial alone" "$(env_ rsos_cpuoc)" trial
console_a
check "back in the first one: its choice" "$(cs get)" "1 pending 960"
console_b
cs set 2
check "chosen on the other one: now for that one" "$(cs get) $(env_ rsos_cpuchip)" "2 pending 960 16516605-0-40500001-1"
console_a
check "and no longer for the first" "$(cs get)" "0 none 960"
cs set 0
check "normal: nothing is left" "$(env_ rsos_cpuspeed)$(env_ rsos_cpuchip)$(env_ rsos_cpuoc)" ""

echo 1 > "$W/env/rsos_cpuspeed"
check "a level from before the number was saved does not count" "$(cs get)" "0 none 960"
no_number
cs set 1
check "a chip without a number: refused" "$?" 1
check "and nothing is running" "$(cs get)" "0 none 960"

console_a
cs set 2
echo 1056000 > "$W/freq"; echo trial > "$W/env/rsos_cpuoc"; touch "$W/bad-cpu"
cs verify
check "a CPU that miscalculates: failed, restarted" "$(env_ rsos_cpuoc) $(cat "$W/reboots")" "failed reboot"
check "and the menu knows" "$(cs get)" "2 failed 1056"

echo "PASS=$pass FAIL=$fail"
[ $fail -eq 0 ]
