#!/bin/sh
# b2-ui.sh UIPREVIEW WORKDIR
#
# Batch 2 in the preview tool (run from frontend/): jump to letter (L1/R1),
# the search of a list (live, cancel, B clears it), "Search all games", the
# new settings (Resume on boot, fast-forward speed, vibration, sort order),
# the Windows file share next to the network transfer (a fake helper), and
# the game switcher's list order (ui_recent_games through the preview's
# launches).
set -u
UIP=$1
W=$2
fails=0

ok() { echo "  ok    $*"; }
bad() { echo "  FAIL  $*"; fails=$((fails + 1)); }
t() {
	d=$1
	shift
	if "$@"; then ok "$d"; else bad "$d"; fi
}
pv() { # pv "KEYS" [args]: fails on an unmet expect:
	k=$1
	shift
	"$UIP" --root "$W" --quiet --keys "$k" "$@" > "$W/pv.out" 2>&1
	r=$?
	if grep -q 'EXPECT FAILED' "$W/pv.out"; then
		grep 'EXPECT FAILED' "$W/pv.out" | head -3
		return 1
	fi
	return $r
}

rm -rf "$W"
mkdir -p "$W/data/roms/nes" "$W/data/roms/snes" "$W/data/rsos" "$W/usr/share/rsos/cores"
printf '[core]\nid = c_nes\nsystems = nes\nextensions = nes\n' > "$W/usr/share/rsos/cores/c_nes.ini"
printf '[core]\nid = c_snes\nsystems = snes\nextensions = sfc\n' > "$W/usr/share/rsos/cores/c_snes.ini"
for g in "Adventure Island" "Air Fortress" "Balloon Fight" "Batman" "Bomberman" "Castlevania" "Contra" \
	"Double Dragon" "Duck Tales" "Excitebike" "1942" "Pokémon Puzzle"; do
	printf 'NES' > "$W/data/roms/nes/$g.nes"
done
printf 'SNES' > "$W/data/roms/snes/Super Bomberman.sfc"
SET=$W/data/rsos/settings.ini

echo "b2-ui: jump to letter (L1/R1 in a list sorted by name)"
pv "a wait:500 expect:list:nes expect:game=1942 r expect:letter=A expect:game=Adventure_Island r expect:letter=B \
	expect:game=Balloon_Fight r r expect:game=Double_Dragon l expect:game=Castlevania l l expect:game=Adventure \
	l expect:game=1942 l expect:letter=P expect:game=Pokémon_Puzzle r expect:game=1942 expect:letter=#"
t "#, A, B, C, D and back, wrapping around" [ $? = 0 ]
pv "a wait:500 down down expect:game=Air_Fortress l expect:game=Adventure_Island down r expect:game=Balloon_Fight"
t "from the middle of a letter: L1 = the start of this one, R1 = the next letter" [ $? = 0 ]

echo "b2-ui: search this list (game options > Search this list, the keyboard, live)"
# the keyboard starts on "q" (row 1); b = row 3 col 4, o = row 1 col 8
pv "a wait:500 select wait:300 down expect:|Search_this_list a wait:300 expect:osk:Search_this_list \
	down down right right right right a expect:osk:Search:_5_games|b \
	up up right right right right a expect:osk:Search:_1_game|bo start wait:300 \
	expect:list:nes_search=bo(1)_game=Bomberman b expect:game=Bomberman b expect:carousel"
t "b: 5 games, bo: 1 (live, the keyboard counts them); OK keeps it; B clears it, then leaves" [ $? = 0 ]
pv "a wait:500 select wait:300 down a wait:300 down down right right right right a expect:osk:Search:_5_games|b \
	select wait:300 expect:list:nes_game="
t "SELECT (cancel) puts back the list as it was" [ $? = 0 ]
# p o k e m: left (wraps to p), left (o), down left (k), up then 5 x left (e), down down then 4 x right (m)
pv "a wait:500 select wait:300 down a wait:300 left a left a down left a up left left left left left a \
	down down right right right right a expect:osk:Search:_1_game start wait:300 expect:search=pokem(1) \
	expect:game=Pokémon_Puzzle"
