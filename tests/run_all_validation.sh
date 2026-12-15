#!/bin/sh
# run_all_validation.sh - master validation of IRQ-Fence on a QNX 8.0 target.
#   sh tests/run_all_validation.sh            (from the source root, as a user with passwordless sudo -n)
# Options (environment):
#   IRQF_HW=1          also run the hardware tests (Raspberry Pi 4 PL011 UART2 loopback,
#                      vector 153); they run only if the adapter build exists, sudo works
#                      and vector 153 is free. Never the console (0x7d).
#   IRQF_SOAK_MIN=N    also run the soak test for N minutes
#   IRQF_BENCH=1       also run the performance methodology run (informational)
#   IRQF_VAL_OUT=dir   output directory (default out/validation/<UTC timestamp>)
# Output: <dir>/report.tsv and <dir>/report.json (one entry per item:
#   id, required, status PASS|FAIL|BLOCKED|NOT_TESTED, seconds, summary), and
#   <dir>/logs/<id>.log with the full output of every item.
# Exit status: 1 if any REQUIRED item is FAIL (or a required item could not run), else 0.
# A BLOCKED or NOT_TESTED item is never counted as a pass.
TS=$(date -u +%Y%m%dT%H%M%SZ)
OUT=${IRQF_VAL_OUT:-out/validation/$TS}
mkdir -p "$OUT/logs" || exit 2
TSV=$OUT/report.tsv
printf 'id\trequired\tstatus\tseconds\tsummary\n' > "$TSV"
REQFAIL=0
now() { date +%s; }
add() {  # add ID REQUIRED STATUS SECONDS SUMMARY
    s=$(printf '%s' "$5" | tr '\t\n"\\' '    ' | cut -c1-300)
    printf '%s\t%s\t%s\t%s\t%s\n' "$1" "$2" "$3" "$4" "$s" >> "$TSV"
    printf '%-6s %-9s %-11s %5ss  %s\n' "$1" "$([ "$2" = yes ] && echo required || echo optional)" "$3" "$4" "$s"
    if [ "$2" = yes ] && [ "$3" != PASS ]; then REQFAIL=1; fi
}
# run ID REQUIRED "description" command...: PASS if exit 0 AND no "<n> failed" with n > 0
run() {
    id=$1; req=$2; desc=$3; shift 3
    log=$OUT/logs/$id.log
    t0=$(now)
    "$@" > "$log" 2>&1
    rc=$?
    dt=$(( $(now) - t0 ))
    nf=$(grep -E 'passed' "$log" | grep -o -E '[0-9]+ failed' | awk '{s += $1} END {print s + 0}')
    sm=$(grep -E '[0-9]+ passed|[0-9]+/[0-9]+ passed|PASS \(|PLATFORM_INDEPENDENT|no HIGH finding|ok$|kernel delivery -> directives|x86_64-pc-qnx' "$log" | tail -1 | sed 's/  */ /g')
    if [ $rc = 0 ] && [ "$nf" = 0 ]; then st=PASS; else st=FAIL; fi
    add "$id" "$req" "$st" "$dt" "$desc: ${sm:-exit $rc}$([ $st = FAIL ] && echo " (exit $rc, $nf failed)")"
}
SUDO="sudo -n"
echo "# IRQ-Fence master validation $TS -> $OUT"
echo "# $(uname -a)"

# ---------------------------------------------------------------- environment
t0=$(now)
OS=$(uname -r)
{ uname -a; cc --version | head -1; pidin info | head -2; } > "$OUT/logs/E1.log" 2>&1
if [ "$(uname -s)" = QNX ] && [ "$OS" = 8.0.0 ]; then
    add E1 yes PASS $(( $(now) - t0 )) "QNX $OS on $(uname -p), $(uname -m) ($(cc --version | head -1))"
else
    add E1 yes FAIL $(( $(now) - t0 )) "not the verified platform (QNX 8.0.0): $(uname -s) $OS"
