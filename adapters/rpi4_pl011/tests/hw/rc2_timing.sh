#!/bin/sh
# rc2_timing.sh - RC2 Phase 6 on the Pi: timing distributions (n, min, mean,
# p50, p95, p99, max) of devc-irqf under five conditions. All values are
# USER-SPACE observations with CLOCK_MONOTONIC in the handler thread; "pulse
# receipt" is when MsgReceivePulse returned, NOT the kernel interrupt entry
# (no kernel trace decoder exists on this image). ClockPeriod is read, never
# changed. Uses UART2 in internal loopback, own shm/records, own processes.
D=${IRQF_BIN:-/data/IRQ-Fence/bin}; V=/data/IRQ-Fence/var
B="-b fe201400 -i 153 -L"
hdr() { echo; echo "########## $*"; }
cl() { sudo -n rm -f /dev/shmem/irqf.tm* $V/irqf_tm*.rec; }
hogs_on() { : > /tmp/hogs; for c in 1 2 3 4; do sh -c 'while :; do :; done' & echo $! >> /tmp/hogs; done; }
hogs_off() { kill $(cat /tmp/hogs); }
F='stat |final|SCHED|precise|self-test|trace: LATCHED'
# H2 (RC2 harness fix): run the driver with its full output kept in a file;
# print the exit code and, if it is not 0, the COMPLETE output, so a refused
# option or a failure can never be hidden by the summary filter.
# run <extra-filter> <driver> <args...>
run() { x=$1; shift; sudo -n "$@" > /tmp/tm_run.txt 2>&1; r=$?
  grep -E "$F${x:+|$x}" /tmp/tm_run.txt; echo "  [exit $r]"
  [ $r -ne 0 ] && { echo "  -- full output (exit $r):"; sed 's/^/  | /' /tmp/tm_run.txt; }; }
echo "# $(uname -a)"; date -u; sha256sum $D/devc-irqf $D/devc-irqf-test; pidin info | head -1
echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)"; cl

hdr "C0 timer reference (irqf-timing, 2000 x 250 us; ClockPeriod read only)"
sudo -n $D/irqf-timing 2000 250

hdr "C1 IDLE: no traffic, 10 s (sentinel passes only)"
run "" $D/devc-irqf $B -d 10 -n /irqf.tm1 -m $V/irqf_tm1.rec; cl

hdr "C2 TRAFFIC: 32 B / 50 ms, 10 s"
run "" $D/devc-irqf $B -g 32 -d 10 -n /irqf.tm2 -m $V/irqf_tm2.rec; cl

hdr "C2b option check: -g is limited to one RX FIFO (32 B) per tick, so -g 256 must be REFUSED"
run "expected an integer" $D/devc-irqf $B -g 256 -d 10 -n /irqf.tm2 -m $V/irqf_tm2.rec; cl

hdr "C2c MAXIMUM TRAFFIC: 100 KiB continuously through the pty bridge at the 115200 line rate (-P)"
awk 'BEGIN{for(i=0;i<102400;i++){printf "%c",(i%64==63)?10:33+(i*7)%94}}' > /tmp/tm_100k.bin
sudo -n sh -c "echo \$\$ > /tmp/tm.pid; exec $D/devc-irqf $B -d 60 -P /tmp/tm_pty -n /irqf.tm2 -m $V/irqf_tm2.rec" > /tmp/tm_run.txt 2>&1 & X=$!
sleep 2; T=$(cat /tmp/tm_pty)
sudo -n sh -c "head -c 102400 $T > /tmp/tm_rd.bin" & R=$!; sudo -n sh -c "cat /tmp/tm_100k.bin > $T"
k=0; while kill -0 $R 2>/dev/null && [ $k -lt 30 ]; do sleep 1; k=$((k+1)); done
kill -0 $R 2>/dev/null && { sudo -n kill $R; echo "  TIMEOUT"; }
cmp -s /tmp/tm_100k.bin /tmp/tm_rd.bin && echo "  100 KiB IDENTICAL" || echo "  MISMATCH (got $(wc -c < /tmp/tm_rd.bin))"
sudo -n kill -TERM $(cat /tmp/tm.pid); wait $X; echo "  [driver exit $?]"
grep -E "$F|pty bridge: in" /tmp/tm_run.txt; sudo -n rm -f /tmp/tm_pty /tmp/tm_rd.bin; cl

hdr "C3 STORM: synthetic stuck source (-x), 10 trials x 2 s (one containment episode each)"
for k in 1 2 3 4 5 6 7 8 9 10; do cl
  sudo -n $D/devc-irqf-test $B -x -d 2 -n /irqf.tm3 -m $V/irqf_tm3.rec > /tmp/tm_run.txt 2>&1; r=$?
  grep -E 'trace: LATCHED' /tmp/tm_run.txt | sed "s/^/[storm $k] /"; [ $r -ne 0 ] && { echo "[storm $k] exit $r"; sed 's/^/  | /' /tmp/tm_run.txt; }
done
cl; echo "-- one storm run, full distributions:"
run "" $D/devc-irqf-test $B -x -d 3 -n /irqf.tm3 -m $V/irqf_tm3.rec; cl

hdr "C4 4-CORE LOAD (4 busy-loop hogs at default priority): traffic 32 B / 50 ms, 10 s"
hogs_on
run "" $D/devc-irqf $B -g 32 -d 10 -n /irqf.tm4 -m $V/irqf_tm4.rec; cl
echo "-- storm under load, 5 trials:"
for k in 1 2 3 4 5; do cl
  sudo -n $D/devc-irqf-test $B -x -d 2 -n /irqf.tm4 -m $V/irqf_tm4.rec > /tmp/tm_run.txt 2>&1; r=$?
  grep -E 'trace: LATCHED' /tmp/tm_run.txt | sed "s/^/[load storm $k] /"; [ $r -ne 0 ] && { echo "[load storm $k] exit $r"; sed 's/^/  | /' /tmp/tm_run.txt; }
done
hogs_off; cl

hdr "C5 LEAST PRIVILEGE: driver drops to uid 1000 after attach; traffic 32 B / 50 ms, 10 s"
run "now uid" $D/devc-irqf $B -g 32 -d 10 -u 1000:1000 -n /irqf.tm5 -m $V/irqf_tm5.rec; cl
echo "-- storm as uid 1000:"
run "now uid" $D/devc-irqf-test $B -x -d 3 -u 1000:1000 -n /irqf.tm5 -m $V/irqf_tm5.rec; cl

hdr "END"; echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)  stray: $(sudo -n pidin -f an | grep -c devc-irqf)"; pidin info | head -1
