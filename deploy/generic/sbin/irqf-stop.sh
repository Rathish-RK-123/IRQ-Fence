#!/bin/sh
# irqf-stop.sh - stop the irqf-svcd started by irqf-start.sh (by its recorded
# pid only; no other process is signalled). Run as root.
# Registered drivers notice the loss of the service and apply their own
# fail-safe policy (the sample driver masks its line and switches its source
# off, then reconnects when the service is back). Fault records persist.
PREFIX=${IRQF_PREFIX:-/opt/irqf}
RUN=${IRQF_RUN:-$PREFIX/var/run}
PIDF=$RUN/irqf-svcd.pid
[ -s "$PIDF" ] || { echo "irqf-stop: no pid file $PIDF" >&2; exit 1; }
PID=$(cat "$PIDF")
if ! kill -0 "$PID" 2>/dev/null; then
    echo "irqf-stop: pid $PID is not running; removing the stale pid file"
    rm -f "$PIDF"
    exit 0
fi
# QNX: /proc/<pid>/exefile names the executable - never signal a reused pid
EXE=$(tr -d '\000' < "/proc/$PID/exefile" 2>/dev/null)
case "$EXE" in
    *irqf-svcd) ;;
    *) echo "irqf-stop: pid $PID is '$EXE', not irqf-svcd; not signalled" >&2; exit 1 ;;
esac
kill -TERM "$PID"
i=0
while [ $i -lt 50 ] && kill -0 "$PID" 2>/dev/null; do
    sleep 0.1
    i=$((i + 1))
done
if kill -0 "$PID" 2>/dev/null; then
    echo "irqf-stop: irqf-svcd pid $PID did not stop within 5 s" >&2
    exit 1
fi
rm -f "$PIDF"
echo "irqf-stop: irqf-svcd pid $PID stopped"