t "accents ignored: pokem finds Pokémon Puzzle" [ $? = 0 ]
pv "a wait:500 select wait:300 down a wait:300 down down a up up a expect:osk:Search:_0_games start wait:300 \
	expect:search=zq(0)"
t "no match: an empty list, the count 0" [ $? = 0 ]

echo "b2-ui: Search all games (Settings)"
pv "start up up expect:|Search_all_games a wait:300 expect:osk:Search_all_games down down right right right right a \
	up up right right right right a start wait:500 expect:list:search_game=Bomberman down expect:game=Super_Bomberman \
	b expect:carousel"
t "bo: Bomberman (NES) and Super Bomberman (SNES) in one list, B back to the carousel" [ $? = 0 ]

echo "b2-ui: settings"
rm -f "$SET"
pv "start down down down down down a wait:300 expect:menu:Games|Auto-save down down expect:|Resume_on_boot left \
	down expect:|Fast-forward_speed right b b"
t "Settings > Games: Resume on boot, Fast-forward speed" sh -c "[ $? = 0 ] && grep -q '^resume_boot *= *always\$' '$SET' && \
	grep -q '^ff_speed *= *4\$' '$SET'"
pv "start down a wait:300 expect:menu:Controls down down down down expect:|Controller_vibration a b b"
t "Settings > Controls > Controller vibration off" sh -c "[ $? = 0 ] && grep -q '^rumble *= *0\$' '$SET'"
pv "start down down down down a wait:300 expect:menu:Game_lists down down expect:|Sort_games_by right wait:500 \
	expect:carousel"
t "Settings > Game lists > Sort games by: Most played" sh -c "[ $? = 0 ] && grep -q '^gamelist_sort *= *playtime\$' '$SET'"
printf 'nes\tDuck Tales.nes\t0\t0\t0\t\t5000\t0\t\t\nnes\tContra.nes\t0\t0\t0\t\t90\t0\t\t\n' > "$W/data/rsos/gamedb.tsv"
pv "a wait:500 expect:game=Duck_Tales down expect:game=Contra down expect:game=1942 down expect:game=Adventure"
t "most played first, then by name" [ $? = 0 ]
rm -f "$SET" "$W/data/rsos/gamedb.tsv"

echo "b2-ui: the Windows file share next to the network transfer (fake helper)"
# where the menu looks for a share left by a crashed menu (not the host's)
export RSOS_SMB_RUN="$W/ksmbd-run" RSOS_SMB_SYSMOD="$W/ksmbd-module"
cat > "$W/fake-smb.sh" <<EOF
#!/bin/sh
echo "\$*" >> "$W/smb.log"
echo on
EOF
chmod +x "$W/fake-smb.sh"
pv "start down down expect:menu:Settings|Network a wait:300 expect:menu:Network|WiFi down down down down down down down \
	down down expect:|Windows_file_share a wait:300 up up up up expect:|Transfer_over_network a wait:1500 \
	shot:$W/web.png b wait:300 b wait:300 b b wait:800 jobs" --fake-transfer --smb-helper "$W/fake-smb.sh"
t "the toggle saved, the share started with a password XXXX-XXXX (not the PIN) and the console name" \
	sh -c "[ $? = 0 ] && grep -q '^smb *= *1\$' '$SET' && \
	grep -Eq '^start [A-HJKMNP-Z2-9]{4}-[A-HJKMNP-Z2-9]{4} retrostone\$' '$W/smb.log'"
t "and stopped with it" grep -q '^stop$' "$W/smb.log"
: > "$W/smb.log"
"$UIP" --root "$W" --keys "start down down a wait:300 expect:menu:Network|WiFi down down down down down \
	expect:|Transfer_over_network a wait:1500 a wait:500" --fake-transfer --smb-helper "$W/fake-smb.sh" \
	> "$W/log.out" 2>&1
