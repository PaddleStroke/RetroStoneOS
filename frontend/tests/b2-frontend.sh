#!/bin/sh
# b2-frontend.sh FRONTEND TESTCORE WORKDIR LOCALE_DIR BOARD_INI
#
# Batch 2 through the real rsos-frontend main loop, headless (as
# check-frontend): the play time saved in gamedb, the game switcher's
# relaunch (the child asks for another game, the menu launches it resumed),
# Resume on boot (always / never / ask with its 4 choices), per-game scaling
# and CPU profile (game options -> the game's arguments; the in-game menu ->
# gamedb), Hide and Delete (with the saves question, NO by default). Review
# B2: Start fresh moves the auto state aside, Delete keeps saves another ROM
# shares, the log caps, the storage problem screen (/run/rsos/data-problem).
set -u
FE=$1
CORE=$2
W=$3
LOC=$4
BOARD=$5
HERE=$(cd "$(dirname "$0")/.." && pwd)
fails=0

ok() { echo "  ok    $*"; }
bad() { echo "  FAIL  $*"; fails=$((fails + 1)); }
t() {
	d=$1
	shift
	if "$@"; then ok "$d"; else bad "$d"; fi
}

rm -rf "$W"
mkdir -p "$W/data/roms/nes" "$W/data/rsos" "$W/data/bios" "$W/data/saves/nes" "$W/data/states/nes" \
	"$W/usr/share/rsos/cores" "$W/dev/input" "$W/run/rsos" "$W/tmp" "$W/media" "$W/sys/block" \
	"$W/sys/class/power_supply/axp20x-battery" "$W/sys/class/power_supply/axp20x-ac" "$W/etc/rsos"
cp "$BOARD" "$W/etc/rsos/board.ini"
printf 'language = en\n' > "$W/data/rsos/settings.ini"
for g in "Alpha Quest" "Bravo Run" "Charlie" "Delta"; do
	printf 'NES\032%s' "$g" > "$W/data/roms/nes/$g.nes"
done
printf '[core]\nid = fceumm\ndisplay_name = Test core\nlibrary = %s\nsystems = nes\nextensions = nes\n' \
	"$CORE" > "$W/usr/share/rsos/cores/fceumm.ini"
(cd "$W/sys/class/power_supply/axp20x-battery" && printf '1\n' > present && printf 'Discharging\n' > status &&
	printf '80\n' > capacity && printf '3900000\n' > voltage_now && printf '300000\n' > current_now &&
	printf 'Battery\n' > type)
(cd "$W/sys/class/power_supply/axp20x-ac" && printf '0\n' > online && printf 'Mains\n' > type)
printf 'key\n' > "$W/run/rsos/bootreason"

LOG=$W/run/rsos/frontend.log
GLOG=$W/run/rsos/game.log
DB=$W/data/rsos/gamedb.tsv
SET=$W/data/rsos/settings.ini
RESUME=$W/data/rsos/resume.ini
run() {
	rm -f "$LOG" "$GLOG"
	"$FE" --headless --root "$W" --res "$HERE/third_party" --themes "$HERE/themes" --locale "$LOC" \
		--run-ms 25000 --script "$1" > /dev/null 2>&1
	! grep -q 'EXPECT FAILED' "$LOG" || { grep 'EXPECT FAILED' "$LOG" | head -3; return 1; }
}
setting() { # setting key value
	sed -i "/^$1 *=/d" "$SET"
	printf '%s = %s\n' "$1" "$2" >> "$SET"
}
dbcol() { # dbcol rel column -> the value
	awk -F '\t' -v r="$1" -v c="$2" '$2 == r { print $c }' "$DB"
}

echo "b2-frontend: play time (a slow game of ~2.5 s), saved in gamedb.tsv"
RSOS_TESTCORE=slow run "wait:300 a wait:500 expect:game=Alpha_Quest a wait:3500 expect:list term"
t "the run" [ $? = 0 ]
pt=$(dbcol "Alpha Quest.nes" 7)
t "Alpha Quest: ${pt:-none} s of play in column 7" sh -c "[ ${pt:-0} -ge 2 ] && [ ${pt:-0} -le 5 ]"
t "added as the game reported it" grep -q 'ui: play time Alpha Quest.nes: +[0-9]* s' "$LOG"

