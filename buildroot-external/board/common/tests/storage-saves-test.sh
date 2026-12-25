#!/bin/sh
# Test of the saves "rsos-storage sd-full" brings from the internal memory to
# the microSD (merge_saves in board/retrostone2/rootfs-overlay/usr/bin/
# rsos-storage): the newest copy wins, the other one is kept in old-saves/.
# Plain folders, no disks; with BusyBox sh and tools when available (this
# script starts itself again with it). Run from anywhere:
#   sh storage-saves-test.sh
if [ -z "${RSOS_TEST_SH:-}" ]; then
	RSOS_TEST_SH="sh"
	command -v busybox > /dev/null 2>&1 && RSOS_TEST_SH="busybox sh"
	export RSOS_TEST_SH
	exec $RSOS_TEST_SH "$0"
fi
SCRIPT=$(cd "$(dirname "$0")/../../retrostone2/rootfs-overlay/usr/bin" && pwd)/rsos-storage
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
export RSOS_RUN="$W/run" RSOS_KMSG="$W/kmsg" RSOS_DATA_MNT="$W/none"
E=$W/emmc
C=$W/card
# its functions, not its commands
sed '/^# -* main$/,$d' "$SCRIPT" > "$W/lib.sh"
. "$W/lib.sh"
command -v fsync > /dev/null 2>&1 || fsync() { sync "$1"; }

pass=0
fail=0
check() { if eval "$2"; then echo "  ok: $1"; pass=$((pass + 1)); else echo "  FAIL: $1"; fail=$((fail + 1)); fi; }
start() {
	echo "== $1"
	rm -rf "$E" "$C"
	mkdir -p "$E/saves" "$E/states" "$C"
}
OLDER=202601011200.00
NEWER=202606011200.00
save() { # <root>/<path> <date> <content>
	mkdir -p "${1%/*}"
	echo "$3" > "$1"
	touch -t "$2" "$1"
}
merge() { merge_saves "$E" "$C" > "$W/out" 2>&1; }
is() { [ "$(cat "$1" 2> /dev/null)" = "$2" ]; }
files() { (cd "$1" && find . -type f | LC_ALL=C sort | tr '\n' ' '); }

start "the microSD has the newer save (the bug: it was overwritten)"
save "$E/saves/snes/Zelda.srm" $OLDER emmc
save "$C/saves/snes/Zelda.srm" $NEWER card
merge
check "the newer save stays" 'is "$C/saves/snes/Zelda.srm" card'
check "the older one is in old-saves/1" 'is "$C/old-saves/1/saves/snes/Zelda.srm" emmc'
check "the internal memory is not touched" 'is "$E/saves/snes/Zelda.srm" emmc && [ "$(files "$E")" = "./saves/snes/Zelda.srm " ]'
merge
check "a second run keeps nothing twice" '[ ! -e "$C/old-saves/2" ]'

start "the internal memory has the newer save"
save "$E/saves/snes/Zelda.srm" $NEWER emmc
save "$C/saves/snes/Zelda.srm" $OLDER card
merge
check "it is copied, with its date" 'is "$C/saves/snes/Zelda.srm" emmc && [ ! "$C/saves/snes/Zelda.srm" -nt "$E/saves/snes/Zelda.srm" ]'
check "the card's is in old-saves/1" 'is "$C/old-saves/1/saves/snes/Zelda.srm" card'

start "saves of one side only, identical saves"
save "$E/saves/nes/Dr. Mario.srm" $OLDER a
save "$C/saves/nes/Metroid.srm" $OLDER b
save "$E/saves/nes/It's [!] 100%.srm" $OLDER c
save "$C/saves/nes/It's [!] 100%.srm" $NEWER c
merge
check "both sides' saves are on the card, nothing in old-saves" \
	'[ "$(files "$C")" = "./saves/nes/Dr. Mario.srm ./saves/nes/It'\''s [!] 100%.srm ./saves/nes/Metroid.srm " ]'

