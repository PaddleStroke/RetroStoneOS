#!/bin/sh
# Stands in for rsos-net in check-ui: "wifi scan <file>" finds three networks
# (names escaped as wpa_cli prints them, the last with a line break), the
# rest is noted in <this script>.log.
if [ "$2" = scan ]; then
	printf '%s\t%s\t%s\n' 78 1 'Home Net' 62 0 'Cafe \"Zoe\"' 40 1 'Bad\nname' > "$3"
else
	echo "$*" >> "$0.log"
fi