echo "b2-frontend: the game switcher: the child picks entry 1, the menu launches it resumed"
setting autosave_exit 0      # the switch saves the game it leaves anyway
RSOS_TEST_GAME_ARGS_ONCE="--switcher-pick 1" run "wait:300 a wait:500 down expect:game=Bravo_Run a wait:2500 \
	expect:list term"
t "the run" [ $? = 0 ]
t "the switcher file listed the recent games" grep -q 'Alpha Quest' "$W/run/rsos/switcher.tsv"
t "Bravo Run ended with the switch (exit 6)" grep -q 'game ended: status 6, exit 6' "$LOG"
t "Bravo Run saved when left (auto-save on exit is off)" [ -s "$W/data/states/nes/Bravo Run.state.auto" ]
t "the menu launched Alpha Quest next" grep -q 'switcher: Bravo Run -> Alpha Quest' "$LOG"
t "resumed from its auto state" sh -c "grep -q 'game switcher: launching \"Alpha Quest\", resuming' '$LOG' && \
	grep -q 'load state .*Alpha Quest.state.auto (.*): ok' '$GLOG'"
t "both recorded as played" sh -c "[ \$(awk -F '\t' '\$2 == \"Bravo Run.nes\" { print \$5 }' '$DB') -ge 1 ]"

write_resume() {
	cat > "$RESUME" <<EOF
name = Alpha Quest
system = nes
rom = $W/data/roms/nes/Alpha Quest.nes
core = fceumm
core_path = $CORE
core_source = default
reason = user
state = $W/data/states/nes/Alpha Quest.state.auto
EOF
}

echo "b2-frontend: Resume on boot = ask: the 4 choices; ALWAYS RESUME resumes and saves the setting"
[ -s "$W/data/states/nes/Alpha Quest.state.auto" ] || printf 'x' > "$W/data/states/nes/Alpha Quest.state.auto"
write_resume
run "wait:500 expect:dialog:Resume_Alpha_Quest?|RESUME down expect:|ALWAYS_RESUME a wait:2000 \
	expect:toast=Setting_saved term"
t "the run" [ $? = 0 ]
t "resume_boot = always saved" grep -q '^resume_boot *= *always$' "$SET"
t "the game resumed" grep -q 'load state .*Alpha Quest.state.auto (.*): ok' "$GLOG"
t "the offer is gone" [ ! -e "$RESUME" ]

echo "b2-frontend: Resume on boot = always: no dialog, the game at once"
write_resume
run "wait:2000 expect:carousel term"
t "the run" [ $? = 0 ]
t "resumed without a dialog" sh -c "grep -q 'resume_boot always, resuming' '$LOG' && \
	grep -q 'launch Alpha Quest .*resuming (boot offer)' '$LOG'"

echo "b2-frontend: Resume on boot = never: the menu, the auto state kept"
setting resume_boot never
write_resume
run "wait:800 expect:carousel term"
t "the run" [ $? = 0 ]
t "no game, the offer dropped, the state kept" sh -c "grep -q 'resume_boot never' '$LOG' && \
	! grep -q 'launch Alpha Quest' '$LOG' && [ ! -e '$RESUME' ] && [ -s '$W/data/states/nes/Alpha Quest.state.auto' ]"

echo "b2-frontend: ask again, NEVER ASK: fresh start (the menu), saved"
setting resume_boot ask
write_resume
run "wait:500 expect:dialog:Resume_Alpha_Quest? down right expect:|NEVER_ASK a wait:300 expect:carousel term"
t "the run" [ $? = 0 ]
t "resume_boot = never saved, no launch" sh -c "grep -q '^resume_boot *= *never$' '$SET' && \
	! grep -q 'launch Alpha Quest' '$LOG'"
t "NEVER ASK keeps the auto state (the launch prompt offers it)" [ -s "$W/data/states/nes/Alpha Quest.state.auto" ]
setting resume_boot ask

ST="$W/data/states/nes/Alpha Quest.state.auto"
echo "b2-frontend: review: START FRESH (and B) at boot move the auto state aside (.state.auto.old)"
printf 'older' > "$ST.old"
write_resume
run "wait:500 expect:dialog:Resume_Alpha_Quest? right expect:|START_FRESH a wait:300 expect:carousel term"
t "the run" [ $? = 0 ]
t "START FRESH: .state.auto moved to .state.auto.old (the older .old replaced)" sh -c "[ ! -e '$ST' ] && \
	[ -s '$ST.old' ] && [ \"\$(cat '$ST.old')\" != older ] && grep -q 'start fresh: .* moved aside' '$LOG'"