start "the longest name a save can have"
long=$(printf '%0247d' 0)
save "$E/saves/nes/$long.srm" $NEWER emmc
save "$C/saves/nes/$long.srm" $OLDER card
merge
rc=$?
check "copied, the card's kept" '[ $rc = 0 ] && is "$C/saves/nes/$long.srm" emmc && is "$C/old-saves/1/saves/nes/$long.srm" card'

start "a wrong date"
save "$E/saves/gb/A.srm" 198001010000.00 emmc
save "$C/saves/gb/A.srm" 198001010000.02 card
save "$E/saves/gb/B.srm" $NEWER emmc
save "$C/saves/gb/B.srm" 203701010000.00 card
merge
check "2 seconds are not newer: the system in use wins, the card's is kept" \
	'is "$C/saves/gb/A.srm" emmc && is "$C/old-saves/1/saves/gb/A.srm" card'
check "a date in the future wins, the other is kept" \
	'is "$C/saves/gb/B.srm" card && is "$C/old-saves/1/saves/gb/B.srm" emmc'

start "the files of a save come from one side"
save "$E/saves/gb/Gold.srm" $NEWER emmc
save "$C/saves/gb/Gold.srm" $OLDER card
save "$C/saves/gb/Gold.rtc" $OLDER card
save "$E/saves/gb/Silver.srm" $OLDER same
save "$C/saves/gb/Silver.srm" $OLDER same
save "$E/saves/gb/Silver.rtc" $OLDER emmc
save "$C/saves/gb/Silver.rtc" $NEWER card
save "$E/saves/gb/Red.srm" $OLDER emmc
save "$E/saves/gb/Red.srm.bak" 203701010000.00 emmc
save "$C/saves/gb/Red.srm" $NEWER card
save "$E/saves/gb/Red v1.1.srm" $NEWER emmc
save "$C/saves/gb/Red v1.1.srm" $OLDER card
merge
check "no old .rtc next to a new .srm" 'is "$C/saves/gb/Gold.srm" emmc && [ ! -e "$C/saves/gb/Gold.rtc" ]'
check "the old .srm and .rtc are kept together" \
	'is "$C/old-saves/1/saves/gb/Gold.srm" card && is "$C/old-saves/1/saves/gb/Gold.rtc" card'
check "the same .srm, another .rtc: both kept" 'is "$C/saves/gb/Silver.rtc" card &&
	is "$C/old-saves/1/saves/gb/Silver.srm" same && is "$C/old-saves/1/saves/gb/Silver.rtc" emmc'
check "the date of a .bak does not count" 'is "$C/saves/gb/Red.srm" card && [ ! -e "$C/saves/gb/Red.srm.bak" ]'
check "a name with a dot is another game" 'is "$C/saves/gb/Red v1.1.srm" emmc'

start "a game's files in upper and lower case (the same name on exFAT)"
save "$E/saves/gb/Gold.srm" $NEWER emmc
save "$C/saves/gb/gold.srm" $OLDER card
save "$C/saves/gb/gold.rtc" $OLDER card
merge
check "one save: no old .rtc next to the new .srm" 'is "$C/saves/gb/Gold.srm" emmc && [ ! -e "$C/saves/gb/gold.rtc" ] &&
	is "$C/old-saves/1/saves/gb/gold.srm" card && is "$C/old-saves/1/saves/gb/gold.rtc" card'

start "a file on one side, a folder of that name on the other"
save "$E/saves/doom/Doom1" $NEWER emmc
save "$C/saves/doom/Doom1/a.dsg" $OLDER card
save "$E/saves/doom/Doom2/a.dsg" $NEWER emmc
save "$C/saves/doom/Doom2" $OLDER card
merge
rc=$?
check "a failure, the card's stay, nothing hidden in the folder" \
	'[ $rc = 1 ] && [ "$(files "$C")" = "./saves/doom/Doom1/a.dsg ./saves/doom/Doom2 " ] && is "$C/saves/doom/Doom2" card'