fi
if $SUDO true 2>/dev/null; then add E2 yes PASS 0 "passwordless sudo -n available (root-only tests can run)"
else add E2 yes FAIL 0 "sudo -n not available: root-only suites cannot run"; fi
if command -v git >/dev/null 2>&1 && git rev-parse HEAD >/dev/null 2>&1; then
    run E3 yes "branch and tree" sh -c 'echo "branch $(git rev-parse --abbrev-ref HEAD) head $(git rev-parse HEAD)"; git status --porcelain | head -20; [ -z "$(git status --porcelain)" ] && echo "tree clean: ok"'
else
    add E3 no NOT_TESTED 0 "git is not installed on the target: branch, commit and clean tree are verified on the host (git) before syncing"
fi
if [ -f MANIFEST.sha256 ] && command -v sha256sum >/dev/null 2>&1; then
    t0=$(now)
    while read -r h f; do [ -f "$f" ] && printf '%s  %s\n' "$h" "$f"; done < MANIFEST.sha256 > "$OUT/manifest_present.txt"
    n=$(wc -l < "$OUT/manifest_present.txt" | tr -d ' '); tot=$(wc -l < MANIFEST.sha256 | tr -d ' ')
    if sha256sum -c "$OUT/manifest_present.txt" > "$OUT/logs/E4.log" 2>&1; then
        add E4 no PASS $(( $(now) - t0 )) "MANIFEST.sha256: $n of $tot listed files present here, all hashes match"
    else
        add E4 no FAIL $(( $(now) - t0 )) "MANIFEST.sha256: $(grep -c FAILED "$OUT/logs/E4.log") of $n present files differ (stale manifest or modified tree)"
    fi
else
    add E4 no NOT_TESTED 0 "MANIFEST.sha256 or sha256sum not available"
fi

# ---------------------------------------------------------------- builds
run B1 yes "portable core (strict ISO C11, include audit, tests)" sh build/build_portable.sh
run B2 yes "generic QNX framework build (-Werror)" sh build/build_framework.sh
run B3 yes "platform independence of the generic build" sh tests/check_platform_independence.sh
run B4 yes "generic deployment package" sh build/make_package.sh
if [ -f adapters/rpi4_pl011/build/build_rpi4.sh ]; then
    run B5 yes "Raspberry Pi 4 PL011 reference adapter build" sh adapters/rpi4_pl011/build/build_rpi4.sh
else
    add B5 no NOT_TESTED 0 "adapter sources absent"
fi
run B6 no "cross-architecture compile-only check + ABI layout (x86_64)" sh tests/check_cross_compile.sh

# ---------------------------------------------------------------- functional suites (simulated interrupts)
run T1 yes "portable framework tests" out/fw/irqf-test-fw
run T2 yes "QNX integration suite (mock drivers, in-process services)" $SUDO out/fw/irqf-test-qnx
run T3 yes "real-driver integration: separate svcd + sample-driver processes (T01-T26)" $SUDO out/fw/irqf-test-rdi -b "$PWD/out/fw"
run T4 yes "persistence and recovery (P01-P13)" $SUDO sh tests/qnx/test_persistence.sh out/fw
run T5 yes "install, boot entry point, upgrade, rollback, shutdown (L0-L10)" $SUDO sh tests/qnx/test_lifecycle.sh
run T6 yes "package install from the package alone" sh tests/qnx/package_install_test.sh
if command -v git >/dev/null 2>&1 && git rev-parse HEAD >/dev/null 2>&1; then
    run T7 yes "secret / privacy scan of the tracked tree" sh tools/security_scan.sh
else
    add T7 no NOT_TESTED 0 "secret / privacy scan needs git: run 'sh tools/security_scan.sh' on the host (required there before publishing)"
fi

# ---------------------------------------------------------------- measurement / endurance (optional)
if [ "${IRQF_BENCH:-0}" = 1 ]; then
    run P1 no "performance methodology run (latency percentiles, throughput, memory)" $SUDO sh tests/qnx/bench_run.sh out/fw
else
    add P1 no NOT_TESTED 0 "set IRQF_BENCH=1"
fi
if [ -n "$IRQF_SOAK_MIN" ]; then
    run S1 no "soak ${IRQF_SOAK_MIN} min (storms, driver crashes, service kills, leak checks)" $SUDO sh tests/qnx/soak.sh "$IRQF_SOAK_MIN" out/fw