mv "$ST.old" "$ST"
write_resume
run "wait:500 expect:dialog:Resume_Alpha_Quest? b wait:300 expect:carousel term"
t "B: the same" sh -c "[ ! -e '$ST' ] && [ -s '$ST.old' ]"
mv "$ST.old" "$ST"
echo "b2-frontend: review: START FRESH in the launch prompt: the same, then the game starts fresh"
run "wait:300 a wait:500 expect:game=Alpha_Quest a wait:300 expect:dialog:Resume_where_you_left_off? right \
	expect:|START_FRESH a wait:1500 expect:list term"
t "the run" [ $? = 0 ]
t "moved aside, the game did not load it" sh -c "[ -s '$ST.old' ] && grep -q 'start fresh: .* moved aside' '$LOG' && \
	! grep -q 'load state' '$GLOG'"
rm -f "$ST"
mv "$ST.old" "$ST"

echo "b2-frontend: per-game scaling and CPU profile (game options), applied at launch"
run "wait:300 a wait:500 expect:game=Alpha_Quest select wait:300 down down down expect:|Scaling right \
	down expect:|CPU_profile right b wait:300 a wait:500 expect:dialog:Resume a wait:1500 expect:list term"
t "the run" [ $? = 0 ]
t "gamedb: aspect, performance" sh -c "[ \"\$(awk -F '\t' '\$2 == \"Alpha Quest.nes\" { print \$9 \",\" \$10 }' '$DB')\" = aspect,performance ]"
t "the game got --scale aspect and its CPU profile" grep -q 'scaling: aspect (--scale), cpu profile: performance' "$GLOG"
t "the menu applied the profile" grep -q 'ui: CPU profile performance' "$LOG"

echo "b2-frontend: scaling changed in the in-game menu: saved for the game"
RSOS_TEST_GAME_ARGS_ONCE="--menu-script sel=Scaling,r" run "wait:300 a wait:500 a wait:500 a wait:1500 \
	expect:list term"
t "the run" [ $? = 0 ]
t "gamedb: integer" [ "$(dbcol "Alpha Quest.nes" 9)" = integer ]
t "reported by the game" grep -q 'game setting scale = integer (saved for Alpha Quest)' "$LOG"

echo "b2-frontend: Stick as D-pad switched on in the in-game menu: saved for the system, on at the next start"
RSOS_TEST_GAME_ARGS_ONCE="--menu-script sel=Controls,a,sel=Stick,r" run "wait:300 a wait:500 a wait:500 a wait:1500 \
	expect:list term"
t "the run" [ $? = 0 ]
t "settings.ini: for nes" grep -q '^stick_dpad.nes *= *1$' "$SET"
run "wait:300 a wait:500 a wait:500 a wait:1500 expect:list term"
t "the next start" grep -q 'the left stick presses the d-pad (stick_dpad.nes)' "$GLOG"
sed -i '/^stick_dpad/d' "$SET"

echo "b2-frontend: Hide this game: gone from the list, and at the next start"
run "wait:300 a wait:500 down expect:game=Bravo_Run select wait:300 down down down down down down \
	expect:|Hide_this_game a wait:300 expect:toast=Game_hidden expect:game=Charlie term"
t "the run" [ $? = 0 ]
t "gamedb: hidden" [ "$(dbcol "Bravo Run.nes" 8)" = 1 ]
run "wait:300 a wait:500 down expect:game=Charlie term"
t "not listed at the next start" [ $? = 0 ]
setting show_hidden 1
run "wait:300 a wait:500 down expect:game=Bravo_Run term"
t "listed again with Show hidden games" [ $? = 0 ]
setting show_hidden 0

echo "b2-frontend: Delete this game: the file, then the saves question (NO by default)"
printf 'SRAM' > "$W/data/saves/nes/Charlie.srm"
printf 'ST' > "$W/data/states/nes/Charlie.state1"
printf 'P' > "$W/data/states/nes/Charlie.state1.png"
printf 'SRAM' > "$W/data/saves/nes/Delta.srm"
run "wait:300 a wait:500 down expect:game=Charlie select wait:300 down down down down down down down \
	expect:|Delete_this_game a wait:300 expect:dialog:Delete_\"Charlie.nes\"_from_the_SD_card? expect:|CANCEL left \
	expect:|DELETE a wait:300 expect:dialog:Also_delete_its_saves expect:|NO right expect:|YES a wait:300 \
	expect:toast=Game_and_saves_deleted term"
