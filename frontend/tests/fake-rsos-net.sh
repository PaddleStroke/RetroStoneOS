#!/bin/sh
# Stands in for rsos-net in check-ui: "wifi scan <file>" finds a few networks
# (names escaped as wpa_cli prints them, one with a line break; an open one
# with the name of a secured one; the last cannot be joined), the rest is
# noted in <this script>.log.
if [ "$2" = scan ]; then
	printf '%s\t%s\t%s\n' 78 1 'Home Net' 62 0 'Cafe \"Zoe\"' 55 0 'Home Net' 40 1 'Bad\nname' \
		90 2 'Office' > "$3"
else
	echo "$*" >> "$0.log"
fi
