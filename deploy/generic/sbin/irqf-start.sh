#!/bin/sh
# irqf-start.sh - start the IRQ-Fence integration service (irqf-svcd) of an
# installed package. Run as root (name_attach needs the PATHSPACE ability).
#   IRQF_PREFIX  install prefix                 (default /opt/irqf)
#   IRQF_CONF    configuration file             (default $IRQF_PREFIX/etc/irqf-svcd.conf)
#   IRQF_RUN     pid file and log directory     (default $IRQF_PREFIX/var/run)
#   IRQF_SVCD_OPTS extra options, e.g. "-v" or "-N"
# Starts nothing else and attaches no interrupt: drivers keep their own
# interrupts and connect to the service themselves.
PREFIX=${IRQF_PREFIX:-/opt/irqf}
CONF=${IRQF_CONF:-$PREFIX/etc/irqf-svcd.conf}
RUN=${IRQF_RUN:-$PREFIX/var/run}
PIDF=$RUN/irqf-svcd.pid
LOG=$RUN/irqf-svcd.log
# the binaries of THIS release (sbin/../bin): a flat install (PREFIX/bin) or a
# release directory managed by irqf-release.sh (PREFIX/releases/<v>/bin)
# resolved physically, so the running binary names its release (not the "current" link)
HERE=$(cd "$(dirname "$0")/.." && pwd -P)
SVCD=$HERE/bin/irqf-svcd

[ -x "$SVCD" ] || { echo "irqf-start: $SVCD not found" >&2; exit 2; }
[ -r "$CONF" ] || { echo "irqf-start: configuration $CONF not readable" >&2; exit 2; }
mkdir -p "$RUN" || exit 2
if [ -s "$PIDF" ] && kill -0 "$(cat "$PIDF")" 2>/dev/null; then
    echo "irqf-start: irqf-svcd already running (pid $(cat "$PIDF"))" >&2
    exit 1
fi
NAME=$(sed -n 's/^[[:space:]]*service_name[[:space:]]*=[[:space:]]*\([^[:space:]#]*\).*/\1/p' "$CONF" | head -1)
NAME=${NAME:-irqf/svc}
SD=$(sed -n 's/^[[:space:]]*state_dir[[:space:]]*=[[:space:]]*\([^[:space:]#]*\).*/\1/p' "$CONF" | head -1)
# irqf-svcd creates the state directory itself (mode 0700); only its parent is made here
[ -n "$SD" ] && { mkdir -p "$(dirname "$SD")" || exit 2; }

"$SVCD" -f "$CONF" $IRQF_SVCD_OPTS >> "$LOG" 2>&1 &
PID=$!
echo "$PID" > "$PIDF"
i=0
while [ $i -lt 50 ]; do
    if [ -e "/dev/name/local/$NAME" ]; then
        echo "irqf-start: irqf-svcd pid $PID serving /dev/name/local/$NAME (log $LOG)"
        exit 0
    fi
    kill -0 "$PID" 2>/dev/null || break
    sleep 0.1
    i=$((i + 1))
done
echo "irqf-start: irqf-svcd did not come up; last log lines:" >&2
tail -5 "$LOG" >&2
kill -0 "$PID" 2>/dev/null && kill -TERM "$PID"
rm -f "$PIDF"
exit 1
