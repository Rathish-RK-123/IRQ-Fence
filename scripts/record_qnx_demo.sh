#!/bin/sh
# record_qnx_demo.sh - single launcher for the recorded IRQ-Fence hardware
# demonstration on the Raspberry Pi 4 (QNX 8.0.0, AArch64).
#   sh scripts/record_qnx_demo.sh              (from anywhere inside the repository)
# Runs adapters/rpi4_pl011/tests/hw/sample_driver_pl011_hw.sh with its complete
# output, keeps a log in out/demo/, preserves its exit code and prints PASS
# only if it exited 0 with no failed check.
# Refuses to run if: not QNX 8.0.0 / aarch64le, no passwordless sudo -n,
# build outputs missing, or vector 153 (0x99) already has an owner.
# Uses only PL011 UART2 (0xfe201400, vector 153) in INTERNAL LOOPBACK; never the
# console UART0 / vector 0x7d; stops only the processes the test starts.
ROOT=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$ROOT" || exit 2
TEST=adapters/rpi4_pl011/tests/hw/sample_driver_pl011_hw.sh
fail() { echo; echo "DEMO NOT RUN: $*"; exit 2; }

echo "======================================================================"
echo " IRQ-Fence hardware demonstration (Raspberry Pi 4, PL011 UART2, vector 153)"
echo "======================================================================"
[ -f "$TEST" ] && [ -f core/irqf_fsm.c ] || fail "$ROOT is not the IRQ-Fence repository root"
echo "repository : $ROOT"
echo "system     : $(uname -a)"
echo "compiler   : $(cc --version 2>/dev/null | head -1)"
[ "$(uname -s)" = QNX ] && [ "$(uname -r)" = 8.0.0 ] || fail "expected QNX 8.0.0 (found $(uname -s) $(uname -r))"
[ "$(uname -p)" = aarch64le ] || fail "expected aarch64le (found $(uname -p))"
uname -a | grep -q RaspberryPi4 || fail "expected a Raspberry Pi 4 target"
sudo -n true 2>/dev/null || fail "passwordless 'sudo -n' is required (the driver attaches an interrupt)"

for b in out/fw/irqf-svcd out/fw/irqf-svcctl out/rpi4/irqf-sample-driver-pl011 \
         out/rpi4/irqf-sample-driver-pl011-test out/rpi4/irqf-host-pl011; do
    [ -x "$b" ] || fail "build output $b missing: run 'sh scripts/build_qnx_prototype.sh' first"
done
echo "binaries   : out/fw/ and out/rpi4/ present"

OWN=$(sudo -n pidin irqs | grep -c ' 0x99 ')
CON=$(sudo -n pidin irqs | grep -c ' 0x7d ')
echo "vector 153 : $OWN owner(s) before the test (must be 0)"
echo "console 0x7d entries: $CON (never touched)"
[ "$OWN" -eq 0 ] || fail "vector 153 (0x99) is already owned by another process: IRQ-Fence never takes over an owned interrupt"

echo
echo "Legend: [RHI] real hardware interrupt (PL011 UART2 receive, internal loopback)"
echo "        [SFI on RHI] SYNTHETIC fault injection (a stuck TX cause) on the real line - not a physical failure"
echo "======================================================================"
mkdir -p out/demo
LOG=out/demo/demo_$(date -u +%Y%m%dT%H%M%SZ).log
RCF=out/demo/.rc.$$
{ sh "$TEST"; echo $? > "$RCF"; } 2>&1 | tee "$LOG"
RC=$(cat "$RCF" 2>/dev/null); rm -f "$RCF"
[ -n "$RC" ] || RC=99

SUM=$(grep 'hardware sample-driver integration:' "$LOG" | tail -1)
NFAIL=$(grep -c '^FAIL' "$LOG")
OWN2=$(sudo -n pidin irqs | grep -c ' 0x99 ')
CON2=$(sudo -n pidin irqs | grep -c ' 0x7d ')
echo
echo "======================================================================"
echo " SUMMARY"
echo "   test exit code     : $RC"
echo "   result line        : ${SUM:-<missing>}"
echo "   FAIL lines         : $NFAIL"
echo "   vector 153 owners  : $OWN2 after the test (released)"
echo "   console 0x7d       : $CON2 entries (before $CON)"
echo "   full log           : $ROOT/$LOG"
if [ "$RC" -eq 0 ] && [ "$NFAIL" -eq 0 ] && [ -n "$SUM" ] && echo "$SUM" | grep -q ', 0 failed'; then
    echo " DEMO RESULT: PASS"
    echo "======================================================================"
    exit 0
fi
echo " DEMO RESULT: FAIL"
echo "======================================================================"
[ "$RC" -ne 0 ] && exit "$RC"
exit 1
