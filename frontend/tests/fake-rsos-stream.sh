#!/bin/sh
# fake-rsos-stream.sh: a stand-in for rsos-stream (src/stream, docs/streaming.md) in check-stream:
#   for the preview tool (--stream-helper): the PCs live in $FAKE_STREAM_DIR/pcs ("NUMBER<TAB>STATE<TAB>ADDRESS<TAB>
#   NAME", the lines of "rsos-stream watch"), created with a paired one that answers, one that is off and a new one
#   (FAKE_STREAM_FIRST=busy: a game runs on the first one);
#   as /usr/bin/rsos-steam in a test tree: a stream that ends with the status in <tree>/steam-end.
# Every call goes to calls.log. FAKE_STREAM_FAIL=N: pairing ends with status N.
T=$(printf '\t')
case $0 in
*/usr/bin/rsos-steam)
	R=${0%/usr/bin/rsos-steam}
	echo "stream $RSOS_STREAM_PC $RSOS_STREAM_WHAT $RSOS_STREAM_SIZE $RSOS_LANG no_bt=$RSOS_STREAM_NO_BT" >> "$R/calls.log"
	echo "hint $RSOS_STREAM_HINT" >> "$R/calls.log"
	sleep 0.5
	exit "$(cat "$R/steam-end" 2>/dev/null || echo 0)"
	;;
*/usr/bin/rsos-stream) D=${0%/usr/bin/rsos-stream} ;;
*) D=${FAKE_STREAM_DIR:?FAKE_STREAM_DIR is not set} ;;
esac
mkdir -p "$D"
P=$D/pcs
[ -f "$P" ] || printf '%s\t%s\t%s\t%s\n' \
	00000000000000a1 "${FAKE_STREAM_FIRST:-ready}" 192.168.1.20 "Living Room" \
	00000000000000b2 off "" "Old Laptop" \
	00000000000000c3 new 192.168.1.30 "GAMING-PC" > "$P"
code=
while :; do
	case $1 in
	--state) shift 2 ;;
	--null) shift ;;
	--code) code=$2; shift 2 ;;
	*) break ;;
	esac
done
echo "$*" | sed 's| /tmp/.*| FILE|' >> "$D/calls.log"
case $1 in
watch)
	trap 'echo "watch ended" >> "$D/calls.log"; exit 0' TERM
	# ends with the menu, as the real one does
	menu=$PPID
	while kill -0 "$menu" 2> /dev/null; do
		cp "$P" "$2.new" && mv "$2.new" "$2"
		sleep 0.1
	done
	;;
pair)
	trap 'echo "pair stopped" >> "$D/calls.log"; exit 3' TERM
	sleep 0.3
	echo 4711 > "$code"
	i=0
	while [ $i -lt "${FAKE_STREAM_CODE_TENTHS:-15}" ]; do sleep 0.1; i=$((i + 1)); done
	[ -z "$FAKE_STREAM_FAIL" ] || { echo "it did not work"; exit "$FAKE_STREAM_FAIL"; }
	sed "/${T}$2${T}/s/${T}new${T}/${T}ready${T}/" "$P" > "$P.new" && mv "$P.new" "$P"
	;;
forget) grep -v "^$2$T" "$P" > "$P.new"; mv "$P.new" "$P" ;;
*) exit 2 ;;
esac
