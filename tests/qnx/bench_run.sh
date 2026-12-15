#!/bin/sh
# bench_run.sh - performance methodology run of the integration path (no hardware).
#   sudo sh tests/qnx/bench_run.sh [bin_dir]     (default out/fw)
# Starts its own irqf-svcd (private name and state directory), runs irqf-bench
# in several configurations, records the service's memory before/after
# (pidin) and its own per-message handling-time statistics (stop line).
# Conditions are printed with the results; nothing else on the system is touched.
B=${1:-out/fw}
ID=$$
SVC=irqf/bench$ID
SD=/tmp/irqf-bench-$ID
LOG=/tmp/irqf-bench-$ID.svcd.log
[ "$(id -u)" = 0 ] || { echo "bench_run: needs root"; exit 2; }
echo "# $(uname -a)"
echo "# date $(date -u)"
echo "# CPUs: $(pidin info | grep -c '^Processor')  load before: $(pidin info | grep -i 'processes' | head -1)"
"$B/irqf-svcd" -s "$SD" -n "$SVC" >"$LOG" 2>&1 &
SP=$!
n=0; while [ $n -lt 100 ] && ! "$B/irqf-svcctl" -n "$SVC" info >/dev/null 2>&1; do sleep 0.05; n=$((n + 1)); done
echo "# irqf-svcd pid $SP, state $SD ($(df "$SD" | tail -1 | awk '{print $1}'))"
echo "## memory at start"; pidin -p $SP mem | head -3
RC=0
for t in 1 4 16 32; do
    echo; echo "## paced: $t thread(s) x 1000 Hz, 5 s"
    "$B/irqf-bench" -s "$SVC" -t $t -r 1000 -d 5 || RC=1
done
for t in 1 4 16 32; do
    echo; echo "## unpaced (saturation): $t thread(s), 3 s"
    "$B/irqf-bench" -s "$SVC" -t $t -d 3 || RC=1
done
echo; echo "## quarantine / notification / recovery: 200 cycles"
"$B/irqf-bench" -s "$SVC" -q 200 || RC=1
echo; echo "## memory at end"; pidin -p $SP mem | head -3
kill -TERM $SP; wait $SP
echo; echo "## irqf-svcd stop line (per-message handling time, receive -> reply, incl. record writes)"
grep -E "stopped:|stats:" "$LOG"
rm -rf "$SD" "$LOG"
exit $RC
