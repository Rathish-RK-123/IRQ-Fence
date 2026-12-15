#!/bin/sh
# irqf-boot.sh - boot-time entry point for irqf-svcd. Called ONCE by the
# target's own start-up mechanism (a line in the BSP's post-start-up script or
# the image build file, see GENERIC_DEPLOYMENT_GUIDE.md); this package does
# not edit any system start-up file itself. Run as root.
#   IRQF_PREFIX      install prefix (default /opt/irqf)
#   IRQF_BOOT_WAIT   seconds to wait for the state directory's file system (default 30)
# Order: after the file system holding state_dir is mounted, BEFORE the
# drivers that register with IRQ-Fence (a driver with the default 'safe'
# policy refuses to start without the service; an 'ungoverned' one starts and
# registers when the service appears).
# Exit status: 0 service up, 1 failed to start, 2 prerequisites missing.
PREFIX=${IRQF_PREFIX:-/opt/irqf}
WAIT=${IRQF_BOOT_WAIT:-30}
CONF=${IRQF_CONF:-$PREFIX/etc/irqf-svcd.conf}
START=$PREFIX/current/sbin/irqf-start.sh
[ -f "$START" ] || START=$PREFIX/sbin/irqf-start.sh
[ -f "$START" ] || { echo "irqf-boot: no irqf-start.sh under $PREFIX" >&2; exit 2; }
[ -r "$CONF" ] || { echo "irqf-boot: configuration $CONF not readable" >&2; exit 2; }
SD=$(sed -n 's/^[[:space:]]*state_dir[[:space:]]*=[[:space:]]*\([^[:space:]#]*\).*/\1/p' "$CONF" | head -1)
# Starting before the state file system is mounted would make the service see
# an empty state directory (strict_state then latches everything; without it,
# recorded latches would be lost). Wait for the parent directory instead.
P=$(dirname "${SD:-/nonexistent/x}")
i=0
while [ ! -d "$P" ] && [ $i -lt $((WAIT * 10)) ]; do
    sleep 0.1
    i=$((i + 1))
done
[ -d "$P" ] || { echo "irqf-boot: $P not available after ${WAIT}s: irqf-svcd NOT started" >&2; exit 2; }
exec sh "$START"
