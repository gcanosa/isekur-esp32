#!/bin/sh
# isekur-esp32-n16r8.zip from what idf.py build left in build/: the two images and the licences.
set -e
cd "$(dirname "$0")/.."
d=isekur-esp32-n16r8
rm -rf build/$d build/$d.zip
mkdir -p build/$d
(cd build && python -m esptool --chip esp32s3 merge-bin -o $d/new-board.bin @flash_args)
cp build/isekur-esp32.bin build/$d/update.bin
cp README.md build/$d/
cp LICENSE build/$d/LICENSE
cp managed_components/david-cermak__libssh/libssh-mirror/COPYING build/$d/LICENSE.libssh
cp "$IDF_PATH/LICENSE" build/$d/LICENSE.esp-idf
(cd build && python -m zipfile -c $d.zip $d)
# for /update: the firmware alone, and its sha256 beside it (the board won't take one it can't check)
cp build/isekur-esp32.bin build/$d.bin
(cd build && python -c "import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest() + '  ' + sys.argv[1])" $d.bin > $d.bin.sha256)
# for check_updates: the version alone, beside them (<update.url>.version)
sed -n 's/^#define ISEKUR_VERSION "\(.*\)"$/\1/p' main/irc.h > build/$d.bin.version
test -s build/$d.bin.version
ls -l build/$d build/$d.zip build/$d.bin build/$d.bin.sha256 build/$d.bin.version
