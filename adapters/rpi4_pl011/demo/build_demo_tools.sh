#!/bin/sh
# build_demo_tools.sh - build the terminal-demo helpers irqf-tele and irqf-sigdfl on the Pi.
# Run from ~/irqf. Output goes to /data/IRQ-Fence/demo/bin ONLY: the RC2
# build-29 binaries in /data/IRQ-Fence/bin are never touched. Strict flags,
# full compiler output, a failed build installs nothing (both are built first,
# then both are installed).
set -u
OUT=/data/IRQ-Fence/demo/bin
CFLAGS="-std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra -Werror"
echo "# demo tools build $(date -u +%Y%m%dT%H%M%SZ) $(uname -a)"
echo "# source sha256:"
sha256sum tools/irqf_tele_dump.c tools/irqf_sigdfl.c core/irqf_fsm.c core/irqf_bucket.c telemetry/irqf_tele.c telemetry/irqf_record.c telemetry/irqf_mirror.c
mkdir -p "$OUT" || { echo BUILD_FAILED; exit 1; }
set -x
cc $CFLAGS -o /tmp/irqf-tele.new tools/irqf_tele_dump.c core/irqf_fsm.c core/irqf_bucket.c \
   telemetry/irqf_tele.c telemetry/irqf_record.c telemetry/irqf_mirror.c
rc1=$?
cc $CFLAGS -o /tmp/irqf-sigdfl.new tools/irqf_sigdfl.c
rc2=$?
set +x
if [ $rc1 -ne 0 ] || [ $rc2 -ne 0 ]; then
    echo "BUILD_FAILED irqf-tele rc=$rc1 irqf-sigdfl rc=$rc2 (nothing installed)"
    rm -f /tmp/irqf-tele.new /tmp/irqf-sigdfl.new; exit 1
fi
mv /tmp/irqf-tele.new "$OUT/irqf-tele" && chmod 755 "$OUT/irqf-tele" || { echo INSTALL_FAILED; exit 1; }
mv /tmp/irqf-sigdfl.new "$OUT/irqf-sigdfl" && chmod 755 "$OUT/irqf-sigdfl" || { echo INSTALL_FAILED; exit 1; }
sha256sum "$OUT/irqf-tele" "$OUT/irqf-sigdfl"
echo BUILD_OK
