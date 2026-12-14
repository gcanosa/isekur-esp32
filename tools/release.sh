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
ls -l build/$d build/$d.zip