t "the run" [ $? = 0 ]
t "Charlie: the ROM, its SRAM, its state and thumbnail deleted" sh -c "[ ! -e '$W/data/roms/nes/Charlie.nes' ] && \
	[ ! -e '$W/data/saves/nes/Charlie.srm' ] && [ ! -e '$W/data/states/nes/Charlie.state1' ] && \
	[ ! -e '$W/data/states/nes/Charlie.state1.png' ]"
run "wait:300 a wait:500 down expect:game=Delta select wait:300 down down down down down down down a wait:300 \
	left a wait:300 expect:dialog:Also_delete expect:|NO a wait:300 expect:toast=Game_deleted term"
t "the run" [ $? = 0 ]
t "Delta: the ROM deleted, NO kept its SRAM" sh -c "[ ! -e '$W/data/roms/nes/Delta.nes' ] && \
	[ -s '$W/data/saves/nes/Delta.srm' ]"
run "wait:300 a wait:500 select wait:300 down down down down down down down a wait:300 \
	expect:dialog:Delete expect:|CANCEL a wait:300 expect:menu:Alpha_Quest a wait:300 b wait:300 expect:menu:Alpha_Quest \
	b wait:300 expect:list term"
rc=$?
t "CANCEL (selected) and B delete nothing" sh -c "[ $rc = 0 ] && [ -e '$W/data/roms/nes/Alpha Quest.nes' ]"

echo "b2-frontend: Rename this game: the saves follow the name the game process uses"
# (Zelda.zip holds only Zelda.nes, uncompressed)
zelda_zip() {
	{
		printf 'PK\003\004\024\000\000\000\000\000\000\000\041\000\027\317\346\045\011\000\000\000\011\000\000'
		printf '\000\011\000\000\000Zelda.nesNES\032ZeldaPK\001\002\024\000\024\000\000\000\000\000\000\000\041'
		printf '\000\027\317\346\045\011\000\000\000\011\000\000\000\011\000\000\000\000\000\000\000\000\000\000'
		printf '\000\200\001\000\000\000\000Zelda.nesPK\005\006\000\000\000\000\001\000\001\0007\000\000\0000'
		printf '\000\000\000\000\000'
	} > "$W/data/roms/nes/Zelda.zip"
}
saves() { # saves NAME: its save and state
	printf 'SRAM' > "$W/data/saves/nes/$1.srm"
	printf 'ST' > "$W/data/states/nes/$1.state1"
}
# the keyboard opens on "q", after the name: Zelda -> Zeldaq
RENAME="select wait:300 up up up up expect:|Rename_this_game a wait:300 a wait:200 start wait:500 term"
zelda_zip
saves Zelda
run "wait:300 a wait:500 up expect:game=Zelda $RENAME"
t "the run" [ $? = 0 ]
t "a zip the menu unpacks: the saves keep the name of the game in it" sh -c "cd '$W/data' && \
	[ -e roms/nes/Zeldaq.zip ] && [ -s saves/nes/Zelda.srm ] && [ -s states/nes/Zelda.state1 ] && \
	[ ! -e saves/nes/Zeldaq.srm ]"
rm -f "$W/data/roms/nes/"Zelda*
printf 'NES\032Zelda' > "$W/data/roms/nes/Zelda.nes"
mkdir -p "$W/data/roms/nes/copy"
cp "$W/data/roms/nes/Zelda.nes" "$W/data/roms/nes/copy/Zelda.nes"
rm -f "$W/data/saves/nes/"Zelda* "$W/data/states/nes/"Zelda*
saves Zelda
mkdir "$W/data/saves/nes/Zelda"          # as Doom's
printf 'DSG' > "$W/data/saves/nes/Zelda/prbmsav0.dsg"
run "wait:300 a wait:500 up expect:game=Zelda $RENAME"
t "the run" [ $? = 0 ]
t "one of two copies: each has the saves" sh -c "cd '$W/data' && [ \$(find roms/nes -name Zeldaq.nes | wc -l) = 1 ] && \
	[ \$(find roms/nes -name Zelda.nes | wc -l) = 1 ] && for n in Zelda Zeldaq; do \
	[ \"\$(cat saves/nes/\$n.srm)\" = SRAM ] && [ \"\$(cat states/nes/\$n.state1)\" = ST ] && \
	[ \"\$(cat saves/nes/\$n/prbmsav0.dsg)\" = DSG ] || exit 1; done"
