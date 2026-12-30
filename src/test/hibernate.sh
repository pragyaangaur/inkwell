#!/bin/sh
# Runs hibernate with its paths moved into a scratch directory, a file in
# place of the miscdata partition and stubs for the driver, and checks what it
# writes there, that it only runs on the Kindle it was written for, that it
# never touches a header it didn't write or can't read, that every failed step puts the
# header, the governor and the console setting back, and that after a power
# cut at any step the boot loader finds either no header or a whole one with
# the old memory image gone, and the next boot clears it.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
W=$(mktemp -d)
[ -n "$W" ] && [ -d "$W" ] || exit 1
trap 'rm -rf "${W:?}"' EXIT HUP INT TERM
mkdir "$W/bin"
sed -e "s@/proc/@$W/proc/@g" -e "s@\\([^c]\\)/sys/@\\1$W/sys/@g" -e "s@/dev/\\\${DISK}@$W/dev/\${DISK}@g" \
    -e "s@/dev/zero@$W/dev/zero@g" -e "s@/etc/own/@$W/etc/own/@" -e "s@/var/@$W/var/@g" -e "s@^T=.*@T=$W/tmp@" \
    -e "s@\\[ -b \\\$MISC \\]@[ -f \$MISC ]@" "$ROOT/src/rootfs/usr/local/bin/hibernate" > "$W/hibernate"
# /proc/sys moved with /proc.
if sed -e 's/#.*//' -e "s@$W[^ ]*@@g" -e 's@/dev/null@@g' "$W/hibernate" | grep -E '/(proc|sys|var|etc|dev)/'; then
    echo "hibernate: a path was not moved" >&2; exit 1
fi
MISC=$W/dev/mmcblk1p6 GOV=$W/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
CONSOLE=$W/sys/module/printk/parameters/console_suspend

# Every program that changes something goes through this. FAIL_ON holds
# patterns, split by ";", for calls that fail, and CUT_AT=n cuts the power
# just before the nth call, once half of what a dd would write is written.
cat > "$W/bin/fault" <<EOF
#!/bin/sh
name=\${0##*/}
call="\$name \$*"
real=\$(PATH=\$REAL_PATH command -v "\$name") || real=:
if [ -n "\${CUT_AT:-}" ]; then
    n=\$((\$(cat "$W/count" 2>/dev/null || echo 0) + 1))
    echo "\$n" > "$W/count"
    if [ "\$n" = "\$CUT_AT" ]; then
        case "\$call" in dd*of="$MISC"*seek=*)
            for a; do case \$a in if=*) in=\${a#if=} ;; seek=*) at=\${a#seek=} ;; esac; done
            head -c \$((\$(stat -c %s "\$in") / 2)) "\$in" > "$W/half"
            PATH=\$REAL_PATH dd if="$W/half" of="$MISC" bs=512 seek="\$at" conv=notrunc 2>/dev/null ;;
        esac
        kill -9 "\$(cat "$W/victim")"
        exit 1
    fi
fi
set -f
IFS=';'
for p in \${FAIL_ON:-}; do case "\$call" in \$p) exit 1 ;; esac; done
unset IFS
# READ_FAILS=n: the nth read of the header fails, before or half way.
case "\$call" in "dd if=$MISC "*"bs=4096 count=1")
    if [ -n "\${READ_FAILS:-}" ]; then
        echo x >> "$W/reads"
        if [ "\$(wc -l < "$W/reads")" = "\$READ_FAILS" ]; then
            [ -z "\${SHORT:-}" ] || PATH=\$REAL_PATH "\$real" "\$@" count=0
            exit "\${SHORT:-1}"
        fi
    fi ;;
esac
case "\$call" in "dd if=$W/dev/zero"*)
    if [ -n "\${ERASE_FAILS:-}" ] && [ -e "$W/awake" ]; then
        echo x >> "$W/erases"
        [ "\$(wc -l < "$W/erases")" -gt "\$ERASE_FAILS" ] || exit 1
    fi ;;
esac
case "\$name" in
blockdev | sync | hwclock) exit 0 ;;
lsmod) cat "$W/modules"; exit 0 ;;
mount) mkdir -p "$W/tmp/wfm/waveform_to_use"; cp "$W/panel.wrf" "$W/tmp/wfm/waveform_to_use/panel.wrf"; exit 0 ;;
umount) rm -rf "$W/tmp/wfm/waveform_to_use"; exit 0 ;;
esac
exec "\$real" "\$@"
EOF
chmod +x "$W/bin/fault"
for c in dd blockdev sync mount umount mv hwclock lsmod gzip cmp od awk; do ln -s fault "$W/bin/$c"; done
REAL_PATH=$PATH
export REAL_PATH

