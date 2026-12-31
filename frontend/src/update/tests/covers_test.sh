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

# ---------------------------------------------- which picture, and what stays
# the lists of names come from the cache folder, the pictures from the fake
D=$T/match
mkdir -p "$D/cache" "$D/snes/media/covers"
cat > "$D/cache/snes-titles.txt" <<'EOF'
Fire _ Ice (World)
Long Adventure - The Beginning (USA)
Star Quest II (USA)
EOF
cat > "$D/cache/snes-boxarts.txt" <<'EOF'
Fire _ Ice (World)
Only a Box (USA)
Star Quest (USA)
Star Quest II (USA)
EOF
t() { # t WHAT GOT WANTED
	if [ "$2" = "$3" ]; then echo "covers_test: $1: ok"; else echo "covers_test: $1: FAIL: \"$2\", not \"$3\""; FAIL=1; fi
}
covers() { # covers ARGS... : the pictures asked for, one per line ("Titles/Name")
	COVERS_FAKE=. timeout 20 "$BIN" --cache "$D/cache" "$@" 2> "$D/err" |
		sed -n 's/%20/ /g;s/%28/(/g;s/%29/)/g;s/^GET . .*Named_\(.*\)\.png$/\1/p'
}
one() { # one KIND GAME: the picture a game without one gets
	printf 'snes\t%s\t%s\n' "$D/snes" "$D/snes/$2.sfc" > "$D/req"
	covers --kind "$1" "$D/req"
}
C=$D/snes/media/covers
t "a title that only the other kind has, before a guess" "$(one titles 'Star Quest (Europe)')" "Boxarts/Star Quest (USA)"
t "the title itself" "$(one titles 'Star Quest 2')" "Titles/Star Quest II (USA)"
t "a guess when no kind has the title" "$(one boxarts 'Long Adventure')" "Titles/Long Adventure - The Beginning (USA)"
t "& in the name" "$(one titles 'Fire & Ice (USA)')" "Titles/Fire _ Ice (World)"
t "and in the name" "$(one boxarts 'Fire and Ice')" "Boxarts/Fire _ Ice (World)"

# another style (--replace): the automatic downloads only
printf '\377\330\377\340 a picture of my own' > "$C/Mine.jpg"
printf 'png' > "$C/Mine too.png"
COVERS_FAKE=. "$BIN" --get snes 'Only a Box (USA)' "$C/Chosen.jpg" > "$D/get.out" 2>&1
t "Choose cover" "$(tail -n 1 "$D/get.out")" "ok 1"
# 0.1.7 and older: the same file without the comment
(head -c 20 "$C/Star Quest 2.jpg" && tail -c +54 "$C/Star Quest 2.jpg") > "$C/Fire and Ice.jpg"
cp "$C/Mine.jpg" "$D/mine"
cp "$C/Chosen.jpg" "$D/chosen"
echo 'Mine (USA)
Chosen (USA)' >> "$D/cache/snes-titles.txt"
for g in Mine Chosen "Star Quest 2" "Fire and Ice"; do printf 'snes\t%s\t%s\n' "$D/snes" "$D/snes/$g.sfc"; done > "$D/req"
t "nothing is replaced without --replace" "$(covers --kind titles "$D/req")" ""
t "only the automatic ones with it" "$(covers --kind titles --replace "$D/req" | tr '\n' '|')" \
	"Titles/Star Quest II (USA)|Titles/Fire _ Ice (World)|"
t "a picture of the player's own stays" "$(cmp "$C/Mine.jpg" "$D/mine" 2>&1)" ""
t "a chosen one stays" "$(cmp "$C/Chosen.jpg" "$D/chosen" 2>&1)" ""

# Choose cover for a game with a picture of the player's own: not unasked
get() { COVERS_FAKE=. "$BIN" "$@" 2> "$D/err" | sed 's/^GET .*/GET/' | tr '\n' '|'; }
t "Choose cover leaves a .jpg of the player's own" "$(get --get snes X "$C/Mine.jpg")" "error own|"
t "... as it was" "$(cmp "$C/Mine.jpg" "$D/mine" 2>&1)" ""
t "and a .png" "$(get --get snes X "$C/Mine too.jpg")" "error own|"
t "... without a picture next to it" "$(ls "$C" | grep "^Mine too")" "Mine too.png"
t "no picture is lost when the new one does not come" \
	"$(COVERS_FAKE=x "$BIN" --replace --get snes X "$C/Mine too.jpg" 2> /dev/null | tail -n 1; ls "$C" | grep "^Mine too")" \
	"error network
Mine too.png"
t "after the question the .jpg is the new one" "$(get --replace --get snes X "$C/Mine.jpg")" "GET|ok 1|"
t "... marked as chosen" "$(get --get snes X "$C/Mine.jpg")" "GET|ok 1|"
t "and it takes the place of the .png" "$(get --replace --get snes X "$C/Mine too.jpg"; ls "$C" | grep "^Mine too")" \
	"GET|ok 1|Mine too.jpg"
t "a downloaded picture is changed without a question" "$(get --get snes X "$C/Star Quest 2.jpg")" "GET|ok 1|"

# a full card
export COVERS_FAKE_FREE=1000000
t "Choose cover on a full card says so" "$(COVERS_FAKE=. "$BIN" --get snes X "$C/Full.jpg" 2> "$D/err")" "error nospace"
unset COVERS_FAKE_FREE
# no file of more than 0 bytes: as when the last room goes while it is written
t "a picture that cannot be written is an error" "$(trap '' XFSZ; ulimit -f 0; COVERS_FAKE=. "$BIN" --get snes X \
	"$C/Full.jpg" 2> /dev/null | tail -n 1)" "error write"
t "nothing is left of it" "$(ls "$C" | grep Full)" ""
exit $FAIL