rm -rf "$W/data/saves/nes/Zelda" "$W/data/saves/nes/Zeldaq"
rm -f "$W/data/roms/nes/"Zelda* "$W/data/roms/nes/copy/"* "$W/data/saves/nes/"Zelda* "$W/data/states/nes/"Zelda*
printf 'NES\032Zelda' > "$W/data/roms/nes/Zelda.nes"
zelda_zip
long=$(printf '%090d' 0 | sed 's/0/ア/g')
if mv "$W/data/roms/nes/Zelda.zip" "$W/data/roms/nes/copy/$long.zip" 2> /dev/null; then
	saves Zelda
	run "wait:300 a wait:500 up up expect:game=Zelda $RENAME"
	t "the run" [ $? = 0 ]
	t "270 bytes of kana.zip holds Zelda.nes too: each has the saves" [ -s "$W/data/saves/nes/Zelda.srm" -a \
		-s "$W/data/saves/nes/Zeldaq.srm" ]
	rm -f "$W/data/roms/nes/"Zelda* "$W/data/roms/nes/copy/"* "$W/data/saves/nes/"Zelda* "$W/data/states/nes/"Zelda*
	printf 'NES\032Zelda' > "$W/data/roms/nes/Zelda.nes"
else
	rm -f "$W/data/roms/nes/Zelda.zip"
	echo "  skip  a file name over 255 bytes (only on exFAT)"
fi
cp "$W/data/roms/nes/Zelda.nes" "$W/data/roms/nes/copy/Zelda.nes"
saves Zelda
ln -s missing "$W/data/states/nes/Zelda.state2"       # cannot be copied, as on a full card
run "wait:300 a wait:500 up expect:game=Zelda select wait:300 up up up up a wait:300 a wait:200 start wait:500 \
	expect:dialog:The_game_could_not_be_renamed term"
t "the run" [ $? = 0 ]
t "a copy that fails: not renamed, nothing half copied" sh -c "cd '$W/data' && \
	[ \$(find roms/nes -name Zelda.nes | wc -l) = 2 ] && [ ! -e saves/nes/Zeldaq.srm ] && \
	[ -s saves/nes/Zelda.srm ] && [ -s states/nes/Zelda.state1 ]"
rm -f "$W/data/states/nes/Zelda.state2"
mv "$W/data/roms/nes/copy/Zelda.nes" "$W/data/roms/nes/copy/Zeldaq.nes"
printf 'Q' > "$W/data/saves/nes/Zeldaq.srm"
rm -f "$W/data/saves/nes/Zelda.srm" "$W/data/states/nes/Zelda.state1"
run "wait:300 a wait:500 up up expect:game=Zelda select wait:300 up up up up a wait:300 a wait:200 start wait:500 \
	expect:dialog:Another_game_already_has_this_name term"
t "the run" [ $? = 0 ]
t "the new name is the save name of another game: not renamed" [ -e "$W/data/roms/nes/Zelda.nes" ]
rm -rf "$W/data/roms/nes/copy"
rm -f "$W/data/roms/nes/"Zelda* "$W/data/saves/nes/"Zelda* "$W/data/states/nes/"Zelda*

echo "b2-frontend: Rename this game: a .cue and the track it lists are one game (there, a new save, and back)"
mkdir -p "$W/data/roms/psx" "$W/data/saves/psx"
printf '[core]\nid = pcsx_rearmed\nlibrary = %s\nsystems = psx\nextensions = cue\n' \
	"$CORE" > "$W/usr/share/rsos/cores/pcsx_rearmed.ini"
{
	yes 'REM a long list' | head -n 2000
	printf 'FILE "GAME.WAV" WAVE\r\n'
} > "$W/data/roms/psx/Game.cue"
printf 'WAV' > "$W/data/roms/psx/Game.wav"      # (a .wav is never a game of the list itself)
printf 'OLD' > "$W/data/saves/psx/Game.srm"
run "wait:300 right wait:500 a wait:500 expect:game=Game $RENAME"
t "the run" [ $? = 0 ]
printf 'NEW' > "$W/data/saves/psx/Gameq.srm"
run "wait:300 right wait:500 a wait:500 expect:game=Gameq select wait:300 up up up up a wait:300 b wait:200 start \
	wait:500 term"
