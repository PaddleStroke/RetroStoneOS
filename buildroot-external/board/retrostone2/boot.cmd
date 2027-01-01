# RetroStoneOS boot script (A/B). post-build.sh compiles it to /boot/boot.scr
# in each root filesystem. U-Boot's bootcmd runs the one of the current slot
# (falling back to the other slot's copy if it cannot be loaded).
#
# Boot state, in the redundant U-Boot environment (raw, at 1 MiB on the card;
# fw_printenv/fw_setenv from Linux; docs/build.md "A/B slots"):
#   rsos_slot      a|b  slot to boot (default a)
#   rsos_ok        1    the slot is confirmed (it reached a stable menu once)
#                  0    freshly updated slot, on trial
#   rsos_tries     N    trial slot: boots left before falling back
#   rsos_fails     N    confirmed slot: boots in a row that did not reach
#                       rsos-boot-ok (panic, hang, power cut before the
#                       stability window)
#   rsos_fallback  a|b  the slot this one fell back from (no ping-pong);
#                       cleared when the running slot is confirmed
#   rsos_bad       a|b  an updated slot that never got confirmed (its trial
#                       ran out): U-Boot never falls back to it. Only the
#                       updater's next write of the boot state (a new
#                       system in a slot) clears it, never a confirmation
#   rsos_good      a|b  the last slot that rsos-boot-ok confirmed
#   rsos_rounds    N    slots that ran out of boots (or could not be loaded)
#                       since the last confirmed boot: the failure budget
#   rsos_maxfails  N    fallback threshold for a confirmed slot (default 3;
#                       0 = never count, no environment write on a normal
#                       boot)
#   rsos_maxrounds N    failure budget (default 4, about two full rounds of
#                       both slots): power off when rsos_rounds reaches it
#   rsos_lowvolt   trial|failed  the cpu-lowvolt test overlay (see below)
#
# Every boot is counted before the kernel starts, and Linux undoes the count:
#   - trial slot (rsos_ok=0): rsos_tries - 1 at each boot; at 0, fall back;
#   - confirmed slot: rsos_fails + 1 at each boot; once it has reached
#     rsos_maxfails, fall back.
#   /usr/bin/rsos-boot-ok confirms the running slot once the menu is up, the
#   network drivers are loaded and 30 s have passed without a problem
#   (rsos_ok=1 rsos_tries=0 rsos_fails=0 rsos_good=<slot>, rsos_fallback and
#   rsos_rounds cleared); an orderly shutdown before that (rcK: "rsos-boot-ok
#   refund") gives the try back. So a kernel that panics (panic=10), hangs
#   (hardware watchdog, lockup detectors) or loses power before the window,
#   N times in a row, makes U-Boot boot the other slot, even if it was
#   confirmed before.
#   Cost: one saveenv here per counted boot (+ one fw_setenv from Linux about
#   40 s later, in the background). TODO(hw): measure the saveenv time
#   (bootstage marks "boot.scr" -> "env-saved").
# A slot that runs out of boots ("exhausted") counts one round
# (rsos_rounds + 1); a trial slot (rsos_ok=0) is also marked rsos_bad. Then:
#   - the budget is spent (rsos_rounds = rsos_maxrounds): power off. The next
#     power-on starts a fresh budget on the last confirmed slot (rsos_good);
#   - else switch to the other slot when it has a kernel, is not rsos_bad,
#     and either did not fail before in this episode (rsos_fallback) or is
#     the last confirmed slot (both slots failed: prefer rsos_good); mark it
#     confirmed and remember rsos_fallback;
#   - else stay and count again from 1.
# The kernel command line says rsos.boot=pending when this boot was counted.
# If the kernel or the device tree cannot be loaded, or bootz returns, the
# script switches to the other slot at once (reset) when it has a kernel and
# is not rsos_bad (one round of the budget), or powers off (and resets, in
# case the power-off returns): it never stops at a U-Boot prompt.
#
# Updater contract: write the inactive slot, then in one "fw_setenv -s":
#   rsos_slot <new>, rsos_ok 0, rsos_tries 3, rsos_fails 0, rsos_fallback,
#   rsos_bad and rsos_rounds (empty)
# The protection against a bad slot needs this script in the slot that runs
# (U-Boot sources the selected slot's boot.scr): a slot with an older script
# may still fall back to a slot marked bad.
# Counters: 1..9 (setexpr works in hex).
# The saved environment is a full copy of U-Boot's (including bootcmd and the
# transient "silent", which keeps the console quiet from the environment load
# on): an updater that replaces U-Boot must rewrite it, keeping the rsos_*
# variables. Updates never touch U-Boot itself (not A/B).
#
# Optional settings, also in the U-Boot environment (fw_setenv):
#   rsos_overlays   e.g. "emmc sata": /boot/overlays/<name>.dtbo to apply
#                   (Settings > Storage writes it through rsos-storage;
#                   "emmc" is implied when booted from the eMMC)
#                   "cpu-lowvolt" (a test that may freeze the board) is
#                   one-shot: applied with rsos_lowvolt=trial, which
#                   rsos-boot-ok clears when that boot is confirmed (or given
#                   back); a boot that finds "trial" still set skips it and
#                   sets rsos_lowvolt=failed (skipped until
#                   "fw_setenv rsos_lowvolt")
#   rsos_model      pro|regular, probed at the first start (see below;
#                   informative: it never changes rsos_overlays)
#   rsos_cpuspeed   1|2: the overlay cpu-oc1/cpu-oc2 as a trial (rsos_cpuoc,
#                   rsos_cputry), only on the chip rsos_cpuchip (see below)
#   rsos_extraargs  appended to the kernel command line (e.g. "initcall_debug")
#   rsos_verbose    1: U-Boot prints on the UART (silent otherwise, see bootcmd)
#
# Boot timing: "bootstage mark" records a timestamp (microseconds since
# power-on); Linux gets them all in /proc/device-tree/bootstage/ and the boot
# logger writes rsos/logs/boot<N>/bootstage.txt (docs/build.md, "Boot time").
# An older U-Boot without the command just prints an error and goes on.
#
# The script uses hush local variables (l_*): they are never written to the
# environment. (An environment variable of the same name shadows a hush
# variable, as bootcmd's old "for rsos_p" loop showed on QEMU: hence the
# prefix.)