else
    add S1 no NOT_TESTED 0 "set IRQF_SOAK_MIN=<minutes>"
fi

# ---------------------------------------------------------------- hardware (Raspberry Pi 4 reference adapter)
HWR=""
[ "${IRQF_HW:-0}" = 1 ] || HWR="not requested (set IRQF_HW=1)"
[ -z "$HWR" ] && [ ! -x out/rpi4/irqf-sample-driver-pl011 ] && HWR="adapter build out/rpi4 missing"
[ -z "$HWR" ] && ! uname -a | grep -q RaspberryPi4 && HWR="not a Raspberry Pi 4"
[ -z "$HWR" ] && [ "$($SUDO pidin irqs 2>/dev/null | grep -c 0x99)" != 0 ] && HWR="vector 153 (0x99) is owned by another process"
if [ -z "$HWR" ]; then
    run H1 no "generic host on the real PL011 interrupt" sh adapters/rpi4_pl011/tests/hw/host_pl011_hw.sh
    run H2 no "sample driver owning the real PL011 interrupt, governed by irqf-svcd" sh adapters/rpi4_pl011/tests/hw/sample_driver_pl011_hw.sh
    run H3 no "interrupt-path latency from the kernel trace (vector 153)" sh adapters/rpi4_pl011/tests/hw/latency_trace_pl011.sh
else
    for h in H1 H2 H3; do add $h no NOT_TESTED 0 "hardware: $HWR"; done
fi

# ---------------------------------------------------------------- items that cannot be validated here
add X1 no BLOCKED 0 "boot-time start in the real boot sequence: needs a reboot of the target and an edit of its start-up configuration (owner approval required)"
add X2 no BLOCKED 0 "power-loss durability of fault records: needs a controlled power-cut rig"
if command -v ham >/dev/null 2>&1 || [ -e /proc/ham ]; then
    add X3 no NOT_TESTED 0 "HAM present on this target but no HAM integration test exists"
else
    add X3 no BLOCKED 0 "HAM (High Availability Manager) is not installed on this target image"
fi
add X4 no BLOCKED 0 "third-party / production QNX driver integration: no such driver source available (milestone PENDING)"
add X5 no BLOCKED 0 "QNX 8.0.5 / 7.x runtime and SDP (qcc) builds: neither available"
add X6 no BLOCKED 0 "x86_64 link/run: no x86_64 QNX target or libraries (compile-only result in B6)"
add X7 no BLOCKED 0 "device interrupt assertion -> kernel entry latency: needs an external instrument"

# ---------------------------------------------------------------- report
{
    echo "{"
    echo "  \"suite\": \"IRQ-Fence master validation\","
    echo "  \"timestamp_utc\": \"$TS\","
    echo "  \"system\": \"$(uname -a | tr -d '"')\","
    echo "  \"items\": ["
    tail -n +2 "$TSV" | awk -F '\t' 'BEGIN{n=0} {gsub(/"/,"",$5); if (n++) printf(",\n"); printf("    {\"id\": \"%s\", \"required\": %s, \"status\": \"%s\", \"seconds\": %s, \"summary\": \"%s\"}", $1, ($2=="yes")?"true":"false", $3, $4, $5)} END{print ""}'
    echo "  ],"
    for s in PASS FAIL BLOCKED NOT_TESTED; do printf '  "%s": %s,\n' "$(echo $s | tr 'A-Z' 'a-z')" "$(tail -n +2 "$TSV" | cut -f3 | grep -c -x $s)"; done
    echo "  \"required_failed\": $([ $REQFAIL = 1 ] && echo true || echo false)"
    echo "}"
} > "$OUT/report.json"
echo
for s in PASS FAIL BLOCKED NOT_TESTED; do printf '%s=%s ' $s "$(tail -n +2 "$TSV" | cut -f3 | grep -c -x $s)"; done; echo
echo "report: $OUT/report.tsv $OUT/report.json"
if [ $REQFAIL = 1 ]; then echo "RESULT: REQUIRED ITEM NOT PASSED"; exit 1; fi
echo "RESULT: all required items passed (BLOCKED / NOT_TESTED items are listed above and are not passes)"
exit 0