head -c 3104512 /dev/urandom > "$W/working_buffer"
head -c 60000 /dev/urandom > "$W/panel.wrf"
head -c 16777216 /dev/urandom > "$W/misc.old"
dd if=/dev/zero of="$W/misc.old" bs=512 count=9 conv=notrunc 2>/dev/null
touch "$W/modules"
fresh() { # a Kindle that can hibernate, with an old memory image
    for d in proc sys dev etc var tmp found count reads; do rm -rf "${W:?}/$d"; done
    mkdir -p "$W/proc/falcon" "$W/proc/device-tree" "$W/proc/eink/waveform" "$W/proc/1/root/etc" "$W/proc/sys/vm" "$W/dev" \
        "$W/etc/own" "$W/var/log" "${GOV%/*}" "${CONSOLE%/*}" "$W/sys/class/graphics/fb0" "$W/sys/devices/platform/falconblk" \
        "$W/sys/class/power_supply/bd71827_bat" "$W/sys/class/power_supply/bd71827_ac"
    printf 'amzn,imx6sll-rex\0fsl,imx6sll\0' > "$W/proc/device-tree/compatible"
    echo 'U:1072x1448p-0' > "$W/sys/class/graphics/fb0/modes"
    echo 'System Software Version: 042-juno_1204_moonshine_rex-360278' > "$W/proc/1/root/etc/version.txt"
    for n in "2 wfm 34816 8192" "6 miscdata 49152 32768" "7 snapshot 81920 524288"; do
        set -- $n
        p=$W/sys/class/block/mmcblk1p$1
        mkdir -p "$p"
        echo "$1" > "$p/partition"; echo "$3" > "$p/start"; echo "$4" > "$p/size"
        printf 'DEVNAME=mmcblk1p%s\nPARTN=%s\nPARTNAME=%s\n' "$1" "$1" "$2" > "$p/uevent"
    done
    touch "$W/etc/own/pw4-release" "$W/proc/mounts" "$W/proc/swaps" "$W/sys/devices/platform/falconblk/uevent"
    echo old > "$W/proc/falcon/invalidate"; echo none > "$W/proc/falcon/snap"; echo boot > "$W/proc/falcon/boot_status"
    ln -s "$W/working_buffer" "$W/proc/eink/waveform/working_buffer"
    echo 9b300000 > "$W/proc/eink/waveform/working_buffer_addr"
    echo 100.5 9 > "$W/proc/uptime"
    echo 80 > "$W/sys/class/power_supply/bd71827_bat/capacity"; echo 0 > "$W/sys/class/power_supply/bd71827_ac/online"
    echo interactive > "$GOV"; echo Y > "$CONSOLE"
    cp "$W/misc.old" "$MISC"
    ln -s /dev/zero "$W/dev/zero"
}
fail() { echo "hibernate: $1" >&2; cat "$W/var/log/own.log" "$W/out" >&2 2>/dev/null; exit 1; }
hib() { PATH="$W/bin:$REAL_PATH" sh -c 'echo $$ > "$1"; shift; exec sh "$@"' sh "$W/victim" "$W/hibernate" "$@" > "$W/out" 2>&1; }
header_empty() { [ "$(head -c 4096 "$MISC" | tr -d '\0' | wc -c)" = 0 ]; }
restored() {
    [ "$(cat "$GOV")" = interactive ] || fail "$1: the governor was not put back"
    [ "$(cat "$CONSOLE")" = Y ] || fail "$1: the console setting was not put back"
    [ ! -e "$W/tmp" ] || fail "$1: left files behind"
}
refuses() { # why [what the partition holds]: "now" must refuse, and write nothing
    if hib now; then fail "ran although: $1"; fi
    cmp -s "$MISC" "${2:-$W/misc.old}" || fail "wrote to the partition although: $1"
    [ "$(cat "$W/proc/falcon/snap")" = none ] || fail "took an image although: $1"
    restored "$1"
}
value() { sed -n "s/^$1=//p" "$W/header"; }
buffer_whole() { # file
    dd if="$1" bs=512 skip="$(value working_buffer_offset)" 2>/dev/null | head -c 3104512 | cmp -s - "$W/working_buffer"
}

# Hibernates and wakes. A copy of the partition as the image is taken is what
# the boot loader would find.
fresh
hib supported || fail "not supported on the Kindle it is for"
hib check || fail "check failed"
cmp -s "$MISC" "$W/misc.old" || fail "check wrote to the partition"
restored check
cp "$W/hibernate" "$W/plain"
sed "s@^echo 0h > @cp $MISC $W/found; echo 0h > @" "$W/plain" > "$W/hibernate"
hib now || fail "didn't hibernate"
cp "$W/plain" "$W/hibernate"
[ "$(cat "$W/proc/falcon/snap")" = 0h ] && [ "$(cat "$W/proc/falcon/invalidate")" = 1 ] || fail "wrong orders to the driver"
head -c 4096 "$W/found" | tr -d '\0' > "$W/header"
[ "$(value type)" = 1 ] && [ "$(value working_buffer_addr)" = 9b300000 ] && [ "$(value working_buffer_size)" = 3104512 ] || fail "wrong header"
buffer_whole "$W/found" || fail "wrong working buffer"
dd if="$W/found" bs=512 skip="$(value waveform_offset)" 2>/dev/null | head -c "$(value waveform_size)" | gzip -dc | cmp -s - "$W/panel.wrf" ||
    fail "wrong waveform"