bootstage mark boot.scr

# The disk of the system (bootcmd's rsos_sysdev: 0 = microSD, 1 = the Pro's
# eMMC after Settings > Storage > Install to internal storage; the eMMC also
# when U-Boot started from a starter card, a microSD with only the boot
# loader and games). Linux names them the same way (DT aliases: mmcblk0 =
# microSD, mmcblk1 = eMMC). With the system on the eMMC, its overlay is always
# applied: the base DT has mmc2 disabled, and Linux could not find its root
# filesystem without it. U-Boot's environment is on the disk it started from
# (mmc_bootdev): rsos.envdev tells Linux (rcS: /dev/rsos-disk).
l_dev=0
if test "${rsos_sysdev}" = 1; then
	l_dev=1
elif test "${mmc_bootdev}" = 1; then
	l_dev=1
fi
l_envdev=0
if test "${mmc_bootdev}" = 1; then
	l_envdev=1
fi

l_save=0
# The model: the RetroStone2 Pro has the 16 GB eMMC U23 (and the M.2 slot
# J1), the regular RetroStone2 has neither. The first start (rsos_model
# empty) probes U-Boot's mmc 1 (the eMMC) once and saves rsos_model=pro or
# regular, for Settings > Storage (a regular unit's menu hides the internal
# storage). Nothing else changes: rsos_overlays stays the user's (the eMMC
# and the M.2 SATA slot are off by default, for a fast start; Settings >
# Storage turns them on). Only with this system's bootcmd (it sets
# rsos_sysdev): an older U-Boot, kept by a card updated over the air, has no
# mmc 1 and would take a Pro for a regular unit; rsos_model then stays
# empty (the menu shows the storage settings). "rsos-storage redetect"
# (Settings > Storage > Detect the model again) clears rsos_model: the next
# start probes again.
if test -z "${rsos_model}" && test -n "${rsos_sysdev}"; then
	if test ${l_dev} = 1; then
		setenv rsos_model pro
	elif mmc dev 1; then
		setenv rsos_model pro
	else
		setenv rsos_model regular
	fi
	mmc dev ${l_envdev}
	echo "rsos: model ${rsos_model}"
	l_save=1
