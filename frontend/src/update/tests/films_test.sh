#!/bin/sh
# Tests of rsos-covers' films (covers_film.c, docs/movies.md) against a local
# stand-in for Wikipedia and Wikidata (fake-films.py): which film a file name
# means, the poster and the details, choosing one by hand, what is sent, a busy
# server, no network.
#   films_test.sh <rsos-covers> <new work dir>
set -u
C=$1
W=$2
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$W/movies"
pass=0
fail=0
check() { if eval "$2"; then pass=$((pass + 1)); else echo "  FAIL: $1"; fail=$((fail + 1)); fi; }

PORT=$((20000 + ($$ + 7000) % 20000))
export RSOS_FILMS_URL=http://127.0.0.1:$PORT RSOS_FILMS_PER_MINUTE=6000
python3 "$HERE/fake-films.py" "$PORT" "$W/log" 2> "$W/server.err" &
SRV=$!
trap 'kill $SRV 2> /dev/null' EXIT
i=0
while [ $i -lt 50 ] && ! python3 -c "import socket; socket.create_connection(('127.0.0.1', $PORT), 1)" 2> /dev/null; do
	i=$((i + 1))
	sleep 0.1
done

M=$W/movies
K=$M/media/covers
# field <file name without extension> <tag>
field() { sed -n "s|^ *<$2>\(.*\)</$2>\$|\1|p" "$K/$1.nfo" 2> /dev/null; }
ask() {
	: > "$W/req"
	for f in "$@"; do printf 'movies\t%s\t%s\n' "$M" "$M/$f" >> "$W/req"; done
	"$C" --progress "$W/progress" --missing "$W/missing" "$W/req" > "$W/out" 2> "$W/err"
}

ask "Heat (1995) [remastered].mkv" "The.Matrix.1999.1080p.BluRay.x264-GRP.mkv" "Se7en.1995.720p.mkv" \
	"Star Wars A New Hope 1977.avi" "Wonder Woman 1984.mkv" "Breaking.Bad.S01E02.720p.mkv" "Quiet_Story.mp4" \
	"Heat.2013.mkv" "Birthday party 2019.mp4" "Test 1 1080p.mp4" "Holiday.mkv"
check "the summary" "grep -q '^found 8 missing 3 failed 0\$' '$W/out'"
check "the progress file" "grep -q '^100 done 8 3 0' '$W/progress'"
check "the article about the film, not the one about heat" "[ '$(field "Heat (1995) [remastered]" source)' = 'Heat (1995 film)' ]"
check "its title" "[ '$(field "Heat (1995) [remastered]" title)' = Heat ]"
check "its length" "[ '$(field "Heat (1995) [remastered]" runtime)' = 170 ]"
check "its rating: the mean of 84% and 76/100" "[ '$(field "Heat (1995) [remastered]" rating)' = 8.0 ]"
check "its genres" "[ '$(field "Heat (1995) [remastered]" genre)' = 'Crime, Action' ]"
check "its description: escaped, cut after a sentence" \
	"field 'Heat (1995) [remastered]' plot | grep -q 'long &amp; &lt;good&gt;\.\$'"
check "not too long" "[ $(field "Heat (1995) [remastered]" plot | wc -c) -lt 1000 ]"
check "its poster, a JPEG" "[ \"\$(head -c 2 '$K/Heat (1995) [remastered].jpg' | od -An -tx1 | tr -d ' ')\" = ffd8 ]"
check "a release name" "[ '$(field The.Matrix.1999.1080p.BluRay.x264-GRP title)' = 'The Matrix' ]"
check "the release date" "[ '$(field The.Matrix.1999.1080p.BluRay.x264-GRP premiered)' = 1999-03-31 ]"
check "two directors" "[ '$(field The.Matrix.1999.1080p.BluRay.x264-GRP director)' = 'Lana Wachowski, Lilly Wachowski' ]"
check "another spelling, found by the search" "[ '$(field Se7en.1995.720p title)' = Seven ]"
check "genres and director from the text" \
	"[ '$(field Se7en.1995.720p genre)/$(field Se7en.1995.720p director)' = 'Crime, Thriller/David Fincher' ]"
