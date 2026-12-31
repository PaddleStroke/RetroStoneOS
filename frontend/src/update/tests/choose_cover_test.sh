#!/bin/sh
# Tests of rsos-covers' "Choose cover" (--suggest), without a network: the
# server's lists of names come from the cache folder.
#   choose_cover_test.sh <rsos-covers> <new work dir>
set -u
C=$1
W=$2
mkdir -p "$W/cache"
pass=0
fail=0
check() { if [ "$2" = "$3" ]; then pass=$((pass + 1)); else echo "  FAIL: $1: '$2', not '$3'"; fail=$((fail + 1)); fi; }

cat > "$W/cache/snes-titles.txt" <<'EOF'
Fire _ Ice (World)
Star Quest II - The Return (USA)
Star Quest III (USA)
Wizard's Tower, The (USA)
Wizard's Tower, The (Japan)
Wizard's Tower 2 (USA)
EOF
cat > "$W/cache/snes-boxarts.txt" <<'EOF'
Fire _ Ice (World)
Star Quest (USA)
Star Quest III (USA)
Wizard's Tower, The (USA)
EOF

# names <kind> <system> <words>: the names for them, "kind/name|kind/name|..."
n=0
names() {
	"$C" --kind "$1" --cache "$W/cache" --suggest "$2" "$3" "$W/list" > "$W/out" 2> "$W/err" || return
	tr '\t\n' '/|' < "$W/list"
}
first() { names "$@" | cut -d '|' -f 1; }
check "the name itself" "$(first titles snes "Wizard's Tower, The (Japan)")" "titles/Wizard's Tower, The (Japan)"
check "it says that it worked" "$(cut -d ' ' -f 1 "$W/out")" ok
check "a few words" "$(first titles snes 'wizard tower 2')" "titles/Wizard's Tower 2 (USA)"
check "without the &" "$(first titles snes 'Fire and Ice')" "titles/Fire _ Ice (World)"
check "the very title of the other kind comes first" "$(first titles snes 'Star Quest')" "boxarts/Star Quest (USA)"
check "then the names of this kind, each once" "$(names titles snes 'Star Quest')" \
	"boxarts/Star Quest (USA)|titles/Star Quest III (USA)|titles/Star Quest II - The Return (USA)|"
check "one kind is enough when it has the title" "$(names boxarts snes 'Star Quest' | grep -c titles/)" 0
check "nothing close" "$(names titles snes 'Something else')" ""
check "an unknown system has none" "$(names titles no-such-system Tetris)" ""
check "and says so" "$(cat "$W/out")" "error system"

echo "choose_cover_test: $pass ok, $fail failed"
[ $fail -eq 0 ]
