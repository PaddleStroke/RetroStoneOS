#!/bin/sh
# Tests of rsos-covers' "Choose cover" for a system, without a network: the
# server's list of names comes from the cache folder.
#   choose_cover_test.sh <rsos-covers> <new work dir>
set -u
C=$1
W=$2
mkdir -p "$W/cache"
pass=0
fail=0
check() { if [ "$2" = "$3" ]; then pass=$((pass + 1)); else echo "  FAIL: $1: '$2', not '$3'"; fail=$((fail + 1)); fi; }

# the Ports section ("native"): games of the Nintendo 64
cat > "$W/cache/native-boxarts.txt" <<'EOF'
Legend of Zelda, The - Majora's Mask (USA)
Legend of Zelda, The - Ocarina of Time (USA)
Mario Kart 64 (USA)
Mario Party (USA)
Rush 2 - Extreme Racing USA (USA)
San Francisco Rush - Extreme Racing (USA)
Super Mario 64 (USA)
Wave Race 64 (USA)
EOF
cp "$W/cache/native-boxarts.txt" "$W/cache/native-titles.txt"

# first <system> <game>: the best name; every question has a list of its own
first() {
	"$C" --cache "$W/cache" --suggest "$1" "$2" "$W/$2.list" > "$W/$2.out" 2> "$W/$2.err"
	head -n 1 "$W/$2.list" 2> /dev/null | cut -f 2
}
check "Wave Race" "$(first native 'Wave Race 64')" "Wave Race 64 (USA)"
check "it says that it worked" "$(cut -d ' ' -f 1 "$W/Wave Race 64.out")" ok
check "Rush 2" "$(first native 'Rush 2')" "Rush 2 - Extreme Racing USA (USA)"
check "Majora's Mask" "$(first native "Majora's Mask")" "Legend of Zelda, The - Majora's Mask (USA)"
check "Ocarina of Time" "$(first native 'Ocarina of Time')" "Legend of Zelda, The - Ocarina of Time (USA)"
check "Mario Kart" "$(first native 'Mario Kart 64')" "Mario Kart 64 (USA)"
check "an unknown system has none" "$(first no-such-system Tetris)" ""
check "and says so" "$(cat "$W/Tetris.out")" "error system"

echo "choose_cover_test: $pass ok, $fail failed"
[ $fail -eq 0 ]