fi

l_ovs="${rsos_overlays}"
if test ${l_dev} = 1; then
	l_hasemmc=0
	for l_ov in ${rsos_overlays}; do
		if test "${l_ov}" = "emmc"; then
			l_hasemmc=1
		fi
	done
	if test ${l_hasemmc} = 0; then
		l_ovs="emmc ${rsos_overlays}"
	fi
fi

# First boot (no saved environment yet): store the defaults, so that
# fw_setenv in Linux always finds a valid environment written by this U-Boot
# (otherwise it would start from its own built-in default environment,
# including a foreign bootcmd).
if test -z "${rsos_slot}"; then
	setenv rsos_slot a
	setenv rsos_ok 1
	setenv rsos_tries 0
	l_save=1
fi

if test "${rsos_slot}" != "b"; then
	setenv rsos_slot a
fi
if test "${rsos_ok}" != "0"; then
	setenv rsos_ok 1
fi
l_maxfails=3
if test -n "${rsos_maxfails}"; then
	l_maxfails=${rsos_maxfails}
fi
l_maxrounds=4
if test -n "${rsos_maxrounds}"; then
	l_maxrounds=${rsos_maxrounds}
fi
if test -z "${rsos_rounds}"; then
	setenv rsos_rounds 0
fi

l_fallback=0
l_off=0
l_state=ok
if test "${rsos_ok}" = "0"; then
	if test -n "${rsos_tries}" && test ${rsos_tries} -gt 0; then
		setexpr rsos_tries ${rsos_tries} - 1
		echo "rsos: trying unconfirmed slot ${rsos_slot}, ${rsos_tries} tries left after this one"
	else
		l_fallback=1
	fi
	l_save=1
	l_state=pending
elif test ${l_maxfails} -gt 0; then
	if test -z "${rsos_fails}"; then
		setenv rsos_fails 0
	fi
	if test ${rsos_fails} -ge ${l_maxfails}; then
		l_fallback=1
	else
		setexpr rsos_fails ${rsos_fails} + 1
	fi
	l_save=1
	l_state=pending
fi

if test "${rsos_slot}" = "b"; then
	l_other=a
	l_opart=2
else
	l_other=b
	l_opart=3
fi
if test ${l_fallback} = 1; then
	if test "${rsos_ok}" = "0"; then
		# An update that never got confirmed: never boot it again by
		# falling back (the updater's next write of the slot clears it).
		echo "rsos: updated slot ${rsos_slot} was never confirmed: marking it bad"
		setenv rsos_bad ${rsos_slot}
	fi
	setexpr rsos_rounds ${rsos_rounds} + 1
	if test ${rsos_rounds} -ge ${l_maxrounds}; then
		echo "rsos: ${rsos_rounds} slot failures without a confirmed boot"
		l_off=1
	elif test "${rsos_bad}" = "${l_other}"; then
		echo "rsos: slot ${rsos_slot} failed too often, slot ${l_other} is marked bad: staying on ${rsos_slot}"
	elif test -e mmc ${l_dev}:${l_opart} /boot/zImage; then
		if test "${rsos_fallback}" != "${l_other}" || test "${rsos_good}" = "${l_other}"; then
			echo "rsos: slot ${rsos_slot} failed too often, falling back to slot ${l_other}"
			setenv rsos_fallback ${rsos_slot}
			setenv rsos_slot ${l_other}
		else
			echo "rsos: slot ${rsos_slot} fails too, and slot ${l_other} failed before: staying on ${rsos_slot}"
		fi
	else
		echo "rsos: slot ${l_other} has no kernel: staying on ${rsos_slot}"
	fi
	# This boot is the first counted boot of the slot now selected.
	setenv rsos_ok 1
	setenv rsos_tries 0
	setenv rsos_fails 1
