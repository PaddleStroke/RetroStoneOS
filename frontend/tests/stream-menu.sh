#!/bin/sh
# The Steam section in the menu (make check-stream): the real menu screens,
# tests/fake-rsos-stream.sh in place of rsos-stream.
#   stream-menu.sh <rsos-uipreview> <fake-rsos-stream.sh> <new work dir>
set -u
P=$1
F=$2
W=$3
OPEN="wait:800 right wait:900 a sleep:500 wait:400"

fail() {
	echo "stream-menu: FAIL: $1"
	exit 1
}
# menu <name> <keys>: a console of its own for every test
menu() {
	D=$W/$1
	mkdir -p "$D/data/rsos" "$D/data/roms/movies" "$D/data/roms/nes"
	printf x > "$D/data/roms/movies/A Film.mkv"
	printf x > "$D/data/roms/nes/a.nes"
	printf 'language = en\nlast_system = movies\n' > "$D/data/rsos/settings.ini"
	FAKE_STREAM_DIR=$D/fake "$P" --root "$D" --quiet --movies ${WITHOUT:---stream-helper "$F"} --out "$D/last.png" \
		--keys "$2" || fail "$1"
}
calls() { grep -c "^$1" "$D/fake/calls.log"; }

WITHOUT=--movies menu without "wait:800 right wait:900 a wait:600 expect:list:nes"
# Left and Right in a game list step over Steam, which has none
menu lists "wait:800 a wait:900 expect:list:movies right wait:900 expect:list:nes left wait:900 expect:list:movies"
menu list "$OPEN expect:menu:Steam|Living_Room down expect:|Old_Laptop down expect:|GAMING-PC down expect:|Living_Room \
	b sleep:500 wait:300 expect:carousel"
[ "$(calls 'watch FILE')" = 1 ] || fail "the search was started $(calls 'watch FILE') times"
[ "$(calls 'watch ended')" = 1 ] || fail "the search goes on after the screen"
menu off "$OPEN down a wait:300 expect:dialog:Old_Laptop_does_not_answer right expect:|FORGET a sleep:600 wait:400 \
	expect:toast=Old_Laptop_forgotten wait:400 sleep:400 wait:400 down expect:|GAMING-PC"
[ "$(calls 'forget 00000000000000b2')" = 1 ] || fail "forget"
menu ready "$OPEN a wait:300 expect:dialog:Living_Room right expect:|PC_DESKTOP b wait:300 expect:menu:Steam"
FAKE_STREAM_FIRST=busy
export FAKE_STREAM_FIRST
menu busy "$OPEN expect:menu:Steam|Living_Room a wait:300 expect:dialog:A_game_is_running_on_Living_Room b wait:300"
unset FAKE_STREAM_FIRST
menu pair "$OPEN down down a sleep:900 wait:400 wait:400 expect:dialog:Steam_on_GAMING-PC_asks_for_a_code \
	sleep:1600 wait:400 wait:400 expect:dialog:GAMING-PC_knows_this_console_now right a wait:400 sleep:500 wait:400 \
	expect:menu:Steam|GAMING-PC a wait:300 expect:dialog:GAMING-PC"
[ "$(calls 'pair 192.168.1.30')" = 1 ] || fail "pair"
menu cancel "$OPEN down down a sleep:900 wait:400 wait:400 expect:dialog:Steam_on_GAMING-PC a sleep:700 wait:400 \
	expect:menu:Steam|GAMING-PC"
[ "$(calls 'pair stopped')" = 1 ] || fail "the pairing goes on after CANCEL"
export FAKE_STREAM_FAIL=16
menu wrong "$OPEN down down a sleep:900 wait:400 sleep:1600 wait:400 wait:400 expect:dialog:Pairing_did_not_work a wait:300 \
	expect:menu:Steam"
FAKE_STREAM_FAIL=11
menu gone "$OPEN down down a sleep:900 wait:400 sleep:1600 wait:400 wait:400 expect:dialog:The_PC_does_not_answer"
echo "stream-menu: OK"