start "states: each slot with its picture and its .sram"
for x in "" .png .sram; do
	save "$E/states/gb/Gold.state.auto$x" $NEWER emmc
	save "$C/states/gb/Gold.state.auto$x" $OLDER card
	save "$E/states/gb/Gold.state1$x" $OLDER emmc
	save "$C/states/gb/Gold.state1$x" $NEWER card
done
save "$C/states/gb/Gold.state2" $OLDER card
save "$E/states/gb/Gold.state3" $OLDER emmc
merge
check "the newest of each slot, whole" 'for x in "" .png .sram; do
	is "$C/states/gb/Gold.state.auto$x" emmc && is "$C/old-saves/1/states/gb/Gold.state.auto$x" card &&
	is "$C/states/gb/Gold.state1$x" card && is "$C/old-saves/1/states/gb/Gold.state1$x" emmc || break; done'
check "the slots of one side only are all there" \
	'is "$C/states/gb/Gold.state2" card && is "$C/states/gb/Gold.state3" emmc'

start "folders, shared memory cards"
save "$E/saves/doom/Doom1/prbmsav0.dsg" $NEWER emmc
save "$C/saves/doom/Doom1/prbmsav0.dsg" $OLDER card
save "$C/saves/doom/Doom1/prbmsav1.dsg" $OLDER card
save "$E/saves/dos/Keen.pure.zip" $OLDER emmc
save "$C/saves/dos/Keen.pure.zip" $NEWER card
save "$E/saves/psx/pcsx-card1.mcd" $OLDER emmc
save "$C/saves/psx/pcsx-card1.mcd" $NEWER card
save "$E/saves/psx/pcsx-card2.mcd" $NEWER emmc
save "$C/saves/psx/pcsx-card2.mcd" $OLDER card
save "$E/saves/arcade/mame2003-plus/hi/pacman.hi" $NEWER emmc
save "$C/saves/arcade/mame2003-plus/hi/pacman.hi" $OLDER card
save "$E/saves/arcade/mame2003-plus/hi/galaga.hi" $OLDER emmc
save "$C/saves/arcade/mame2003-plus/hi/galaga.hi" $NEWER card
merge
check "a game's folder comes from one side" 'is "$C/saves/doom/Doom1/prbmsav0.dsg" emmc &&
	[ ! -e "$C/saves/doom/Doom1/prbmsav1.dsg" ] && is "$C/old-saves/1/saves/doom/Doom1/prbmsav1.dsg" card'
check "DOSBox's archive, each memory card" 'is "$C/saves/dos/Keen.pure.zip" card &&
	is "$C/saves/psx/pcsx-card1.mcd" card && is "$C/saves/psx/pcsx-card2.mcd" emmc'
check "the arcade cores' shared folder: per game" 'is "$C/saves/arcade/mame2003-plus/hi/pacman.hi" emmc &&
	is "$C/saves/arcade/mame2003-plus/hi/galaga.hi" card'