pass=$(awk '/^start/ { print $2 }' "$W/smb.log")
t "the password is not in the log (review: hw.c logged the job's arguments)" \
	sh -c "[ -n '$pass' ] && grep -q 'job .* started: .*fake-smb.sh start \.\.\.' '$W/log.out' && \
	! grep -q '$pass' '$W/log.out'"
: > "$W/smb.log"
mkdir -p "$RSOS_SMB_RUN"
pv "wait:2500" --fake-transfer --smb-helper "$W/fake-smb.sh"
t "a share left by a crashed menu is stopped when the menu starts" sh -c "[ \"\$(cat '$W/smb.log')\" = stop ]"
rm -rf "$RSOS_SMB_RUN"
: > "$W/smb.log"
pv "wait:2500" --fake-transfer --smb-helper "$W/fake-smb.sh"
t "none left: the helper is not run" [ ! -s "$W/smb.log" ]
# a start that lasts until the screenshot after STOP (the preview's time is
# virtual; a file it writes is the real-time signal), then the screenshots
# give the menu real time to see its end and run the stop
cat > "$W/slow-smb.sh" <<EOF
#!/bin/sh
echo "\$1 begin" >> "$W/smb.log"
i=0
while [ "\$1" = start ] && [ ! -e "$W/go.png" ] && [ \$i -lt 500 ]; do
	sleep 0.01
	i=\$((i + 1))
done
echo "\$1 end" >> "$W/smb.log"
echo on
EOF
chmod +x "$W/slow-smb.sh"
: > "$W/smb.log"
rm -f "$W/go.png"
shots=""
for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
	shots="$shots wait:100 shot:$W/later.png"
done
pv "start down down a wait:300 expect:menu:Network|WiFi down down down down down expect:|Transfer_over_network \
	a wait:200 a wait:100 shot:$W/go.png $shots wait:500 jobs" --fake-transfer --smb-helper "$W/slow-smb.sh"
r=$?
t "STOP while the share starts: the stop runs after the start, not during it" \
	sh -c "[ $r = 0 ] && [ \"\$(tr '\n' , < '$W/smb.log')\" = 'start begin,start end,stop begin,stop end,' ]"
unset RSOS_SMB_RUN RSOS_SMB_SYSMOD
pv "start down down a wait:300 expect:menu:Network|WiFi down down down down down down down down down expect:|WiFi" \
	--fake-transfer
t "no helper installed: the item is not there (the menu wraps to WiFi)" [ $? = 0 ]

echo "b2-ui: review: an export that ends under its \"Stop?\" dialog is finished at once (stick read-only again)"
pv "usbfs:vfat usb wait:300 right expect:|EXPORT_GAMES a wait:1000 expect:menu:Export_games_to_GAMES|Export tap:a \
	tap:b expect:dialog:Stop? wait:8000 expect:dialog:Copied right a wait:300 expect:dialog:Stop? right \
	expect:|CONTINUE a wait:300 expect:carousel" --fake-transfer
t "the summary over the dialog, then the dialog answers nothing" [ $? = 0 ]
t "read-write once, read-only again once, nothing cancelled" sh -c "[ \$(grep -c '^REMOUNT /media/usb0 rw\$' '$W/pv.out') = 1 ] && \
	[ \$(grep -c '^REMOUNT /media/usb0 ro\$' '$W/pv.out') = 1 ]"

echo "b2-ui: review: the update helper's resolver: 2 s per server, one try (RES_OPTIONS)"
cat > "$W/fake-update.sh" <<EOF
#!/bin/sh
echo "\${RES_OPTIONS:-none}|\$*" >> "$W/update-env.log"
printf 'boot\tevent=none\n'
EOF
chmod +x "$W/fake-update.sh"
printf '[update]\nstate = confirm\n' > "$W/data/rsos/update-state.ini"
rm -f "$W/update-env.log"
export RSOS_UPDATE_SYNC=1
pv "wait:1500" --update-helper "$W/fake-update.sh"
unset RSOS_UPDATE_SYNC
t "the helper ran with RES_OPTIONS=timeout:2 attempts:1" grep -q '^timeout:2 attempts:1|--machine boot' "$W/update-env.log"
rm -f "$W/data/rsos/update-state.ini"