header_empty && [ ! -e "$W/var/lib/hibernate/header" ] || fail "waking didn't clear the header"
[ "$(tail -c 12000000 "$MISC" | cksum)" = "$(tail -c 12000000 "$W/misc.old" | cksum)" ] || fail "wrote past the end of its data"
restored waking

# Not the edition, Kindle, firmware or partitions it was tested with.
fresh; rm "$W/etc/own/pw4-release"; refuses "the common edition"
if hib supported; then fail "offered in the common edition"; fi
fresh; printf 'amzn,imx7d-zelda\0' > "$W/proc/device-tree/compatible"; refuses "another Kindle"
fresh; echo 'U:600x800p-0' > "$W/sys/class/graphics/fb0/modes"; refuses "another panel"
for v in 'Version: 056-juno_1801_moonshine_rex-437162' 'Version: 042-juno_1204_moonshine_rex-360279' 'Version: 042-juno_1204_moonshine_rex-3602780' \
    'Version: 042-juno_1204_heisenberg_zelda-360278' ''; do
    fresh; echo "$v" > "$W/proc/1/root/etc/version.txt"; refuses "untested firmware $v"
done
fresh; rm "$W/proc/1/root/etc/version.txt"; refuses "unknown firmware"
fresh; echo PARTNAME=keys > "$W/sys/class/block/mmcblk1p6/uevent"; refuses "another partition name"
fresh; echo 49153 > "$W/sys/class/block/mmcblk1p6/start"; refuses "another partition start"
fresh; echo 65536 > "$W/sys/class/block/mmcblk1p7/size"; refuses "another snapshot partition"
fresh; echo "$MISC /x ext3 rw 0 0" > "$W/proc/mounts"; refuses "the partition is mounted"
fresh; rm "$W/proc/falcon/invalidate"; refuses "no way to drop the old image"
fresh; echo 9 > "$W/sys/class/power_supply/bd71827_bat/capacity"; refuses "a low battery"
fresh; echo 1 > "$W/sys/class/power_supply/bd71827_ac/online"; refuses "the cable is in"
fresh; echo "bcmdhd 1 0" > "$W/modules"; refuses "Wi-Fi is on"; : > "$W/modules"

# A header from Amazon's software: never touched, at a boot either.
fresh
printf 'splash_size=5\ntype=1\n' | dd of="$MISC" conv=notrunc 2>/dev/null
cp "$MISC" "$W/stock"
refuses "a stock snapshot" "$W/stock"
hib clear || fail "a boot with a stock snapshot failed"
mkdir -p "$W/var/lib/hibernate"
head -c 4096 "$W/working_buffer" > "$W/var/lib/hibernate/header"
if hib clear; then fail "took a stock snapshot for its own"; fi
cmp -s "$MISC" "$W/stock" || fail "a boot touched a stock snapshot"

# The same when it can't be read or compared: nothing is written.
unread=0
for how in "FAIL_ON=blockdev *" "FAIL_ON=cmp *" "FAIL_ON=od *" "FAIL_ON=awk *" "FAIL_ON=cmp *;od *;awk *" \
    "READ_FAILS=1" "READ_FAILS=2" "READ_FAILS=1 SHORT=0" "READ_FAILS=2 SHORT=0"; do
    for what in stock empty; do
        case "$what $how" in "empty READ_FAILS=2"* | "empty FAIL_ON=od *" | "empty FAIL_ON=awk *") continue ;; esac # not needed for that
        for mine in "" 1; do
            fresh
            [ $what = empty ] || cp "$W/stock" "$MISC"
            [ -z "$mine" ] || { mkdir -p "$W/var/lib/hibernate"; head -c 4096 "$W/working_buffer" > "$W/var/lib/hibernate/header"; }
            cp "$MISC" "$W/before"
            case "$how" in
            FAIL_ON*) export FAIL_ON="${how#*=}" ;;
            *) export READ_FAILS="${how#*=}"; case "$how" in *SHORT*) READ_FAILS=${READ_FAILS%% *}; export SHORT=0 ;; esac ;;
            esac
            refuses "$what, $how" "$W/before"
            if [ -n "$mine" ]; then
                rm -f "$W/reads"
                if hib clear; then fail "a boot was content with $what, $how"; fi
                cmp -s "$MISC" "$W/before" || fail "a boot wrote to $what, $how"
            fi
            unset FAIL_ON READ_FAILS SHORT
            unread=$((unread + 1))
        done
    done
