#!/bin/sh
# rebuild_deploy_native.sh - on the Pi: build release + IRQF_TEST variants with the
# target's QNX toolchain, run the software tests, and copy binaries to
# /data/IRQ-Fence/bin (the only deployment location). Run from ~/irqf.
# Any build or test failure prints BUILD_FAILED / TESTS_FAILED and exits non-zero,
# so a failure cannot be hidden by a pipe to tail (see TEST_RESULTS.md, S1_run8).
# The full compiler logs are always printed (nothing is filtered here).
# RC1: the binaries being replaced are first kept in /data/IRQ-Fence/bin_prev/<UTC time>/
# (never deleted), and the source manifest, build time and SHA-256 of what was
# deployed are printed for the evidence file.
STAMP=$(date -u +%Y%m%dT%H%M%SZ)
echo "# build start $STAMP"
echo "# source manifest (sha256):"
find . -type f ! -path './out/*' | sort | xargs sha256sum
sh adapters/rpi4_pl011/build/build_rpi4_legacy.sh test > /tmp/irqf_bt.txt 2>&1; RC=$?
cat /tmp/irqf_bt.txt
[ $RC -eq 0 ] || { echo "BUILD_FAILED test-variant rc=$RC"; exit 1; }
mkdir -p out/test && cp out/native/devc-irqf out/test/devc-irqf-test || { echo BUILD_FAILED; exit 1; }
sh adapters/rpi4_pl011/build/build_rpi4_legacy.sh > /tmp/irqf_br.txt 2>&1; RC=$?
cat /tmp/irqf_br.txt
[ $RC -eq 0 ] || { echo "BUILD_FAILED release rc=$RC"; exit 1; }
./out/native/irqf-test-core; RC=$?
[ $RC -eq 0 ] || { echo "TESTS_FAILED rc=$RC"; exit 1; }
mkdir -p /data/IRQ-Fence/bin_prev/$STAMP && cp -p /data/IRQ-Fence/bin/* /data/IRQ-Fence/bin_prev/$STAMP/ 2>/dev/null
cp out/native/devc-irqf out/native/irqf-guard out/native/irqf-supervisor out/native/irqf-ledgerd out/native/irqf-test-core out/native/irqf-timing out/native/pl011-peek out/native/pl011-clkprobe out/test/devc-irqf-test /data/IRQ-Fence/bin/ || { echo DEPLOY_FAILED; exit 1; }
echo "# deployed at $(date -u +%Y%m%dT%H%M%SZ); previous binaries kept in /data/IRQ-Fence/bin_prev/$STAMP"
sha256sum /data/IRQ-Fence/bin/*
cksum /data/IRQ-Fence/bin/*
echo DEPLOY_OK