t "the run" [ $? = 0 ]
t "the new save came back with it" sh -c "[ -e '$W/data/roms/psx/Game.cue' ] && \
	[ \"\$(cat '$W/data/saves/psx/'*)\" = NEW ]"
sed -i 's/^extensions = cue/extensions = cue, m3u/' "$W/usr/share/rsos/cores/pcsx_rearmed.ini"
rm -f "$W/data/roms/psx/"* "$W/data/saves/psx/"*
mkdir -p "$W/data/roms/psx/other" "$W/data/roms/psx/discs"
printf 'discs/Gameq.cue\n' > "$W/data/roms/psx/Game.m3u"
printf 'x' > "$W/data/roms/psx/discs/Gameq.cue"
printf 'x' > "$W/data/roms/psx/other/Game - Final.cue"
printf 'FINAL' > "$W/data/saves/psx/Game - Final_save.adf"
run "wait:300 right wait:500 a wait:500 expect:game=Game $RENAME"
t "the run" [ $? = 0 ]
t "the save disk of a game in another folder stays" sh -c "[ -e '$W/data/roms/psx/Gameq.m3u' ] && \
	[ -e '$W/data/saves/psx/Game - Final_save.adf' ]"
mv "$W/data/roms/psx/Gameq.m3u" "$W/data/roms/psx/Game.m3u"
printf 'x' > "$W/data/roms/psx/Gameq.cue"
run "wait:300 right wait:500 a wait:500 expect:game=Game select wait:300 up up up up a wait:300 a wait:200 start \
	wait:500 expect:dialog:Another_game_already_has_this_name term"
t "the run" [ $? = 0 ]
t "discs/Gameq.cue of the list is not the game Gameq.cue: refused" [ -e "$W/data/roms/psx/Game.m3u" ]
rm -rf "$W/data/roms/psx" "$W/data/saves/psx" "$W/usr/share/rsos/cores/pcsx_rearmed.ini"

echo "b2-frontend: review: Delete a game whose save name another ROM shares (Echo.zip): the saves are kept"
printf 'NES\032Echo' > "$W/data/roms/nes/Echo.nes"
# (Echo.zip is listed too, as a second "Echo": the list orders games of the
# same name by file, so Echo.nes comes first on every filesystem)
printf 'PK-also-listed' > "$W/data/roms/nes/Echo.zip"
printf 'SRAM' > "$W/data/saves/nes/Echo.srm"
run "wait:300 a wait:500 down expect:game=Echo select wait:300 down down down down down down down \
	expect:|Delete_this_game a wait:300 expect:dialog:Delete_\"Echo.nes\" left expect:|DELETE a wait:300 \
	expect:dialog:Game_deleted._Its_saves_were_kept a wait:300 term"
t "the run" [ $? = 0 ]
t "Echo.nes deleted, Echo.srm kept (also Echo.zip's), said in the log" sh -c "[ ! -e '$W/data/roms/nes/Echo.nes' ] && \
	[ -s '$W/data/saves/nes/Echo.srm' ] && grep -q 'is also the save name of .*Echo.zip: kept' '$LOG'"
rm -f "$W/data/roms/nes/Echo.zip" "$W/data/saves/nes/Echo.srm"

echo "b2-frontend: Delete a zip: the saves named after the game in it go, not those with the zip's name"
# (holds only Zelda.nes, uncompressed)
{
	printf 'PK\003\004\024\000\000\000\000\000\000\000\041\000\027\317\346\045\011\000\000\000\011\000\000'
	printf '\000\011\000\000\000Zelda.nesNES\032ZeldaPK\001\002\024\000\024\000\000\000\000\000\000\000\041'
	printf '\000\027\317\346\045\011\000\000\000\011\000\000\000\011\000\000\000\000\000\000\000\000\000\000'
	printf '\000\200\001\000\000\000\000Zelda.nesPK\005\006\000\000\000\000\001\000\001\0007\000\000\0000'
	printf '\000\000\000\000\000'
} > "$W/data/roms/nes/Zip.zip"
printf 'PATCH' > "$W/data/roms/nes/Zelda.ips"          # no other game
printf 'SRAM' > "$W/data/saves/nes/Zelda.srm"
printf 'SRAM' > "$W/data/saves/nes/Zip.srm"
run "wait:300 a wait:500 up expect:game=Zip select wait:300 down down down down down down down \
	expect:|Delete_this_game a wait:300 expect:dialog:Delete_\"Zip.zip\" left expect:|DELETE a wait:300 \
	expect:dialog:Also_delete_its_saves right expect:|YES a wait:300 term"
