#!/bin/sh
# n64-cc.sh <compiler> <arguments>: runs the compiler with the options in
# $N64_CC_ALL after everything else, so they win over the ones of the
# emulator's Makefile, plus $N64_CC_REST for every file outside
# mupen64plus-core/ and $N64_CXX_ALL for C++.
#
# $N64_CC_REST is the compact (Thumb-2) code. mupen64plus-core/ must stay
# normal ARM code: the game code that the recompiler writes at run time calls
# into it with a plain "bl", which cannot switch between the two.
# libretro-parallel-n64.mk; docs/cores.md, "The trained N64 build".
cc=$1
shift
rest=$N64_CC_REST
for a in "$@"; do
	case "$a" in
	mupen64plus-core/*.c | mupen64plus-core/*.cpp | mupen64plus-core/*.S) rest= ;;
	esac
done
# shellcheck disable=SC2086 # several options in one variable
case "$cc" in
*++*) exec $cc "$@" $N64_CC_ALL $rest $N64_CXX_ALL ;;
*) exec $cc "$@" $N64_CC_ALL $rest ;;
esac
