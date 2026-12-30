#!/bin/sh
# rsos-covers when the network comes and goes (covers_fake.c is the server):
#   sh covers_test.sh path/to/test-covers DIR     (DIR: a folder to write in)
BIN=$1
T=$(mktemp -d "$2/covers.XXXXXX") || exit 1
FAIL=0

# run NAME PLAN: 40 games of two systems
run() {
	mkdir -p "$T/$1"
	for i in $(seq 1 20); do printf 'snes\t%s\t%s\n' "$T/$1/snes" "$T/$1/snes/Game $i.sfc"; done > "$T/$1/req"
	for i in $(seq 1 20); do printf 'nes\t%s\t%s\n' "$T/$1/nes" "$T/$1/nes/Game $i.nes"; done >> "$T/$1/req"
	COVERS_FAKE=$2 timeout 20 "$BIN" --progress "$T/$1/progress" "$T/$1/req" > "$T/$1/out" 2> "$T/$1/err"
}
# check NAME PROGRESS REQUESTS
check() {
	p=$(cat "$T/$1/progress")
	n=$(grep -c '^GET' "$T/$1/out")
	if [ "$p" = "$2" ] && [ "$n" = "$3" ]; then
		echo "covers_test: $1: ok"
	else
		echo "covers_test: $1: FAIL: \"$p\" after $n requests, not \"$2\" after $3"
		FAIL=1
	fi
}

run all .
check all "100 done 40 0 0" 42
# one error here and there: the second try gets it
run flaky "..x.x...x."
check flaky "100 done 40 0 0" 45
# the router is switched off after 2 covers: three games with two tries each,
# then no more (40 games at up to 2 minutes each kept the task busy)
run router_off "...x"
check router_off "100 done 2 0 38" 9
# not there at all
run no_network "x"
check no_network "error network" 4
exit $FAIL
