#!/bin/sh
# build_rpi4.sh - OPTIONAL Raspberry Pi 4 (BCM2711, PL011) reference adapter.
# Builds, into out/rpi4 only (never deploys):
#   - the RC2 binary set (devc-irqf, devc-irqf-test, irqf-test-core, ...) via
#     build_rpi4_legacy.sh (identical commands, sources moved to this adapter)
#   - irqf-host-pl011 / irqf-host-pl011-test: the GENERIC host (fw/qnx) with
#     the PL011 device module
# Run from the repository root on the Pi:   sh adapters/rpi4_pl011/build/build_rpi4.sh
set -e
CC=${CC:-cc}
OUT=out/rpi4
mkdir -p $OUT/test
CFLAGS="-std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror"
sh adapters/rpi4_pl011/build/build_rpi4_legacy.sh test
cp out/native/devc-irqf $OUT/devc-irqf-test
sh adapters/rpi4_pl011/build/build_rpi4_legacy.sh
for b in devc-irqf irqf-guard irqf-supervisor irqf-ledgerd irqf-test-core irqf-timing pl011-peek pl011-clkprobe; do cp out/native/$b $OUT/; done
[ -f out/fw/libirqf_qnx.a ] || sh build/build_framework.sh > /dev/null
L="out/fw/libirqf_qnx.a out/fw/libirqf_core.a"
set -x
$CC $CFLAGS -o $OUT/irqf-host-pl011 adapters/rpi4_pl011/irqf_host_pl011.c adapters/rpi4_pl011/pl011.c $L
$CC $CFLAGS -DIRQF_TEST -o $OUT/irqf-host-pl011-test adapters/rpi4_pl011/irqf_host_pl011.c adapters/rpi4_pl011/pl011.c $L
set +x
ls -l $OUT