fi

# The failure budget is spent: power off rather than loop with the panel
# powered and no picture. The next power-on starts a fresh budget, on the
# last confirmed slot unless it is marked bad. ("reset" in case the
# power-off returns: never a U-Boot prompt.)
if test ${l_off} = 1; then
	if test -n "${rsos_good}" && test "${rsos_good}" != "${rsos_bad}"; then
		setenv rsos_slot ${rsos_good}
	fi
	setenv rsos_rounds 0
	setenv rsos_ok 1
	setenv rsos_tries 0
	setenv rsos_fails 0
	setenv rsos_fallback
	setenv rsos_p
	setenv silent
	echo "rsos: no slot starts, powering off (next power-on: slot ${rsos_slot})"
	saveenv
	poweroff
	reset
fi

if test "${rsos_slot}" = "b"; then
	l_part=3
	l_other=a
	l_opart=2
else
	l_part=2
	l_other=b
	l_opart=3
fi

# cpu-lowvolt: one boot at a time until a boot with it is confirmed (a
# freeze at 1.0 V must not come back after every watchdog reset).
l_lowvolt=0
if test -n "${l_ovs}"; then
	for l_ov in ${l_ovs}; do
		if test "${l_ov}" = "cpu-lowvolt"; then
			l_lowvolt=1
		fi
	done
fi
if test ${l_lowvolt} = 1; then
	if test "${rsos_lowvolt}" = "trial"; then
		echo "rsos: the last boot with overlay cpu-lowvolt was not confirmed: skipping it (fw_setenv rsos_lowvolt to try again)"
		setenv rsos_lowvolt failed
		l_lowvolt=0
		l_save=1
	elif test "${rsos_lowvolt}" = "failed"; then
		echo "rsos: overlay cpu-lowvolt skipped (rsos_lowvolt=failed)"
		l_lowvolt=0
	else
		setenv rsos_lowvolt trial
		l_save=1
	fi
fi

# CPU speed (Settings > Power > CPU speed, /usr/bin/rsos-cpuspeed):
# rsos_cpuspeed 1 or 2 adds the overlay cpu-oc1 (1008 MHz) or cpu-oc2
# (1056 MHz). Every start with it is a trial (rsos_cpuoc=trial) that only an
# orderly shutdown ends (rcK: rsos-cpuspeed shutdown): a start that finds
# "trial" still set (the last one froze, lost power or was turned off with
# the power button) skips it and sets rsos_cpuoc=failed, which stays until
# the menu sets a level again.
# Both levels run the CPU above its maximum voltage, so the player accepts
# that for one console, not for every console the card is put into:
# rsos_cpuchip is the serial number of the chip it was chosen on (the four
# words of the A20's security ID, as "%x-%x-%x-%x"). On another chip nothing
# is applied or changed. It is read from the chip: the variable "serial#" is
# saved with the environment and goes with the card. All zero: a chip
# without a number, never a match.
l_cpuoc=0
l_chip=
if test "${rsos_cpuspeed}" = 1 || test "${rsos_cpuspeed}" = 2; then
	setexpr.l rsos_t *1c23800
	l_chip="${rsos_t}"
	setexpr.l rsos_t *1c23804
	l_chip="${l_chip}-${rsos_t}"
	setexpr.l rsos_t *1c23808
	l_chip="${l_chip}-${rsos_t}"
	setexpr.l rsos_t *1c2380c
	l_chip="${l_chip}-${rsos_t}"
	setenv rsos_t
