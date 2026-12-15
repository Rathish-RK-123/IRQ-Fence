#!/bin/sh
# build_framework.sh - build the GENERIC IRQ-Fence QNX framework. Uses no
# file under adapters/rpi4_pl011 (verified after the build: no PL011 symbol
# in any output). Writes only under ./out/fw. Needs no privilege.
#   sh build/build_framework.sh            # native on a QNX 8.0 target (verified route)
#   CC=qcc CCFLAGS=-Vgcc_ntoaarch64le sh build/build_framework.sh   # SDP host (not verified)
set -e
CC=${CC:-cc}
AR=${AR:-ar}
OUT=out/fw
mkdir -p "$OUT"
CFLAGS="${CCFLAGS:-} -std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror"
CORE="core/irqf_bucket.c core/irqf_fsm.c core/irqf_gov.c core/irqf_registry.c core/irqf_config.c core/irqf_ring.c core/irqf_stats.c \
telemetry/irqf_record.c telemetry/irqf_tele.c ledger/irqf_ledger.c ledger/irqf_ledger_proto.c supervisor/irqf_sup_fsm.c"
POSIX="telemetry/irqf_mirror.c ledger/irqf_ledger_store.c"
QNXL="fw/qnx/irqf_qnx_compat.c fw/qnx/irqf_qnx_line.c fw/qnx/irqf_host.c fw/qnx/irqf_svc_server.c fw/qnx/irqf_state_index.c"
MOCK="adapters/mock/irqf_mock_dev.c"
CLIENT="fw/client/irqf_client.c"
echo "# $(uname -a)"
echo "# $($CC --version | head -1)"
echo "# CFLAGS=$CFLAGS"
set -x
# libraries: portable core, QNX integration layer, client API
rm -f $OUT/*.o $OUT/*.a
for f in $CORE; do $CC $CFLAGS -c -o $OUT/core_$(basename $f .c).o $f; done
$AR rcs $OUT/libirqf_core.a $OUT/core_*.o
for f in $POSIX $QNXL $MOCK; do $CC $CFLAGS -c -o $OUT/qnx_$(basename $f .c).o $f; done
$AR rcs $OUT/libirqf_qnx.a $OUT/qnx_*.o
$CC $CFLAGS -c -o $OUT/client_irqf_client.o $CLIENT
$AR rcs $OUT/libirqf_client.a $OUT/client_irqf_client.o
# shared client library for independently built drivers (API 2 -> soname .2)
$CC $CFLAGS -fPIC -c -o $OUT/pic_irqf_client.o $CLIENT
$CC -shared -Wl,-soname,libirqf_client.so.2 -o $OUT/libirqf_client.so.2 $OUT/pic_irqf_client.o
ln -sf libirqf_client.so.2 $OUT/libirqf_client.so
L="$OUT/libirqf_qnx.a $OUT/libirqf_core.a"
# integration service, tools, generic host
$CC $CFLAGS -o $OUT/irqf-svcd     fw/tools/irqf_svcd.c $L
$CC $CFLAGS -o $OUT/irqf-svcctl   fw/tools/irqf_svcctl.c $OUT/libirqf_client.a $L
$CC $CFLAGS -o $OUT/irqf-mockdrv  fw/tools/irqf_mockdrv.c fw/qnx/irqf_mock_driver.c $OUT/libirqf_client.a $L
$CC $CFLAGS -o $OUT/irqf-caps     fw/tools/irqf_caps.c $L
$CC $CFLAGS -o $OUT/irqf-host-mock fw/qnx/irqf_host_mock.c $L
# independent sample driver: ONLY the public headers (include/) and libirqf_client
SD=examples/qnx/irqf_sample_driver
$CC $CFLAGS -Iinclude -o $OUT/irqf-sample-driver $SD/irqf_sample_driver.c $SD/sample_backend_synth.c $OUT/libirqf_client.a
# generic supervision and diagnostics (unchanged sources, no device code)
$CC $CFLAGS -o $OUT/irqf-guard      guard/irqf_guard.c core/irqf_fsm.c core/irqf_bucket.c telemetry/irqf_record.c telemetry/irqf_mirror.c
$CC $CFLAGS -o $OUT/irqf-supervisor supervisor/irqf_supervisor.c supervisor/irqf_sup_fsm.c
$CC $CFLAGS -o $OUT/irqf-ledgerd    qnx/irqf_ledgerd.c ledger/irqf_ledger.c ledger/irqf_ledger_proto.c ledger/irqf_ledger_store.c
$CC $CFLAGS -o $OUT/irqf-tele       tools/irqf_tele_dump.c core/irqf_fsm.c core/irqf_bucket.c telemetry/irqf_tele.c telemetry/irqf_record.c telemetry/irqf_mirror.c
$CC $CFLAGS -o $OUT/irqf-sigdfl     tools/irqf_sigdfl.c
$CC $CFLAGS -o $OUT/irqf-timing     tools/irqf_timing.c
$CC $CFLAGS -o $OUT/irqf-kev-latency tools/irqf_kev_latency.c
# tests
$CC $CFLAGS -o $OUT/irqf-test-fw  tests/test_framework.c $L
$CC $CFLAGS -o $OUT/irqf-test-qnx tests/qnx/test_qnx_fw.c fw/qnx/irqf_mock_driver.c $OUT/libirqf_client.a $L
# real driver integration: public client API + separate irqf-svcd / irqf-sample-driver processes
$CC $CFLAGS -Iinclude -o $OUT/irqf-test-rdi tests/qnx/test_real_driver_integration.c $OUT/libirqf_client.a
# measurement (public client API only)
$CC $CFLAGS -Iinclude -o $OUT/irqf-bench tests/qnx/bench_integration.c $OUT/libirqf_client.a
set +x
echo "== platform-independence check of the generic build"
P=0
for b in $OUT/irqf-* $OUT/*.a $OUT/*.so.2; do
  if nm "$b" 2>/dev/null | grep -q -E 'pl011_|mmap_device_memory'; then echo "  HARDWARE SYMBOL in $b"; P=1; fi
done
[ $P -eq 0 ] && echo "  no PL011 / device-memory symbol in any generic binary or library: ok" || { echo GENERIC_BUILD_NOT_INDEPENDENT; exit 1; }
ls -l $OUT | grep -v '\.o$'
