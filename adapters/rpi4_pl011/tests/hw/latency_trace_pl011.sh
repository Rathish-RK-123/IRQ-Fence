#!/bin/sh
# latency_trace_pl011.sh - interrupt-path latency on a REAL interrupt line,
# measured with the QNX kernel trace (tracelogger) and trace markers inserted
# by the sample driver (-t). Run as qnxuser (passwordless sudo -n) from the
# source root after
#   sh build/build_framework.sh && sh adapters/rpi4_pl011/build/build_rpi4.sh
# Uses ONLY: PL011 UART2 (0xfe201400, vector 153) in internal loopback, its
# own service name, state directory and driver path, processes it starts
# itself. Never the console (0x7d). tracelogger is the standard QNX tool; it
# changes no interrupt routing. Measured (see tools/irqf_kev_latency.c):
#   kernel delivery of vector 153's event -> driver thread has the pulse
#   pulse -> irqf-svcd decision (event IPC round trip)
#   decision -> directives carried out (service pass, service_done, unmask)
# NOT measured: device interrupt assertion -> kernel entry (no trace event
# for it on this kernel; needs an external instrument).
F=${IRQF_FW_OUT:-out/fw}
O=${IRQF_RPI4_OUT:-out/rpi4}
SVC=irqf/lat$$
ST=/tmp/irqf-lat-$$
N=lat$$
P=/dev/irqf-sample/$N
B="base=fe201400,vector=153,loopback=1"
TXN=${TXN:-300}
key() { sudo -n cat $P 2>/dev/null | grep "^$1=" | head -1 | cut -d= -f2; }
cmd() { sudo -n sh -c "printf '%s' '$1' > $P"; }
echo "# $(uname -a)"; date -u
C0=$(sudo -n pidin irqs | grep -c 0x7d)
echo "0x99 owners at start: $(sudo -n pidin irqs | grep -c 0x99); console 0x7d entries: $C0"
[ "$(sudo -n pidin irqs | grep -c 0x99)" = 0 ] || { echo "vector 153 is in use: not running"; exit 2; }
mkdir -p $ST
sudo -n sh -c "echo \$\$ > $ST/svcd.pid; exec $F/irqf-svcd -s $ST -n $SVC" > $ST.svcd.log 2>&1 &
sleep 1; SVCD=$(sudo -n cat $ST/svcd.pid)
sudo -n sh -c "echo \$\$ > $ST/drv.pid; exec $O/irqf-sample-driver-pl011 -n $N -s $SVC -B $B -t" >> $ST/drv.log 2>&1 &
i=0; while [ $i -lt 60 ] && [ ! -e $P ]; do sleep 0.05; i=$((i + 1)); done
DRV=$(sudo -n cat $ST/drv.pid)
echo "driver pid $DRV: registered=$(key registered) svc_state=$(key svc_state) source=$(key source)"
echo "owner of 0x99: $(sudo -n pidin irqs | grep 0x99)"
E0=$(key events)
# only the interrupt and user classes (kernel calls, process, thread, communication and system
# classes filtered out) and larger buffers, so that no event of the run is dropped
sudo -n tracelogger -w -F 1 -F 3 -F 4 -F 6 -F 7 -k 64 -b 1024 -s 18 -f $ST/lat.kev > $ST/tl.txt 2>&1 &
TL=$!
sleep 1
k=0; while [ $k -lt $TXN ]; do cmd "tx 16"; sleep 0.01; k=$((k + 1)); done   # ~40 ms per command (sudo)
E1=$(key events)
wait $TL
echo "tracelogger: $(tr '\n' ' ' < $ST/tl.txt | cut -c1-200)"
echo "trace file: $(ls -l $ST/lat.kev | awk '{print $5}') bytes; driver events during the run: $((E1 - E0)); rx_bytes=$(key rx_bytes)"
echo "service: $(sudo -n $F/irqf-svcctl -n $SVC tele $N | cut -c1-200)"
echo
sudo -n $F/irqf-kev-latency -v 153 $ST/lat.kev; RC=$?
sudo -n kill -TERM $DRV; sleep 0.5; sudo -n kill -TERM $SVCD; sleep 0.5
echo
echo "svcd: $(grep -E 'stats:' $ST.svcd.log)"
sudo -n rm -rf $ST $ST.svcd.log
echo "0x99 owners at end: $(sudo -n pidin irqs | grep -c 0x99); console 0x7d entries: $(sudo -n pidin irqs | grep -c 0x7d) (start $C0)"
echo "stray: $(sudo -n pidin ar | grep -E "irqf-sample-driver|irqf-svcd" | grep -c -- "$N\|$SVC")"
exit $RC