echo "b2-ui: Rename this game takes its own saves and cover, not those of a longer name"
N="$W/data/saves/nes $W/data/states/nes $W/data/roms/nes/media/covers"
mkdir -p $N
rm -f "$W/data/roms/nes/"*.nes "$W/data/rsos/gamedb.tsv"*
for g in "Super Mario Bros" "Super Mario Bros. 3"; do
	printf 'NES' > "$W/data/roms/nes/$g.nes"
	for f in "saves/nes/$g.srm" "saves/nes/$g.srm.bak" "saves/nes/$g.eep" "saves/nes/$g.eep.bak2" \
		"saves/nes/$g.pure.zip" "saves/nes/$g.nes.sav" "states/nes/$g.state1" "states/nes/$g.state1.png" \
		"states/nes/$g.state.auto" "roms/nes/media/covers/$g.jpg"; do
		printf '%s' "$g" > "$W/data/$f"
	done
done
(cd "$W/data/saves/nes" && printf x > "super mario bros.rtc" && printf x > "Super Mario Bros_save.adf" &&
	mkdir "Super Mario Bros" && printf x > "Super Mario Bros/prbmsav0.dsg")
# ENTER: Rename is the 3rd item from the end (then Play time, File)
pv "a wait:500 expect:game=Super_Mario_Bros select wait:300 up up up up expect:|Rename_this_game a wait:300 \
	type:Mario_1 start wait:500"
t "renamed" [ -f "$W/data/roms/nes/Mario 1.nes" ]
t "its save, backup, states and cover followed" sh -c "cd '$W/data' && for f in 'saves/nes/Mario 1.srm' \
	'saves/nes/Mario 1.srm.bak' 'saves/nes/Mario 1.eep' 'saves/nes/Mario 1.eep.bak2' \
	'saves/nes/Mario 1.pure.zip' 'saves/nes/Mario 1.nes.sav' 'states/nes/Mario 1.state1' 'states/nes/Mario 1.state1.png' \
	'states/nes/Mario 1.state.auto' 'roms/nes/media/covers/Mario 1.jpg'; do \
	[ \"\$(cat \"\$f\")\" = 'Super Mario Bros' ] || exit 1; done"
t "so did its save in lower case, the Amiga's save disk, Doom's folder" sh -c "cd '$W/data/saves/nes' && \
	[ -f 'Mario 1.rtc' ] && [ -f 'Mario 1_save.adf' ] && [ -f 'Mario 1/prbmsav0.dsg' ]"
t "Super Mario Bros. 3 keeps its own" sh -c "cd '$W/data' && for f in 'saves/nes/Super Mario Bros. 3.srm' \
	'saves/nes/Super Mario Bros. 3.srm.bak' 'saves/nes/Super Mario Bros. 3.eep' \
	'saves/nes/Super Mario Bros. 3.eep.bak2' 'saves/nes/Super Mario Bros. 3.pure.zip' \
	'saves/nes/Super Mario Bros. 3.nes.sav' 'states/nes/Super Mario Bros. 3.state1' \
	'states/nes/Super Mario Bros. 3.state1.png' 'states/nes/Super Mario Bros. 3.state.auto' \
	'roms/nes/media/covers/Super Mario Bros. 3.jpg'; do [ -f \"\$f\" ] || exit 1; done"