fi
if test -n "${l_chip}"; then
	if test "${rsos_cpuchip}" != "${l_chip}" || test "${l_chip}" = "0-0-0-0"; then
		echo "rsos: CPU speed ${rsos_cpuspeed} was chosen on another console: normal speed"
	elif test "${rsos_cpuoc}" = "trial"; then
		echo "rsos: the last start with CPU speed ${rsos_cpuspeed} did not shut down cleanly: normal speed"
		setenv rsos_cpuoc failed
		l_save=1
	elif test "${rsos_cpuoc}" = "failed"; then
		echo "rsos: CPU speed ${rsos_cpuspeed} skipped (rsos_cpuoc=failed)"
	else
		# (the overlay is added below, once this is safely on the card)
		setenv rsos_cpuoc trial
		if test -z "${rsos_cputry}"; then
			setenv rsos_cputry 0
		fi
		setexpr rsos_cputry ${rsos_cputry} + 1
		l_save=1
		l_cpuoc=1
	fi
fi

if test ${l_save} = 1; then
	# (the bootcmd of older images left its variable rsos_p there)
	setenv rsos_p
	l_saved=0
	if saveenv; then
		l_saved=1
	fi
	bootstage mark env-saved
fi

# The faster CPU only when its trial is on the card: a freeze would not be
# remembered otherwise, and every start would try it again. A worn card may
# also take a write without an error and lose it, so the environment is read
# back: one of its two copies (64 KiB at 1 MiB, each with a 5-byte header)
# must hold rsos_cputry, a number no earlier start had.
if test ${l_cpuoc} = 1; then
	l_cpuoc=0
	l_try="${rsos_cputry}"
	if test ${l_saved} = 1 && mmc dev ${l_envdev} && mmc read ${kernel_addr_r} 800 100; then
		for l_off in 5 10005; do
			if test ${l_cpuoc} = 0; then
				setexpr rsos_t ${kernel_addr_r} + ${l_off}
				if env import -b ${rsos_t} fffb rsos_cputry; then
					if test "${rsos_cputry}" = "${l_try}"; then
						l_cpuoc=1
					fi
				fi
			fi
		done
	fi
	setenv rsos_t
	setenv rsos_cputry ${l_try}
	if test ${l_cpuoc} = 1; then
		l_ovs="${l_ovs} cpu-oc${rsos_cpuspeed}"
	else
		echo "rsos: the trial of CPU speed ${rsos_cpuspeed} could not be saved: normal speed"
	fi
fi

# "quiet": printing the whole kernel log on the 115200 baud UART cost ~1.4 s
# on the first hardware boot. The full log is still in dmesg (and in
# RETROSTONE/rsos/logs/). For a verbose console: fw_setenv rsos_extraargs loglevel=7
# driver_async_probe: probe these drivers in a worker thread, in parallel with
# the rest of the boot (the microSD and the root filesystem mount do not wait
# for them): the two UARTs (console, Bluetooth serdev), the OTG controller
# (host-only port) and the thermal sensor. The EHCI/OHCI and SD/SDIO host
# drivers already probe asynchronously. The audio codec is left out on
# purpose: it must stay ALSA card 0 (rcS, the frontend), and an asynchronous
# probe could let the HDMI audio card take that number.
# axp20x-i2c (boot round 3): the AXP209 MFD probe (regulators, ADC, battery,
# power key; tens of I2C transfers) ran synchronously inside the I2C
# controller's initcall. Nothing on the way to the root filesystem and init
# needs it (the SD card is on the fixed 3.3 V rail, rsos-bootreason reads the
# AXP through /dev/i2c-0); its consumers (cpufreq, the analog stick) wait for
# it through deferred probing.
#
# DEV IMAGE ONLY (boot round 3): "initcall_debug log_buf_len=1M" make the
# kernel log every initcall and driver probe with its duration (at debug
# level: the console stays quiet) and the boot logger writes
# rsos/logs/boot<N>/initcalls.txt. The logging itself costs some time (a few
# tens of ms in total, spread over the initcalls). The release build
# (BR2_RETROSTONE_RELEASE, docs/build.md "Release build") removes both words:
# post-build.sh deletes " initcall_debug log_buf_len=1M" from this line.
setenv bootargs "console=ttyS0,115200 root=/dev/mmcblk${l_dev}p${l_part} rootfstype=ext4 rootwait ro quiet panic=10 consoleblank=0 driver_async_probe=dw-apb-uart,musb-sunxi,sun4i-ts,axp20x-i2c initcall_debug log_buf_len=1M rsos.slot=${rsos_slot} rsos.boot=${l_state} rsos.envdev=mmcblk${l_envdev} ${rsos_extraargs}"