check "the length from the article" "[ '$(field Se7en.1995.720p runtime)' = 127 ]"
check "a length in a template" "[ '$(field Quiet_Story runtime)' = 90 ]"
check "a length from .. to" "[ '$(field Breaking.Bad.S01E02.720p runtime)' = 43 ]"
check "a title that leads to another article" "[ '$(field "Star Wars A New Hope 1977" title)' = 'Star Wars' ]"
check "a year that belongs to the title" "[ '$(field "Wonder Woman 1984" year)' = 2020 ]"
check "an episode: the series, with its number" "[ '$(field Breaking.Bad.S01E02.720p title)' = 'Breaking Bad S01E02' ]"
check "no poster, but the details" "[ ! -e '$K/Quiet_Story.jpg' ] && [ '$(field Quiet_Story genre)' = 'Sci-Fi, Comedy' ]"
check "another year is another film" "[ ! -e '$K/Heat.2013.nfo' ]"
check "a home video is no film" "[ ! -e '$K/Birthday party 2019.nfo' ] && [ ! -e '$K/Test 1 1080p.nfo' ]"
check "the list of those not found" "[ \$(wc -l < '$W/missing') = 3 ] && grep -q 'Heat.2013.mkv' '$W/missing'"
check "no leftovers" "[ -z \"\$(ls '$K' | grep tmp)\" ]"
# what is sent: the titles, not the file names
check "file names stay here" "! grep -qE 'x264|GRP|1080p|remastered|movies' '$W/log'"
check "nor who asks" "[ -z \"\$(grep -v 'agent=film-info/1.0\$' '$W/log')\" ]"
check "11 videos: one request for the titles, one for the texts, one for the details (twice: it was busy)" \
	"[ \$(grep -c '\"titles\"' '$W/log') = 1 ] && [ \$(grep -c '\"pageids\"' '$W/log') = 1 ] && [ \$(grep -c '^/sparql' '$W/log') = 2 ]"

# choosing by hand
"$C" --suggest movies "Holiday" "$W/names" > "$W/out" 2>&1
check "suggest: the films, not the album" "[ \"\$(cat '$W/names')\" = \"\$(printf 'film\tHoliday (1938 film)\nfilm\tHoliday (2006 film)')\" ]"
"$C" --get movies "Holiday (1938 film)" "$K/Holiday.jpg" > "$W/out" 2>&1
check "get: the poster and the details" "[ -s '$K/Holiday.jpg' ] && [ '$(field Holiday director)' = 'George Cukor' ]"
check "get: hours and minutes" "[ '$(field Holiday runtime)' = 95 ]"
"$C" --get movies "Holiday (2006 film)" "$K/Holiday.jpg" > "$W/out" 2>&1
check "get: a film without a poster does not keep the other one's" "[ ! -e '$K/Holiday.jpg' ] && [ '$(field Holiday year)' = 2006 ]"
"$C" --get movies "The Matrix | 1999" "$K/Heat.2013.jpg" > "$W/out" 2>&1
check "get: the year behind the title" "[ '$(field Heat.2013 title)' = 'The Matrix' ]"
"$C" --get movies "No Such Film" "$K/None.jpg" > "$W/out" 2>&1
check "get: no such article" "grep -q '^error missing' '$W/out' && [ ! -e '$K/None.nfo' ]"
# the player's own choice survives another round
rm "$K/Heat.2013.jpg"
ask "Heat.2013.mkv"
check "all again: the film chosen by hand stays" "[ '$(field Heat.2013 title)' = 'The Matrix' ] && [ -s '$K/Heat.2013.jpg' ]"
printf 'mine' > "$K/Holiday.jpg"
ask "Holiday.mkv"
check "all again: a poster that is there stays" "[ \"\$(cat '$K/Holiday.jpg')\" = mine ]"

kill $SRV 2> /dev/null
wait $SRV 2> /dev/null
ask "Alien.mkv" "Heat (1995) [remastered].mkv"
check "no network: said so" "grep -q '^error network' '$W/progress'"
check "no network: nothing lost" "[ '$(field "Heat (1995) [remastered]" runtime)' = 170 ]"
unset RSOS_FILMS_URL
"$C" --suggest movies "" "$W/none" > "$W/out" 2>&1
check "an empty name" "[ $? != 139 ]"

echo "films_test: $pass ok, $fail failed"
[ $fail = 0 ]