t "the run" [ $? = 0 ]
t "Zelda.srm deleted with Zip.zip, Zip.srm kept" sh -c "cd '$W/data' && [ ! -e roms/nes/Zip.zip ] && \
	[ ! -e saves/nes/Zelda.srm ] && [ -e saves/nes/Zip.srm ]"
rm -f "$W/data/roms/nes/Zip.zip" "$W/data/roms/nes/Zelda.ips" "$W/data/saves/nes/"Z*

echo "b2-frontend: Delete a game that is also on another disk (Pro: the M.2 library): its saves are kept"
printf 'NES\032Echo' > "$W/data/roms/nes/Echo.nes"
mkdir -p "$W/m2/roms/nes"
cp "$W/data/roms/nes/Echo.nes" "$W/m2/roms/nes/Echo.nes"
printf 'm2 %s\n' "$W/m2" > "$W/run/rsos/libraries"
printf 'SRAM' > "$W/data/saves/nes/Echo.srm"
run "wait:300 a wait:500 down expect:game=Echo select wait:300 down down down down down down down \
	expect:|Delete_this_game a wait:300 expect:dialog:Delete_\"Echo.nes\" left expect:|DELETE a wait:300 \
	expect:dialog:Game_deleted._Its_saves_were_kept a wait:300 term"
t "the run" [ $? = 0 ]
t "Echo.nes deleted from the card, Echo.srm kept for the copy on the M.2 drive" sh -c "[ ! -e '$W/data/roms/nes/Echo.nes' ] && \
	[ -s '$W/data/saves/nes/Echo.srm' ] && grep -q 'is also the save name of .*/m2/roms/nes/Echo.nes: kept' '$LOG'"

echo "b2-frontend: the copy is called ECHO.nes: the same save on exFAT, which ignores the case"
cp "$W/m2/roms/nes/Echo.nes" "$W/data/roms/nes/Echo.nes"
mv "$W/m2/roms/nes/Echo.nes" "$W/m2/roms/nes/ECHO.nes"
run "wait:300 a wait:500 down expect:game=E select wait:300 down down down down down down down \
	expect:|Delete_this_game a wait:300 expect:dialog:Delete_\"Echo.nes\" left expect:|DELETE a wait:300 \
	expect:dialog:Game_deleted._Its_saves_were_kept a wait:300 term"
t "the run" [ $? = 0 ]
t "one deleted, Echo.srm kept for the other" sh -c "[ -s '$W/data/saves/nes/Echo.srm' ] && \
	[ \$(find '$W/data/roms/nes' '$W/m2/roms/nes' -iname echo.nes | wc -l) = 1 ] && \
	grep -q 'is also the save name of .*: kept' '$LOG'"
rm -rf "$W/m2" "$W/run/rsos/libraries" "$W/data/saves/nes/Echo.srm"

echo "b2-frontend: review: frontend.log rotated (to .1) above its cap; game.log emptied above its cap during a game"
rm -f "$LOG.1"
RSOS_TEST_LOG_ROTATE=1500 run "wait:300 term"
t "the run" [ $? = 0 ]
t "frontend.log.1 kept, a new frontend.log started" sh -c "[ -s '$LOG.1' ] && [ -s '$LOG' ] && \
	[ \$(wc -c < '$LOG.1') -lt 6000 ] && grep -q 'exit 0 after' '$LOG'"
rm -f "$LOG.1"
RSOS_TEST_GAME_LOG_CAP=1500 RSOS_TESTCORE=slow run "wait:300 a wait:500 a wait:300 \
	expect:dialog:Resume_where a wait:3500 expect:list term"
t "the run" [ $? = 0 ]
t "game.log emptied while the game ran" grep -q 'game log over 1 KB while the game runs: emptied' "$LOG"

