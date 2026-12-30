#!/bin/sh
# fake-rsos-video.sh - stands in for /usr/bin/rsos-video in check-video: the
# answers to --probe by file name, and a player that listens on the socket,
# writes down what it gets ($0.log) and keeps the place as mpv does.
log=$0.log
if [ "$1" = --probe ]; then
	case $2 in
	*4K*) printf 'codec_name=hevc\nwidth=3840\nheight=2160\npix_fmt=yuv420p10le\navg_frame_rate=24/1\n' ;;
	*Broken*) exit 1 ;;
	*) printf 'codec_name=h264\nwidth=1280\nheight=720\npix_fmt=yuv420p\navg_frame_rate=24/1\n' ;;
	esac
	exit 0
fi
echo "start ${RSOS_VIDEO_FILE##*/} resume=$RSOS_VIDEO_RESUME light=$RSOS_VIDEO_LIGHT lang=$RSOS_LANG" >> "$log"
case $RSOS_VIDEO_FILE in
*Broken*) exit 2 ;;
esac
exec python3 - "$log" "$RSOS_VIDEO_SOCKET" "$RSOS_VIDEO_STATE" "$RSOS_VIDEO_FILE" "${0%/usr/bin/*}" <<'PY'
import os, signal, socket, sys
log, sock, state, film, root = sys.argv[1:]
def note(t):
    with open(log, "a") as f:
        f.write(t + "\n")
def leave(why):                          # the place is kept
    with open(state + "/PLACE", "w") as f:
        f.write("start=60\n")
    note(why)
    os._exit(0)
signal.signal(signal.SIGTERM, lambda *a: leave("terminated"))
srv = socket.socket(socket.AF_UNIX)
srv.bind(sock)
srv.listen(1)
if "TV" in film:                         # a TV is plugged in during the film
    os.makedirs(root + "/sys/class/drm/card0-HDMI-A-1", exist_ok=True)
    with open(root + "/sys/class/drm/card0-HDMI-A-1/status", "w") as f:
        f.write("connected\n")
c, _ = srv.accept()
paused = False
for line in c.makefile():
    note(line.strip())
    if '"cycle","pause"' in line:
        paused = not paused
        c.sendall(b'{"event":"property-change","id":1,"name":"pause","data":%s}\n' % (b"true" if paused else b"false"))
    if '"write-watch-later-config"' in line:
        with open(state + "/PLACE", "w") as f:
            f.write("start=30\n")
    if '"quit"' in line:
        leave("quit")
    if '"seek",60' in line:              # to the end: as mpv, a place kept in a pause stays
        note("ended")
        os._exit(0)
PY