echo "b2-ui: Rename this game: the Amiga's save disks follow (Game_save.adf, Game - Disk1_save.adf)"
rm -rf "$W/data/roms/nes/"* "$W/data/saves/nes/"*
S=$W/data/saves/nes
ren() { # ren NAME: the only game of the list gets this name
	pv "a wait:500 select wait:300 up up up up expect:|Rename_this_game a wait:300 type:$1 start wait:500"
}
printf 'NES' > "$W/data/roms/nes/Turrican.nes"
for f in Turrican_save.adf "Turrican - Disk2_save.adf" "Turrican II_save.adf"; do printf '%s' "$f" > "$S/$f"; done
ren One
t "a disk: its save disk, not that of another game" sh -c "cd '$S' && [ \"\$(cat One_save.adf)\" = Turrican_save.adf ] && \
	[ ! -e Turrican_save.adf ] && [ -e 'Turrican - Disk2_save.adf' ] && [ -e 'Turrican II_save.adf' ]"
rm -f "$W/data/roms/nes/"*.nes "$S/"*
printf 'PK' > "$W/data/roms/nes/Turrican.zip"
for f in Turrican_save.adf "Turrican - Disk2_save.adf"; do printf '%s' "$f" > "$S/$f"; done
ren One
t "several disks in one file: the disks keep their names" sh -c "cd '$S' && \
	[ \"\$(cat 'One - Turrican_save.adf')\" = Turrican_save.adf ] && \
	[ \"\$(cat 'One - Disk2_save.adf')\" = 'Turrican - Disk2_save.adf' ] && [ \$(ls | wc -l) = 2 ]"
ren Turrican
t "and back" sh -c "cd '$S' && [ \"\$(cat Turrican_save.adf)\" = Turrican_save.adf ] && \
	[ -e 'Turrican - Disk2_save.adf' ] && [ \$(ls | wc -l) = 2 ]"
printf 'x' > "$W/data/roms/nes/Turrican - Final.adf"
printf 'x' > "$S/Turrican - Final_save.adf"
printf 'x' > "$S/Turrican - Final - Disk1_save.adf"
ren One
t "the save disk of another game, Turrican - Final.adf, stays" sh -c "cd '$S' && [ -e 'Turrican - Final_save.adf' ] && \
	[ -e 'Turrican - Final - Disk1_save.adf' ] && [ -e 'One - Turrican_save.adf' ] && [ -e 'One - Disk2_save.adf' ]"
ren TURRICAN
t "the disk's name in capitals is not the disk's name" [ -e "$S/TURRICAN - Turrican_save.adf" ]
rm -f "$S/TURRICAN - Turrican_save.adf"
ren TURRICAN_-_Disk2
t "the new name is that of its only save disk: not renamed without it" [ -e "$W/data/roms/nes/TURRICAN.zip" -a \
	-e "$S/TURRICAN - Disk2_save.adf" ]

echo "b2-ui: Rename this game: a longer name's folder, saves under the new name, a save that cannot follow"
only() { # only NAME: this game alone, with a save and a state
	rm -rf "$W/data/roms/nes/"* "$S/"* "$W/data/states/nes/"*
	printf 'NES' > "$W/data/roms/nes/$1.nes"
	printf '%s' "$1" > "$S/$1.srm"
	printf '%s' "$1" > "$W/data/states/nes/$1.state1"
}
only Doom
mkdir "$S/Doom" "$S/Doom.II"
ren One
t "Doom's folder follows, not Doom.II's" [ -d "$S/One" -a -d "$S/Doom.II" ]
only Zelda
printf 'old' > "$S/One.srm"
ren One
t "the new name has saves: not renamed, no file touched" sh -c "cd '$W/data' && [ -e roms/nes/Zelda.nes ] && \
	[ \"\$(cat saves/nes/Zelda.srm states/nes/Zelda.state1 saves/nes/One.srm)\" = ZeldaZeldaold ]"
only Zelda
x=Zelda.state$(printf '%0244d' 0)       # 255 characters: too long under a longer name
printf 'x' > "$W/data/states/nes/$x"
ren Zelda_II
t "a state cannot follow: not renamed, the others back" sh -c "cd '$W/data' && [ -e roms/nes/Zelda.nes ] && \
	[ -e saves/nes/Zelda.srm ] && [ -e states/nes/Zelda.state1 ] && [ -e 'states/nes/$x' ]"