echo "b2-frontend: Back up saves > Last played: a zip whose save is named after the file in it"
# "Zoom.zip" with "inside.nes" (stored; the checksum is that of the 4 bytes)
printf 'PK\003\004\012\0\0\0\0\0\0\0\0\0\324\110\052\100\004\0\0\0\004\0\0\0\012\0\0\0inside.nesNES\032' > \
	"$W/data/roms/nes/Zoom.zip"
printf 'PK\001\002\012\0\012\0\0\0\0\0\0\0\0\0\324\110\052\100\004\0\0\0\004\0\0\0\012\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0inside.nesPK\005\006\0\0\0\0\001\0\001\0\070\0\0\0\054\0\0\0\0\0' \
	>> "$W/data/roms/nes/Zoom.zip"
run "wait:300 a wait:500 up expect:game=Zoom a wait:2500 term"
t "the game made saves/nes/inside.srm" [ -s "$W/data/saves/nes/inside.srm" ]
sh "$HERE/tests/fake-usb-stick.sh" "$W" sda STICK
run "wait:1500 plug:sda wait:1500 expect:dialog:USB_drive down expect:|BACK_UP_SAVES a wait:2000 \
	expect:menu:Back_up_saves_to_STICK|Back_up up up up up expect:|Games right wait:300 \
	down down down down expect:|Back_up a wait:2000 expect:dialog:Copied right a wait:500 term"
t "the run" [ $? = 0 ]
t "that game's save is on the drive, no other" sh -c "cmp '$W/data/saves/nes/inside.srm' \
	'$W/sticks/sda1/RetroStone2/saves/nes/inside.srm' && [ \$(ls '$W/sticks/sda1/RetroStone2/saves/nes' | wc -l) = 1 ]"
rm -rf "$W/sys/block/sda" "$W/sticks" "$W/data/roms/nes/Zoom.zip"

echo "b2-frontend: review: /data unreadable: the storage screen instead of the menu; format (confirmed) then reboot"
printf 'unmountable exfat\n' > "$W/run/rsos/data-problem"
mkdir -p "$W/usr/libexec/rsos"
cat > "$W/usr/libexec/rsos/data-partition" <<EOF
#!/bin/sh
echo "\$*" > "$W/run/format-args"
sleep 1
exit 0
EOF
chmod +x "$W/usr/libexec/rsos/data-partition"
rm -f "$W/run/format-args"
run "wait:600 expect:storage:ask_unmountable_exfat|Turn_off b start select wait:300 expect:storage:ask \
	shot:$W/storage.png down expect:storage:ask_unmountable_exfat|Format a wait:300 \
	expect:dialog:Erase_everything_on_the_storage? expect:|CANCEL a wait:300 expect:storage:ask expect:|Format \
	a wait:300 right expect:|FORMAT a wait:300 expect:storage:formatting wait:2000"
t "the run" [ $? = 0 ]
t "no menu: no resume offer, no boot notes, no USB" sh -c "grep -q 'data partition problem: unmountable exfat' '$LOG' && \
	! grep -q 'resume: \|usb: watching' '$LOG'"
t "the helper ran with --format-confirmed" grep -qx -- '--format-confirmed' "$W/run/format-args"
t "then the reboot" sh -c "grep -q 'ui: storage: formatted, rebooting' '$LOG' && grep -q 'reboot requested' '$LOG'"
t "the screen picture" [ -s "$W/storage.png" ]
printf 'readerror\n' > "$W/run/rsos/data-problem"
run "wait:600 expect:storage:ask_readerror|Turn_off a wait:500"
t "Turn off (to back up on a PC): the power-off" sh -c "grep -q 'ui: storage: turning off' '$LOG' && \
	grep -q 'power-off requested: exiting' '$LOG'"
printf '#!/bin/sh\nexit 3\n' > "$W/usr/libexec/rsos/data-partition"
run "wait:600 down a wait:300 right a wait:1500 expect:storage:failed_readerror term"
t "a failed format: said on the screen, still no menu" grep -q 'ui: storage: the format failed (3)' "$LOG"
rm -f "$W/run/rsos/data-problem"

if [ $fails = 0 ]; then
	echo "b2-frontend: ALL OK"
else
	echo "b2-frontend: $fails FAILED (logs in $W/run/rsos)"
	exit 1
fi
