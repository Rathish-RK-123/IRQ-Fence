#!/bin/sh
# check_cross_compile.sh - COMPILE-ONLY portability check of the generic
# framework for other QNX 8.0 targets, with the target's own QNX clang and the
# headers installed on it (which carry aarch64, arm, x86 and x86_64 variants).
#   sh tests/check_cross_compile.sh            (from the source root, on the QNX target)
# For each target triple: every generic source is compiled (-c, -Werror) and
# tests/abi/abi_check.c asserts that public API and wire-protocol structures
# have the reference (native AArch64) layout. NOTHING is linked or run for a
# foreign target: there are no foreign-architecture libraries here, so this
# says "compiles", never "links", "runs" or "works".
# Writes only under out/cross and out/abi.
CC=${CC:-cc}
NATIVE_FLAGS="-std=c11 -D_QNX_SOURCE -O2 -Wall -Wextra -Werror"
TARGETS=${IRQF_CROSS_TARGETS:-"x86_64-pc-qnx8.0.0 i386-pc-qnx8.0.0 armv7-unknown-qnx8.0.0eabi"}
SRC="core/irqf_bucket.c core/irqf_fsm.c core/irqf_gov.c core/irqf_registry.c core/irqf_config.c core/irqf_ring.c core/irqf_stats.c \
telemetry/irqf_record.c telemetry/irqf_tele.c ledger/irqf_ledger.c ledger/irqf_ledger_proto.c supervisor/irqf_sup_fsm.c \
telemetry/irqf_mirror.c ledger/irqf_ledger_store.c fw/qnx/irqf_qnx_compat.c fw/qnx/irqf_qnx_line.c fw/qnx/irqf_host.c \
fw/qnx/irqf_svc_server.c fw/qnx/irqf_state_index.c adapters/mock/irqf_mock_dev.c fw/client/irqf_client.c \
fw/tools/irqf_svcd.c fw/tools/irqf_svcctl.c examples/qnx/irqf_sample_driver/irqf_sample_driver.c \
examples/qnx/irqf_sample_driver/sample_backend_synth.c"
mkdir -p out/abi out/cross
echo "# $(uname -a)"
echo "# $($CC --version | head -1)"
echo "== reference layout (native $(uname -m))"
$CC $NATIVE_FLAGS -o out/abi/abi_dump tests/abi/abi_dump.c || { echo "CROSS_CHECK_FAILED: abi_dump"; exit 1; }
out/abi/abi_dump > out/abi/abi_expected.h || exit 1
echo "  $(grep -c _Static_assert out/abi/abi_expected.h) layout assertions recorded"
$CC $NATIVE_FLAGS -Iout/abi -c -o out/abi/abi_check_native.o tests/abi/abi_check.c && echo "  native self-check: ok"
RC=0
printf '\n%-26s %-10s %-10s %s\n' target sources abi_layout notes
for T in $TARGETS; do
    D=out/cross/$T
    mkdir -p "$D"
    if ! echo 'int x;' | $CC --target=$T -x c -c -o /dev/null - 2>"$D/probe.txt"; then
        printf '%-26s %-10s %-10s %s\n' "$T" BLOCKED - "this compiler cannot target it: $(head -1 "$D/probe.txt")"
        continue
    fi
    ok=0; bad=0
    for f in $SRC; do
        if $CC --target=$T $NATIVE_FLAGS -Iinclude -c -o "$D/$(basename "$f" .c).o" "$f" 2>>"$D/errors.txt"; then
            ok=$((ok + 1))
        else
            bad=$((bad + 1)); echo "  [$T] FAILED: $f" >>"$D/failed.txt"
        fi
    done
    if $CC --target=$T $NATIVE_FLAGS -Iout/abi -c -o "$D/abi_check.o" tests/abi/abi_check.c 2>"$D/abi.txt"; then
        abi=SAME
    else
        abi=DIFFERENT
    fi
    note=""
    if [ $ok = 0 ] && grep -q -E "Endian not defined|Unable to declare integral pointer type" "$D/errors.txt"; then
        # the installed QNX 8.0 headers themselves refuse this target (QNX 8.0
        # supports 64-bit AArch64 and x86_64 only): not an IRQ-Fence failure
        printf '%-26s %-10s %-10s %s\n' "$T" UNSUPPORTED - "the QNX 8.0 headers do not support this target ($(grep -m1 -o "error: [A-Za-z ]*" "$D/errors.txt"))"
        continue
    fi
    [ $bad -gt 0 ] && note="$bad of $((ok + bad)) sources failed (see $D/errors.txt)"
    [ "$abi" = DIFFERENT ] && note="$note; layout differs: $(grep -o -E 'size/align of [a-z_]*|offset of [a-z_.]*' "$D/abi.txt" | sort -u | head -4 | tr '\n' ' ')"
    printf '%-26s %-10s %-10s %s\n' "$T" "$ok/$((ok + bad))" "$abi" "$note"
    [ $bad -gt 0 ] && RC=1
done
echo
echo "compile-only: nothing above was linked or executed for a foreign target."
exit $RC
