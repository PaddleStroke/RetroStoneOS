#!/bin/bash
# "rsos-storage sd-full" (a starter card becomes a full system again) on loop
# devices: the saves of both disks, a full card, a second run after a failed
# one. Run as root (no build needed):
#   bash buildroot-external/board/retrostone2/tests/sd-full-test.sh
# In a private mount namespace, with BusyBox's file tools (busybox-static) and
# the host's sfdisk, partx, blkid and exFAT driver. The save rules themselves:
# board/common/tests/storage-saves-test.sh. RSOS_STORAGE_SCRIPT: another
# rsos-storage. About 1.5 GB in ${TMPDIR:-/tmp} meanwhile.
set -u
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
if [ "${1:-}" != inside ]; then
	exec unshare -n -m --propagation private bash "$0" inside
fi
HERE=$(cd "$(dirname "$0")" && pwd)
SCRIPT=${RSOS_STORAGE_SCRIPT:-$HERE/../rootfs-overlay/usr/bin/rsos-storage}
W=$(mktemp -d)
SD=
EMMC=
finish() {
	umount "$W/run/media/sd" "$W/data" 2> /dev/null
	[ -z "$SD" ] || losetup -d "$SD"
	[ -z "$EMMC" ] || losetup -d "$EMMC"
	rm -rf "$W"
}
trap finish EXIT
mkdir -p "$W/bin" "$W/data" "$W/run"
for a in awk cat cmp cp cut date dd du find grep head mkdir mv readlink rm rmdir sed sha256sum sort sync tail touch tr wc; do
	ln -s "$(command -v busybox)" "$W/bin/$a"
done
# (Ubuntu's BusyBox has no fsync)
printf '#!/bin/sh\nexec /usr/bin/sync "$1"\n' > "$W/bin/fsync"
# U-Boot's environment: only what was written
printf '#!/bin/sh\ncat "$2" > %s/env\n' "$W" > "$W/bin/fw_setenv"
printf '#!/bin/sh\nexit 1\n' > "$W/bin/fw_printenv"
chmod +x "$W/bin/fsync" "$W/bin/fw_setenv" "$W/bin/fw_printenv"
sed "s#^PATH=.*#PATH=$W/bin:/usr/bin:/usr/sbin:/bin:/sbin#" "$SCRIPT" > "$W/rsos-storage"
# not the host's caches
mount --bind /dev/null /proc/sys/vm/drop_caches 2> /dev/null

pass=0; fail=0
check() { if eval "$2"; then echo "  ok: $1"; pass=$((pass+1)); else echo "  FAIL: $1"; fail=$((fail+1)); fi; }
is() { [ "$(cat "$1" 2> /dev/null)" = "$2" ]; }
save() { mkdir -p "${1%/*}"; echo "$3" > "$1"; touch -d "$2" "$1"; }

# a disk of the image's layout (genimage.cfg) with a 64 MiB data partition
truncate -s 1100M "$W/emmc.img" "$W/sd.img"
for i in emmc sd; do
	printf 'label: dos\nunit: sectors\nstart=2105344, type=7\nstart=8192, size=1048576, type=83\nstart=1056768, size=1048576, type=83\n' |
		sfdisk -q "$W/$i.img"
	printf 'eGON.BT0' | dd of="$W/$i.img" bs=1 seek=8196 conv=notrunc status=none
done
# the starter card: no system entries
sfdisk -q --delete "$W/sd.img" 2 3
EMMC=$(losetup -P -f --show "$W/emmc.img")
SD=$(losetup -P -f --show "$W/sd.img")
sleep 1
mkfs.ext4 -q "${EMMC}p2"
mkfs.exfat "${EMMC}p1" > /dev/null
mkfs.exfat "${SD}p1" > /dev/null
echo "root=${EMMC}p2 ro" > "$W/cmdline"
mount -t exfat "${EMMC}p1" "$W/data" || { echo "FAIL: no exFAT driver"; exit 1; }
mkdir -p "$W/data/rsos" "$W/run/media/sd"
C=$W/run/media/sd
mount -t exfat "${SD}p1" "$C"
sd_full() {
	RSOS_STORAGE_BOOT_DISK=$EMMC RSOS_STORAGE_ENV_DISK=$SD RSOS_STORAGE_SD=$SD RSOS_STORAGE_EMMC=$EMMC \
		RSOS_RUN=$W/run RSOS_DATA_MNT=$W/data RSOS_KMSG=$W/kmsg RSOS_CMDLINE=$W/cmdline \
		dash "$W/rsos-storage" sd-full > "$W/out" 2>&1
}

echo "== the microSD is full"
save "$W/data/saves/gb/Gold.srm" "2026-06-01 12:00" "emmc new"
save "$W/data/saves/snes/Zelda.srm" "2026-01-01 12:00" "emmc old"
save "$C/saves/gb/Gold.srm" "2026-01-01 12:00" "card old"
save "$C/saves/gb/Gold.rtc" "2026-01-01 12:00" "card old"
save "$C/saves/snes/Zelda.srm" "2026-06-01 12:00" "card new"
dd if=/dev/zero of="$C/filler" bs=1M status=none 2> /dev/null
dd if=/dev/zero of="$C/filler2" bs=512 status=none 2> /dev/null
sd_full; rc=$?
check "it stops (nospace), the card's saves are as they were" '[ $rc != 0 ] && grep -q "^error nospace" "$W/run/storage-progress" &&
	is "$C/saves/gb/Gold.srm" "card old" && is "$C/saves/gb/Gold.rtc" "card old" && is "$C/saves/snes/Zelda.srm" "card new"'
check "still a starter card: no system on it, the boot state not written" \
	'[ -z "$(blkid -p -o value -s TYPE "${SD}p2")" ] && [ ! -e "$W/env" ]'

echo "== a second run, with room"
rm -f "$C/filler" "$C/filler2"
sd_full; rc=$?
[ $rc = 0 ] || sed 's/^/     | /' "$W/out"
check "it finishes" '[ $rc = 0 ] && is "$W/run/storage-progress" "100 done"'
check "the system is on the card, its boot state written" \
	'cmp -s "${EMMC}p2" "${SD}p2" && grep -q "^rsos_slot a" "$W/env"'
check "the newest saves" 'is "$C/saves/gb/Gold.srm" "emmc new" && is "$C/saves/snes/Zelda.srm" "card new"'
check "no old .rtc next to the new .srm" '[ ! -e "$C/saves/gb/Gold.rtc" ]'
check "the older ones in old-saves" 'is "$C/old-saves/1/saves/gb/Gold.srm" "card old" &&
	is "$C/old-saves/1/saves/gb/Gold.rtc" "card old" && is "$C/old-saves/1/saves/snes/Zelda.srm" "emmc old"'
check "a save keeps its date on exFAT" \
	'[ "$(stat -c %Y "$C/saves/gb/Gold.srm")" = "$(stat -c %Y "$W/data/saves/gb/Gold.srm")" ]'

echo "== a third run, before the restart: the microSD holds a system now"
rm -f "$W/env"
sd_full; rc=$?
check "refused (notstarter), the system untouched" '[ $rc != 0 ] && is "$W/run/storage-progress" "error notstarter" &&
	cmp -s "${EMMC}p2" "${SD}p2" && [ ! -e "$W/env" ]'

echo "sd-full: $pass passed, $fail failed"
[ "$fail" = 0 ]