done

# What a cut left of writing or erasing our own header: cleared at the next
# boot, wherever it was cut.
{ cat "$W/header"; head -c 4096 /dev/zero; } | head -c 4096 > "$W/own"
torn=0
for at in 1 20 60 100 "$(($(stat -c %s "$W/header") - 1))"; do
    for part in begin end; do
        fresh
        mkdir -p "$W/var/lib/hibernate"
        cp "$W/own" "$W/var/lib/hibernate/header"
        if [ $part = begin ]; then head -c "$at" "$W/own" | dd of="$MISC" conv=notrunc 2>/dev/null
        else dd if="$W/own" of="$MISC" bs=1 skip="$at" seek="$at" count=$((512 - at)) conv=notrunc 2>/dev/null; fi
        if header_empty; then fail "torn $part $at: nothing to clear"; fi
        hib clear || fail "torn $part $at: not recognised"
        header_empty && [ ! -e "$W/var/lib/hibernate/header" ] || fail "torn $part $at: not cleared"
        # One byte of someone else's in it, and it stays.
        cp "$W/own" "$W/var/lib/hibernate/header"
        printf '#' | dd of="$MISC" bs=1 seek=700 conv=notrunc 2>/dev/null
        cp "$MISC" "$W/stock"
        if hib clear; then fail "torn $part $at: took a header with other data for its own"; fi
        cmp -s "$MISC" "$W/stock" || fail "torn $part $at: touched a header with other data"
        torn=$((torn + 1))
    done
done

# The header can't be cleared on waking: tried again on the way out, and if
# that fails too, its copy stays for the next boot.
sed "s@^echo 0h > .*@&; touch $W/awake@" "$W/plain" > "$W/hibernate"
fresh
ERASE_FAILS=3 hib now || fail "a failed erase on waking: said it didn't hibernate"
header_empty && [ ! -e "$W/var/lib/hibernate/header" ] || fail "a failed erase on waking: not tried again"
restored "a failed erase on waking"
rm "$W/awake" "$W/erases"
fresh
ERASE_FAILS=99 hib now || fail "a failing erase on waking: said it didn't hibernate"
if header_empty; then fail "the erase didn't fail"; fi
[ -s "$W/var/lib/hibernate/header" ] || fail "a failing erase on waking: forgot the header is ours"
restored "a failing erase on waking"
hib clear && header_empty || fail "a failing erase on waking: the next boot didn't clear it"
rm "$W/awake" "$W/erases"
cp "$W/plain" "$W/hibernate"

# Each step failing: the drive that holds the waveform, each write, reading
# the header back once it is there, and the copy of the header.
failed=0
for f in 'mount *' 'gzip *' "dd*of=$MISC*seek=8 *" "dd*of=$MISC*seek=1*" "dd*of=$MISC*seek=0 *" "dd*if=$MISC*skip=0 *" 'mv *' 'sync *'; do
    fresh
    if FAIL_ON=$f hib now; then fail "carried on after a failed $f"; fi
    [ "$(cat "$W/proc/falcon/snap")" = none ] || fail "took an image after a failed $f"
    header_empty || fail "left a header after a failed $f"
    restored "a failed $f"
    failed=$((failed + 1))
done
fresh
echo snap > "$W/proc/falcon/boot_status"
if hib now; then fail "took a hibernation that never cut the power for one"; fi
header_empty || fail "left a header after a failed hibernation"
restored "a failed hibernation"

# The power cut before each step, and half way through each write.
cut=1 left=0
while :; do
    fresh
    if CUT_AT=$cut hib now; then break; fi
    if ! header_empty; then
        head -c 4096 "$MISC" | tr -d '\0' > "$W/header"
        [ "$(cat "$W/proc/falcon/invalidate")" = 1 ] || fail "cut $cut: a header with the old image still there"
        buffer_whole "$MISC" || fail "cut $cut: a header without the rest"
        left=$((left + 1))
    fi
    rm -rf "${W:?}/tmp" # as a boot does
    hib clear || fail "cut $cut: the next boot couldn't clear up"
    header_empty || fail "cut $cut: the next boot left the header"
    cut=$((cut + 1))
    [ $cut -lt 100 ] || fail "never finished"
done
[ $cut -gt 15 ] && [ $left -gt 0 ] || fail "the power cuts missed the header ($cut, $left)"
echo "hibernate: writes and restores, $failed failed steps and $((cut - 1)) power cuts ($left with a header), $torn torn headers, $unread that can't be read: ok"