bootstage mark load-zImage
if load mmc ${l_dev}:${l_part} ${kernel_addr_r} /boot/zImage; then
	bootstage mark zImage-loaded
	if load mmc ${l_dev}:${l_part} ${fdt_addr_r} /boot/sun7i-a20-retrostone2.dtb; then
		bootstage mark dtb-loaded
		if test -n "${l_ovs}"; then
			fdt addr ${fdt_addr_r}
			fdt resize 65536
			for l_ov in ${l_ovs}; do
				if test "${l_ov}" = "cpu-lowvolt" && test ${l_lowvolt} = 0; then
					true
				elif load mmc ${l_dev}:${l_part} ${fdtoverlay_addr_r} /boot/overlays/${l_ov}.dtbo; then
					if fdt apply ${fdtoverlay_addr_r}; then
						echo "rsos: overlay ${l_ov} applied"
					else
						# A failed fdt apply leaves the DT in an undefined state
						echo "rsos: overlay ${l_ov} failed, reloading the base DT"
						load mmc ${l_dev}:${l_part} ${fdt_addr_r} /boot/sun7i-a20-retrostone2.dtb
						fdt addr ${fdt_addr_r}
						fdt resize 65536
					fi
				fi
			done
			bootstage mark overlays-applied
		fi
		bootz ${kernel_addr_r} - ${fdt_addr_r}
	fi
fi

# Only reached when the kernel or the DTB cannot be loaded, or bootz fails
# (missing or corrupt kernel): never stop at a prompt. Switch to the other
# slot at once when it has a kernel and is not marked bad (one round of the
# failure budget: two unloadable slots cannot ping-pong for ever), else power
# off. (The slot that failed before, rsos_fallback, is tried too: it may
# well boot, and powering off at every power-on would be worse.) A trial slot
# that cannot be loaded is marked bad.
setenv silent
echo "rsos: cannot boot slot ${rsos_slot} (partition ${l_part})"
if test "${rsos_ok}" = "0"; then
	setenv rsos_bad ${rsos_slot}
fi
setexpr rsos_rounds ${rsos_rounds} + 1
setenv rsos_ok 1
setenv rsos_tries 0
setenv rsos_fails 0
setenv rsos_p
if test ${rsos_rounds} -lt ${l_maxrounds} && test "${rsos_bad}" != "${l_other}" && test -e mmc ${l_dev}:${l_opart} /boot/zImage; then
	echo "rsos: switching to slot ${l_other}"
	setenv rsos_fallback ${rsos_slot}
	setenv rsos_slot ${l_other}
	setenv silent 1
	saveenv
	reset
fi
# The next power-on starts a fresh budget, on the last confirmed slot.
if test -n "${rsos_good}" && test "${rsos_good}" != "${rsos_bad}"; then
	setenv rsos_slot ${rsos_good}
fi
setenv rsos_rounds 0
setenv rsos_fallback
echo "rsos: no slot can be booted, powering off (next power-on: slot ${rsos_slot})"
saveenv
poweroff
reset
