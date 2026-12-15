#!/bin/sh
# The firmware in the emulator: SSH on localhost:2222, the webchat on https://localhost:8443, the bouncer on localhost:6697, the USB console here
# (or on a TCP port: SERIAL=tcp:127.0.0.1:4444,server,nowait). Needs ESP-IDF's environment and its qemu-xtensa tool.
set -e
cd "$(dirname "$0")/.."
B=build-qemu
idf.py -B $B -DSDKCONFIG=$B/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.qemu" build > $B.log 2>&1 || { tail -30 $B.log; exit 1; }
# SD=card.img: an SD card (a FAT image) on the SD bus
# a new image each time unless KEEP=1 (the settings live in it)
if [ -n "$KEEP" ] && [ -f $B/flash.bin ]; then  # the settings stay, the new firmware goes in (app at 0x20000, partitions.qemu.csv)
    dd if=$B/isekur-esp32.bin of=$B/flash.bin bs=65536 seek=2 conv=notrunc 2>/dev/null
else (cd $B && esptool --chip esp32s3 merge-bin --pad-to-size 16MB -o flash.bin @flash_args >/dev/null); fi
exec qemu-system-xtensa -M esp32s3 -m 8M -nographic -no-reboot \
    -drive file=$B/flash.bin,if=mtd,format=raw -global driver=ssi_psram,property=is_octal,value=true \
    -global driver=timer.esp32s3.timg,property=wdt_disable,value=true \
    -nic user,model=open_eth,hostfwd=tcp:127.0.0.1:${SSH_PORT:-2222}-:22,hostfwd=tcp:127.0.0.1:${WEB_PORT:-8443}-:443,hostfwd=tcp:127.0.0.1:${BNC_PORT:-6697}-:6697 \
    ${SD:+-drive file=$SD,if=sd,format=raw} -serial ${SERIAL:-mon:stdio}
