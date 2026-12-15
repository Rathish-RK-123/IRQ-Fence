#!/bin/sh
# build_rpi4_legacy.sh - Raspberry Pi 4 reference adapter: build the RC2 binary set (devc-irqf & co.) with the QNX toolchain that ships on the
# target image (QNX clang, invoked as cc/gcc). Run from the source root on the Pi:
#   sh adapters/rpi4_pl011/build/build_rpi4_legacy.sh [test]   (was build/build_native.sh in RC1/RC2)
# Writes only under ./out/native. Needs no privilege.
set -e
CC=${CC:-cc}
OUT=out/native
mkdir -p "$OUT"
CFLAGS="-std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror"
[ "$1" = "test" ] && CFLAGS="$CFLAGS -DIRQF_TEST"
CORE="core/irqf_bucket.c core/irqf_fsm.c telemetry/irqf_record.c telemetry/irqf_tele.c telemetry/irqf_mirror.c adapters/rpi4_pl011/pl011.c core/irqf_ring.c core/irqf_stats.c"
echo "# $(uname -a)"
echo "# $($CC --version | head -1)"
echo "# CFLAGS=$CFLAGS"
set -x
$CC $CFLAGS -o $OUT/irqf-test-core $CORE ledger/irqf_ledger.c ledger/irqf_ledger_proto.c ledger/irqf_ledger_store.c supervisor/irqf_sup_fsm.c tests/test_core.c
$CC $CFLAGS -o $OUT/devc-irqf $CORE adapters/rpi4_pl011/irqf_drv.c adapters/rpi4_pl011/irqf_dev.c adapters/rpi4_pl011/irqf_pty.c
$CC $CFLAGS -o $OUT/irqf-guard guard/irqf_guard.c core/irqf_fsm.c core/irqf_bucket.c telemetry/irqf_record.c telemetry/irqf_mirror.c
$CC $CFLAGS -o $OUT/irqf-ledgerd qnx/irqf_ledgerd.c ledger/irqf_ledger.c ledger/irqf_ledger_proto.c ledger/irqf_ledger_store.c
$CC $CFLAGS -o $OUT/irqf-supervisor supervisor/irqf_supervisor.c supervisor/irqf_sup_fsm.c
$CC $CFLAGS -o $OUT/pl011-peek adapters/rpi4_pl011/tools/pl011_peek.c
$CC $CFLAGS -o $OUT/pl011-clkprobe adapters/rpi4_pl011/tools/pl011_clkprobe.c
$CC $CFLAGS -o $OUT/irqf-timing tools/irqf_timing.c
set +x
ls -l $OUT
