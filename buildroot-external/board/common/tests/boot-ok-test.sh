#!/bin/sh
# Test of /usr/bin/rsos-boot-ok (A/B confirmation, refund, stability wait)
# with the host fw_printenv/fw_setenv of ~/rsos/output on an environment
# image in a file. Run in WSL after a build (as any user):
#   sh buildroot-external/board/common/tests/boot-ok-test.sh
set -u
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
T=$(cd "$(dirname "$0")/../rootfs-overlay/usr/bin" && pwd)/rsos-boot-ok
H=$HOME/rsos/output/host/bin
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
mkdir -p "$W/bin" "$W/run"
printf '%s 0x0 0x10000\n%s 0x10000 0x10000\n' "$W/env.img" "$W/env.img" > "$W/fw_env.config"
# the "frontend": a sleeping process that pidof reports
sleep 1000 &
FE=$!
printf '#!/bin/sh\ncat %s/fe.pid 2>/dev/null\necho >> %s/pidof.calls\n' "$W" "$W" > "$W/bin/pidof"
chmod +x "$W/bin/pidof"
echo $FE > "$W/fe.pid"

pass=0; fail=0
check() { if eval "$2"; then echo "  ok: $1"; pass=$((pass+1)); else echo "  FAIL: $1"; fail=$((fail+1)); fi; }
# looked_up <n> <s>: wait (at most s seconds) until n waiters looked up the
# menu's pid since env_init (a busy PC may need more than a second)
looked_up() {
	i=0
	while [ "$(wc -l 2> /dev/null < "$W/pidof.calls" || echo 0)" -lt "$1" ] && [ $i -lt $(($2 * 10)) ]; do
		sleep 0.1; i=$((i+1))
	done
}
# env_init "var=value ..."
env_init() {
	for kv in "$@"; do echo "$kv"; done > "$W/env.txt"
	"$H/mkenvimage" -r -s 0x10000 -o "$W/copy.img" "$W/env.txt"
	cat "$W/copy.img" "$W/copy.img" > "$W/env.img"
	rm -f "$W/run"/* "$W/pidof.calls"
}
# -l: the lock file in $W, not in /run (where only root may create it)
get() { "$H/fw_printenv" -c "$W/fw_env.config" -l "$W" -n "$1" 2> /dev/null; }
bo() { # <cmdline> [args]
	c=$1; shift
	echo "$c" > "$W/cmdline"
	RSOS_RUN=$W/run RSOS_CMDLINE=$W/cmdline RSOS_FW_CONFIG=$W/fw_env.config \
		RSOS_TEST_PATH=$W/bin RSOS_BOOT_OK_DELAY=${DELAY:-1} \
		sh "$T" "$@" 2> "$W/err.txt"
}
# The host fw_printenv/fw_setenv on the file (-c, and -l for the lock file;
# fw_setenv is the same binary called by that name)
for t in fw_printenv fw_setenv; do
	printf '#!/bin/bash\nexec -a %s %s/fw_printenv -c %s/fw_env.config -l %s "$@"\n' "$t" "$H" "$W" "$W" > "$W/bin/$t"
	chmod +x "$W/bin/$t"
done
# Some builds of BusyBox (Ubuntu's, Alpine's) run their own pidof... before
# they look in PATH: when `sh` is one of them, the real commands would run
# on this computer instead of the stubs.
for t in pidof fw_printenv fw_setenv; do
	[ "$(PATH="$W/bin:$PATH" sh -c "command -v $t")" = "$W/bin/$t" ] || {
		kill $FE
		echo "boot-ok-test: this computer's sh runs its own $t instead of the test's: not run" >&2
		exit 2
	}
done

echo "== confirm at once (now) a counted boot of a confirmed slot"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=1
bo "root=/dev/mmcblk0p2 rsos.slot=a rsos.boot=pending" now; rc=$?
check "exit 0, fails=0, state confirmed" "[ $rc -eq 0 ] && [ \"\$(get rsos_fails)\" = 0 ] && [ \"\$(cat $W/run/boot-state)\" = confirmed ]"

echo "== refund on an orderly shutdown before the confirmation"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=2
echo pending > "$W/run/boot-state"
bo "rsos.slot=a rsos.boot=pending" refund; rc=$?
check "fails 2 -> 1, state refunded" "[ $rc -eq 0 ] && [ \"\$(get rsos_fails)\" = 1 ] && [ \"\$(cat $W/run/boot-state)\" = refunded ]"
bo "rsos.slot=a rsos.boot=pending" refund
check "a second refund does nothing" "[ \"\$(get rsos_fails)\" = 1 ]"
bo "rsos.slot=a rsos.boot=pending" now
check "no confirmation after a refund (shutting down)" "[ \"\$(get rsos_fails)\" = 1 ]"

echo "== refund of a slot on trial"
env_init rsos_slot=b rsos_ok=0 rsos_tries=2
bo "rsos.slot=b rsos.boot=pending" refund
check "tries 2 -> 3" "[ \"\$(get rsos_tries)\" = 3 ]"

echo "== the running slot is not the selected one"
env_init rsos_slot=a rsos_ok=0 rsos_tries=1
bo "rsos.slot=b rsos.boot=pending" now; rc=$?
check "refused, environment unchanged" "[ $rc -ne 0 ] && [ \"\$(get rsos_ok)\" = 0 ] && grep -q 'not the selected slot' $W/err.txt"

echo "== booted without rsos.slot= (bootflow scan fallback)"
env_init rsos_slot=a rsos_ok=0 rsos_tries=1
bo "root=/dev/sda1" now; rc=$?
check "refused" "[ $rc -ne 0 ] && [ \"\$(get rsos_ok)\" = 0 ]"

echo "== confirming after a fallback clears it and tells the UI"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=1 rsos_fallback=b
bo "rsos.slot=a rsos.boot=pending" now
check "fallback cleared, /run/rsos/boot-fallback = b" "[ -z \"\$(get rsos_fallback)\" ] && [ \"\$(cat $W/run/boot-fallback)\" = b ]"

echo "== nothing to write when the slot is already confirmed"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=0 rsos_good=a rsos_rounds=0
before=$(md5sum < "$W/env.img")
bo "rsos.slot=a rsos.boot=ok" now
check "environment image unchanged" "[ \"\$(md5sum < $W/env.img)\" = \"$before\" ]"

echo "== (review) confirming: rsos_good, the failure budget, the cpu-lowvolt trial; never rsos_bad"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=1 rsos_rounds=2 rsos_bad=b rsos_lowvolt=trial rsos_good=b
bo "rsos.slot=a rsos.boot=pending" now
check "good=a, rounds and lowvolt cleared, bad=b kept" \
	"[ \"\$(get rsos_good)\" = a ] && [ -z \"\$(get rsos_rounds)\" ] && [ -z \"\$(get rsos_lowvolt)\" ] && [ \"\$(get rsos_bad)\" = b ]"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=1 rsos_lowvolt=failed
bo "rsos.slot=a rsos.boot=pending" now
check "lowvolt=failed is kept (only the user clears it)" "[ \"\$(get rsos_lowvolt)\" = failed ]"

echo "== (review) a refund clears the cpu-lowvolt trial too (an orderly shutdown: no freeze)"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=2 rsos_lowvolt=trial
echo pending > "$W/run/boot-state"
bo "rsos.slot=a rsos.boot=pending" refund
check "fails 2 -> 1, lowvolt cleared" "[ \"\$(get rsos_fails)\" = 1 ] && [ -z \"\$(get rsos_lowvolt)\" ]"

echo "== (review) the updater switches the slot while a confirmation waits for the lock"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=1
# the updater: holds the shared lock, then writes slot b on trial
(
	flock 8
	: > "$W/locked"
	sleep 2
	printf 'rsos_slot b\nrsos_ok 0\nrsos_tries 3\nrsos_fails 0\nrsos_fallback\n' | "$W/bin/fw_setenv" -s -
) 8> "$W/run/bootenv.lock" &
UP=$!
while [ ! -e "$W/locked" ]; do sleep 0.1; done
bo "rsos.slot=a rsos.boot=pending" now; rc=$?
wait $UP
check "confirmation refused (slot b selected meanwhile): b keeps its trial" \
	"[ $rc -ne 0 ] && [ \"\$(get rsos_slot)\" = b ] && [ \"\$(get rsos_ok)\" = 0 ] && [ \"\$(get rsos_tries)\" = 3 ]"

echo "== wait mode: net-applied, then the delay, then confirm"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=1
echo pending > "$W/run/boot-state"
bo "rsos.slot=a rsos.boot=pending" &
WP=$!
sleep 3
check "still waiting for net-applied" "kill -0 $WP 2> /dev/null && [ \"\$(get rsos_fails)\" = 1 ]"
bo "rsos.slot=a rsos.boot=pending" &
WP2=$!
sleep 1
: > "$W/run/net-applied"
wait $WP
wait $WP2; rc=$?
check "a second waiter ends once the first confirmed" "[ $rc -eq 0 ]"
check "confirmed after net-applied + delay" "[ \"\$(get rsos_fails)\" = 0 ] && [ \"\$(cat $W/run/boot-state)\" = confirmed ]"

echo "== wait mode: the frontend restarted meanwhile"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=1
echo pending > "$W/run/boot-state"
: > "$W/run/net-applied"
DELAY=2 bo "rsos.slot=a rsos.boot=pending" &
WP=$!
looked_up 1 20; kill $FE; wait $FE 2> /dev/null
sleep 1000 & FE=$!; echo $FE > "$W/fe.pid"
wait $WP; rc=$?
check "not confirmed" "[ $rc -ne 0 ] && [ \"\$(get rsos_fails)\" = 1 ] && grep -q 'frontend restarted' $W/err.txt"

echo "== wait mode: the restarted frontend runs its own rsos-boot-ok while the first one still waits"
env_init rsos_slot=b rsos_ok=0 rsos_tries=2
echo pending > "$W/run/boot-state"
: > "$W/run/net-applied"
DELAY=3 bo "rsos.slot=b rsos.boot=pending" &
WP=$!
looked_up 1 20; kill $FE; wait $FE 2> /dev/null
sleep 1000 & FE=$!; echo $FE > "$W/fe.pid"
bo "rsos.slot=b rsos.boot=pending" &
WP2=$!
wait $WP; rc=$?
wait $WP2; rc2=$?
check "the first gives up, the second confirms the new menu" \
	"[ $rc -ne 0 ] && [ $rc2 -eq 0 ] && [ \"\$(get rsos_ok)\" = 1 ] && [ \"\$(cat $W/run/boot-state)\" = confirmed ]"

echo "== wait mode: the menu keeps crashing (a waiter's turn comes while no menu runs)"
env_init rsos_slot=b rsos_ok=0 rsos_tries=2
echo pending > "$W/run/boot-state"
: > "$W/run/net-applied"
DELAY=6 bo "rsos.slot=b rsos.boot=pending" &
WP=$!
looked_up 1 20; kill $FE; wait $FE 2> /dev/null
sleep 1000 & FE=$!; echo $FE > "$W/fe.pid"
bo "rsos.slot=b rsos.boot=pending" &
WP2=$!
looked_up 2 3; kill $FE; wait $FE 2> /dev/null; rm -f "$W/fe.pid"
wait $WP; rc=$?
wait $WP2; rc2=$?
check "never confirmed" "[ $rc -ne 0 ] && [ $rc2 -ne 0 ] && [ \"\$(get rsos_ok)\" = 0 ] && [ \"\$(cat $W/run/boot-state)\" = pending ]"
sleep 1000 & FE=$!; echo $FE > "$W/fe.pid"

echo "== wait mode: the menu crashed before the waiter looked it up"
env_init rsos_slot=b rsos_ok=0 rsos_tries=2
echo pending > "$W/run/boot-state"
: > "$W/run/net-applied"
rm -f "$W/fe.pid"
bo "rsos.slot=b rsos.boot=pending"; rc=$?
check "not confirmed" "[ $rc -ne 0 ] && [ \"\$(get rsos_ok)\" = 0 ] && [ \"\$(cat $W/run/boot-state)\" = pending ]"
echo $FE > "$W/fe.pid"

echo "== wait mode in charge mode: waits beyond 120 s for the user to leave it"
env_init rsos_slot=a rsos_ok=1 rsos_tries=0 rsos_fails=1
echo pending > "$W/run/boot-state"
echo charger > "$W/run/bootreason"
bo "rsos.slot=a rsos.boot=pending" &
WP=$!
sleep 3
check "waiting" "kill -0 $WP 2> /dev/null"
: > "$W/run/net-applied"
wait $WP
check "confirmed once rsos-net apply ran" "[ \"\$(get rsos_fails)\" = 0 ]"

echo "== a board without the U-Boot environment"
rm -f "$W/fw_env.config" "$W/run"/*
bo "rsos.slot=a rsos.boot=pending" now; rc=$?
check "exit 0, nothing done" "[ $rc -eq 0 ] && [ ! -e $W/run/boot-state ]"

kill $FE 2> /dev/null
echo "PASS=$pass FAIL=$fail"
[ $fail -eq 0 ]
