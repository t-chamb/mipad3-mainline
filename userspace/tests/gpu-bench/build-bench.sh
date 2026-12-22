#!/bin/bash
# build-bench.sh: builds rendertest for this machine (two compilers) and for the tablet,
# and fillbench, compbench and ubotest for the tablet.
set -e
W=/mnt/aosp/tmp/work/linux
S=$W/sysroot
M=/mnt/aosp/mainline/mesa-26.3.1
cd "$W/bench"
cc -O2 -Wall -Wextra -o rendertest.host rendertest.c -lEGL -l:libGLESv2.so.2
clang-21 -O2 -Wall -Wextra -o rendertest.host-clang rendertest.c -lEGL -l:libGLESv2.so.2
clang-21 --target=aarch64-linux-gnu --sysroot=$S -O2 -Wall -Wextra -DHAVE_GBM -o rendertest rendertest.c \
  -I$M/src/gbm/main -I$S/usr/include/libdrm -L$S/usr/lib/aarch64-linux-gnu -l:libgbm.so.1 -lEGL -lGLESv2
file rendertest | cut -c1-80
clang-21 --target=aarch64-linux-gnu --sysroot=$S -O2 -Wall -Wextra -o fillbench fillbench.c \
  -I$M/src/gbm/main -I$S/usr/include/libdrm -L$S/usr/lib/aarch64-linux-gnu -l:libgbm.so.1 -lEGL -lGLESv2
for t in compbench ubotest; do
  clang-21 --target=aarch64-linux-gnu --sysroot=$S -O2 -Wall -Wextra -o $t $t.c \
    -I$M/src/gbm/main -I$S/usr/include/libdrm -L$S/usr/lib/aarch64-linux-gnu -l:libgbm.so.1 -lEGL -lGLESv2
done
