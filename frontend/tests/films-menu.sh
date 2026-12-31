#!/bin/sh
# The videos' posters and descriptions from the menu (make check-video): the
# real menu screens and the real rsos-covers, src/update/tests/fake-films.py in
# place of Wikipedia.
#   films-menu.sh <rsos-uipreview> <rsos-covers> <new work dir>
set -u
P=$1
C=$(realpath "$2")
W=$3
HERE=$(cd "$(dirname "$0")" && pwd)
MOVIES=$W/data/roms/movies
COVERS=$MOVIES/media/covers
mkdir -p "$W/data/rsos" "$W/run" "$MOVIES"
printf x > "$MOVIES/The.Matrix.1999.1080p.mkv"
printf x > "$MOVIES/Holiday.mkv"
printf 'language = en\nlast_system = movies\n' > "$W/data/rsos/settings.ini"

PORT=$((21000 + $$ % 9000))
cat > "$W/covers" <<EOF
#!/bin/sh
export RSOS_FILMS_URL=http://127.0.0.1:$PORT RSOS_FILMS_PER_MINUTE=6000
exec $C "\$@"
EOF
chmod +x "$W/covers"
python3 "$HERE/../src/update/tests/fake-films.py" "$PORT" "$W/log" &
SRV=$!
trap 'kill $SRV 2> /dev/null' EXIT
i=0
while [ $i -lt 50 ] && ! python3 -c "import socket; socket.create_connection(('127.0.0.1', $PORT), 1)" 2> /dev/null; do
	i=$((i + 1))
	sleep 0.1
done

menu() {
	RSOS_RUN=$W/run RSOS_COVERS_HELPER=$W/covers "$P" --root "$W" --quiet --movies --out "$W/$1.png" --keys "$2" || exit 1
}
fail() {
	echo "films-menu: FAIL: $1"
	exit 1
}

# all of them: the options of any video, the question, the list afterwards
menu all "wait:800 a wait:600 expect:list:movies expect:game=Holiday expect:film=detailed|unknown|unknown|none \
	select wait:300 expect:menu:Holiday up up up expect:|Get_all_posters_and_descriptions a wait:300 \
	expect:dialog:Get_posters_and_descriptions_for_2_videos_from_Wikipedia right expect:|DOWNLOAD a wait:300 \
	sleep:7000 wait:500 a wait:1500 expect:carousel a wait:900 expect:game=Holiday \
	expect:film=detailed|Comedy,_Romance|1_h_35_min|poster down wait:600 expect:game=The_Matrix \
	expect:film=detailed|Sci-Fi,_Action|2_h_16_min|poster"
[ -s "$COVERS/Holiday.nfo" ] || fail "no details were saved"
# every video has them now
menu none "wait:800 a wait:600 select wait:300 up up up a wait:300 \
	expect:dialog:All_your_videos_already_have_a_poster_and_a_description"
# another film for one of them, at once in the open list; then none
menu choose "wait:800 a wait:600 select wait:300 up up up up expect:|Poster_and_description a wait:300 sleep:1500 wait:300 \
	expect:menu:Poster_and_description down down expect:|Holiday_(2006_film) a wait:300 sleep:2000 wait:300 \
	expect:toast=Poster_and_description_saved b wait:600 expect:film=detailed|unknown|unknown|none"
grep -q '<source>Holiday (2006 film)</source>' "$COVERS/Holiday.nfo" || fail "the film chosen by hand was not saved"
echo "films-menu: OK"