echo "b2-ui: Choose cover asks before it replaces the player's own picture"
P=$W/cover
mkdir -p "$P/data/roms/nes/media/covers" "$P/data/rsos" "$P/run" "$P/usr/share/rsos/cores"
cp "$W/usr/share/rsos/cores/c_nes.ini" "$P/usr/share/rsos/cores/"
printf 'NES' > "$P/data/roms/nes/Star Quest.nes"
C="$P/data/roms/nes/media/covers/Star Quest"
# stands in for rsos-covers: one name; --get as covers_test.sh checks the real one
cat > "$P/covers" <<'EOF'
#!/bin/sh
for o in "$@"; do last=$o; done
case " $* " in
*" --suggest "*) printf 'boxarts\tStar Quest (USA)\n' > "$last"; echo "ok 1" ;;
*" --get "*" --replace "*) for o in "$@"; do case "$o" in *.jpg) j=$o ;; esac; done
	echo new > "$j"; rm -f "${j%.jpg}.png"; echo "ok 1" ;;
*" --get "*) if [ -f "${last%.jpg}.png" ]; then echo "error own"; exit 1; fi; echo new > "$last"; echo "ok 1" ;;
esac
EOF
chmod +x "$P/covers"
cc() { RSOS_RUN="$P/run" RSOS_COVERS_HELPER="$P/covers" "$UIP" --root "$P" --quiet --keys "$1" > "$P/pv.out" 2>&1 && ! grep 'EXPECT FAILED' "$P/pv.out"; }
PICK="a wait:500 select wait:300 up up up expect:|Choose_cover a jobs wait:200 down expect:|Star_Quest_(USA) a jobs wait:200"
echo own > "$C.png"
t "asked, CANCEL is selected" cc "$PICK expect:dialog:This_game_has_a_picture_of_your_own expect:|CANCEL a wait:200 expect:menu:Choose_cover"
t "the picture stays" sh -c "[ \"\$(cat '$C.png')\" = own ] && [ ! -f '$C.jpg' ]"
t "REPLACE" cc "$PICK right expect:|REPLACE a jobs wait:200 expect:menu:Choose_cover"
t "the new one is there" sh -c "[ \"\$(cat '$C.jpg')\" = new ] && [ ! -f '$C.png' ]"
t "a downloaded one is changed at once" cc "$PICK expect:menu:Choose_cover"

echo "b2-ui: Group multi-disc games: only complete sets, numbered from 1"
P=$W/discs
mkdir -p "$P/data/roms/psx" "$P/data/rsos" "$P/usr/share/rsos/cores"
printf '[core]\nid = c_psx\nsystems = psx\nextensions = cue,m3u\n' > "$P/usr/share/rsos/cores/c_psx.ini"
for g in "Long Game (USA) (Disc 1)" "Long Game (USA) (Disc 2)" "Word Game CD1" "Word Game CD2" "Word Game CD3" \
	"Demo Disc 1" "Demo Disc 2" "Demo Disc 7" "Late Game (Disc 2)" "Late Game (Disc 3)" \
	"Part Game (Disc 1 of 3)" "Part Game (Disc 2 of 3)" "Whole Game (Disc 1 of 2)" "Whole Game (Disc 2 of 2)" \
	"Zero Disc 0" "Zero Disc 1" "Single (Disc 1)"; do
	printf 'x' > "$P/data/roms/psx/$g.cue"
done
"$UIP" --root "$P" --quiet --keys "start down down down down a wait:300 expect:menu:Game_lists up \
	expect:|Group_multi-disc_games a wait:800 expect:dialog:3_multi-disc_games_grouped" > "$P/pv.out" 2>&1