# Every write goes through put_file, every removal through rm: stand-ins that
# stop there, or write no more.
eval "real_$(sed -n '/^put_file()/,/^}/p' "$W/lib.sh")"
start "a power cut at every step, then a second run"
step=0
while :; do
	rm -rf "$E" "$C"
	save "$E/saves/gb/Gold.srm" $NEWER emmc
	save "$E/saves/gb/Gold.sav" $NEWER emmc
	save "$C/saves/gb/Gold.srm" $OLDER card
	save "$C/saves/gb/Gold.rtc" $OLDER card
	save "$C/saves/gb/Gold.sav" $OLDER card
	(
		n=0
		cut() { # half a file under the temporary name, then nothing more
			n=$((n + 1))
			[ $n -le $step ] || { [ -z "$1" ] || { mkdir -p "${1%/*}" && echo half > "${1%/*}/save.copying"; }; exit 9; }
		}
		put_file() { cut "$2" && real_put_file "$@"; }
		rm() {
			case "$*" in *Gold*) cut "" ;; esac
			command rm "$@"
		}
		merge
	)
	rc=$?
	[ $rc = 9 ] || break
	for f in srm rtc sav; do
		s=$C/saves/gb/Gold.$f
		k=$C/old-saves/1/saves/gb/Gold.$f
		is "$s" emmc || is "$s" card || [ ! -e "$s" ] || { echo "step $step: $s is damaged"; rc=1; }
		is "$s" card || is "$k" card || { echo "step $step: the card's .$f is lost"; rc=1; }
	done
	merge
	[ "$(files "$C/saves")" = "./gb/Gold.sav ./gb/Gold.srm " ] && is "$C/saves/gb/Gold.srm" emmc &&
		is "$C/saves/gb/Gold.sav" emmc || { echo "step $step: $(files "$C/saves")"; rc=1; }
	# whole in one place
	whole=
	for o in "$C"/old-saves/[0-9]*; do
		is "$o/saves/gb/Gold.srm" card && is "$o/saves/gb/Gold.rtc" card && is "$o/saves/gb/Gold.sav" card && whole=1
	done
	[ -n "$whole" ] || { echo "step $step: the card's save is not whole in old-saves"; rc=1; }
	[ $rc = 9 ] || break
	step=$((step + 1))
done
check "$step cuts: never a half file, never mixed after the second run" '[ $rc = 0 ] && [ $step = 6 ]'

start "no room to keep the older copy"
save "$E/saves/gb/A.srm" $NEWER emmc
save "$C/saves/gb/A.srm" $OLDER card
save "$E/saves/gb/B.srm" $OLDER emmc
save "$C/saves/gb/B.srm" $NEWER card
save "$E/saves/gb/C.srm" $NEWER emmc
(
	put_file() { case "$2" in */old-saves/*) return 1 ;; esac; real_put_file "$@"; }
	merge
)
rc=$?
check "the card's save is not overwritten, and the caller knows" 'is "$C/saves/gb/A.srm" card && [ $rc = 1 ]'
check "the others are done" 'is "$C/saves/gb/B.srm" card && is "$C/saves/gb/C.srm" emmc'
rm -f "$E/saves/gb/A.srm"
(
	put_file() { case "$2" in */old-saves/*) return 1 ;; esac; real_put_file "$@"; }
	merge
)
rc=$?
check "nothing to overwrite: not a failure" '[ $rc = 0 ]'

start "old-saves does not grow without limit"
i=1
while [ $i -le 8 ]; do
	save "$E/saves/gb/A.srm" 20260${i}011200.00 "emmc $i"
	merge
	i=$((i + 1))
done
check "the last 5 are kept" '[ "$(ls "$C/old-saves" | tr "\n" " ")" = "3 4 5 6 7 README.txt " ] &&
	is "$C/old-saves/7/saves/gb/A.srm" "emmc 7"'

save "$C/saves/gb/A.srm" $OLDER "emmc 3"      # taken back from old-saves/3, which this run removes
save "$E/saves/gb/A.srm" $NEWER "emmc 9"
save "$E/saves/gb/B.srm" $NEWER emmc
save "$C/saves/gb/B.srm" $OLDER card
merge
check "a copy is never only in a folder that is removed" \
	'[ -n "$(find "$C" -type f -exec grep -lx "emmc 3" {} \;)" ]'
before=$(files "$C/old-saves")
i=1
while [ $i -le 6 ]; do
	save "$C/saves/gb/C.srm" $OLDER card
	save "$E/saves/gb/C.srm" $NEWER emmc
	(
		put_file() { case "$2" in */old-saves/*) mkdir -p "${2%/*}"; return 1 ;; esac; real_put_file "$@"; }
		merge
	)
	i=$((i + 1))
done
check "runs without room to keep a copy do not use up the 5" '[ "$(files "$C/old-saves")" = "$before" ]'

echo "storage saves: $pass passed, $fail failed ($RSOS_TEST_SH)"
[ "$fail" = 0 ]
