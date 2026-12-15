#!/bin/sh
# build_qnx_prototype.sh - build the IRQ-Fence prototype on the QNX 8.0 target
# (Raspberry Pi 4, native QNX clang), stopping at the first failure.
#   sh scripts/build_qnx_prototype.sh          (from anywhere inside the repository)
# Order: portable core -> generic QNX framework -> Pi 4 PL011 adapter (which
# includes the independent sample driver with the PL011 hardware backend).
# Logs: out/build_logs/<step>.log. Prints BUILD SUCCESSFUL only if every step
# exits 0 and every expected binary exists.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$ROOT"
[ -f build/build_framework.sh ] && [ -f adapters/rpi4_pl011/build/build_rpi4.sh ] || {
    echo "BUILD FAILED: $ROOT is not the IRQ-Fence repository root" >&2; exit 2; }
L=out/build_logs
mkdir -p "$L"
echo "# repository: $ROOT"
echo "# $(uname -a)"
echo "# $(cc --version | head -1)"
step() {  # step NAME command...
    n=$1; shift
    printf '%-10s ... ' "$n"
    if "$@" > "$L/$n.log" 2>&1; then
        echo "ok   ($L/$n.log)"
    else
        rc=$?
        echo "FAILED (exit $rc)"; echo "--- last lines of $L/$n.log:"; tail -20 "$L/$n.log"
        echo "BUILD FAILED at step '$n'"; exit 1
    fi
}
step portable  sh build/build_portable.sh
step framework sh build/build_framework.sh
step package   sh build/make_package.sh
step rpi4      sh adapters/rpi4_pl011/build/build_rpi4.sh
missing=0
for b in out/fw/irqf-svcd out/fw/irqf-svcctl out/fw/irqf-sample-driver out/fw/irqf-test-fw out/fw/irqf-test-qnx \
         out/fw/irqf-test-rdi out/rpi4/irqf-sample-driver-pl011 out/rpi4/irqf-sample-driver-pl011-test \
         out/rpi4/irqf-host-pl011; do
    [ -x "$b" ] || { echo "missing: $b"; missing=1; }
done
[ -d out/portable ] || { echo "missing: out/portable/"; missing=1; }
if [ $missing -ne 0 ]; then echo "BUILD FAILED: expected outputs missing"; exit 1; fi
echo "BUILD SUCCESSFUL: out/portable/ out/fw/ out/rpi4/ out/pkg/"