t "three games grouped" sh -c "! grep 'EXPECT FAILED' '$P/pv.out'"
t "the right ones" [ "$(cd "$P/data/roms/psx" && ls ./*.m3u | tr '\n' '|')" = \
	"./Long Game (USA).m3u|./Whole Game.m3u|./Word Game.m3u|" ]
t "their discs in order" [ "$(tr '\n' '|' < "$P/data/roms/psx/Word Game.m3u")" = "Word Game CD1.cue|Word Game CD2.cue|Word Game CD3.cue|" ]

echo "b2-ui: CPU speed: nothing is saved before the risk is accepted"
P=$W/cpu
mkdir -p "$P/data/roms" "$P/data/rsos"
cat > "$P/cpuspeed" <<'EOF'
#!/bin/sh
d=$(dirname "$0")
case $1 in get) cat "$d/state" ;; set) echo "set $2" >> "$d/log"; echo "$2 pending 960" > "$d/state" ;; esac
EOF
chmod +x "$P/cpuspeed"
echo "0 none 960" > "$P/state"
cs() { RSOS_CPUSPEED="$P/cpuspeed" "$UIP" --root "$P" --quiet --keys "$1" > "$P/pv.out" 2>&1 && ! grep 'EXPECT FAILED' "$P/pv.out"; }
CPU="start up up up a wait:300 expect:menu:Power up expect:|CPU_speed"
WARN="expect:dialog:At_your_own_risk."
t "the warning, CANCEL is selected" cs "$CPU right wait:200 $WARN expect:|CANCEL a wait:200 expect:|CPU_speed"
t "A on the row too, B is no" cs "$CPU a wait:200 $WARN down b wait:200 expect:|CPU_speed"
t "nothing was saved" [ ! -e "$P/log" ]
t "I ACCEPT THE RISK" cs "$CPU right wait:200 down expect:|I_ACCEPT_THE_RISK a wait:200 expect:dialog:The_next_start_tries_the_faster_CPU"
t "the first level was saved" [ "$(cat "$P/log")" = "set 1" ]
t "the second one asks again" cs "$CPU right wait:200 $WARN b"
t "and back to normal does not" cs "$CPU left wait:200 expect:dialog:Restart_required"
t "which was saved" [ "$(tail -n 1 "$P/log")" = "set 0" ]
echo "2 failed 960" > "$P/state"
t "after a failed one, the first level comes next" cs "$CPU right wait:200 down a wait:200"
t "not the second" [ "$(tail -n 1 "$P/log")" = "set 1" ]

echo "b2-ui: Ports: the core for the whole system is Doom's or Cave Story's, not one of the list"
P=$W/ports
mkdir -p "$P/data/roms/doom" "$P/data/rsos" "$P/usr/share/rsos/cores"
for c in a b; do
	printf '[core]\nid = d_%s\nname = Engine %s\nsystems = doom\nextensions = wad\n' $c $c > "$P/usr/share/rsos/cores/d_$c.ini"
done
printf 'WAD' > "$P/data/roms/doom/Free Game.wad"
pp() { "$UIP" --root "$P" --quiet --keys "$1" > "$P/pv.out" 2>&1 && ! grep 'EXPECT FAILED' "$P/pv.out"; }
pp "a wait:500 expect:list:ports select wait:300 down down down expect:|Core_for_all_Doom_games right right wait:200 \
	b wait:200 b"
t "saved for Doom" grep -qE '^core\.doom *= *d_b' "$P/data/rsos/settings.ini"
t "nothing for the list" sh -c "! grep -q '^core.ports' '$P/data/rsos/settings.ini'"
# the choice is on Engine b: the next one is the default again (it would be Engine a from the default)
pp "a wait:500 select wait:300 down down down expect:|Core_for_all_Doom_games right wait:200 b wait:200 b"
t "and shown again" sh -c "! grep -qE '^core\.doom *= *d_' '$P/data/rsos/settings.ini'"

if [ $fails = 0 ]; then
	echo "b2-ui: ALL OK"
else
	echo "b2-ui: $fails FAILED"
	exit 1
fi
