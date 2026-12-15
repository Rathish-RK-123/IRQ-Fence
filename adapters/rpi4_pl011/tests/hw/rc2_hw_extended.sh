#!/bin/sh
# rc2_hw_extended.sh - RC2 Phase 7 on the Pi: extended hardware and fault tests
# on PL011 UART2 in INTERNAL LOOPBACK (no external wiring: that gate stays
# pending). Own shm/records/processes only; run as qnxuser from ~/irqf.
D=${IRQF_BIN:-/data/IRQ-Fence/bin}; V=/data/IRQ-Fence/var
B="-b fe201400 -i 153 -L"
hdr() { echo; echo "########## $*"; }
cl() { sudo -n rm -f /dev/shmem/irqf.x* $V/irqf_x*.rec /tmp/ptyname; }
mk() { # mk <file> <bytes>: printable pseudo-random-ish content of exactly n bytes
  awk -v n=$2 'BEGIN{s="";for(i=0;i<n;i++){c=sprintf("%c",33+((i*7+int(i/91))%94));printf "%s",(i%64==63)?"\n":c}}' > $1; }
pty_start() { sudo -n sh -c "echo \$\$ > /tmp/x.pid; exec $D/devc-irqf $B -d $1 -P /tmp/ptyname -n /irqf.x1 -m $V/irqf_x1.rec" > /tmp/x.txt 2>&1 & X=$!; sleep 2; T=$(cat /tmp/ptyname); }
pty_stop() { sudo -n kill -TERM $(cat /tmp/x.pid); wait $X; grep -E 'final|pty bridge: in|data path' /tmp/x.txt; }
rt() { N=$(wc -c < $1); sudo -n sh -c "head -c $N $T > /tmp/x_rd.bin" & R=$!; t0=$(date +%s); sudo -n sh -c "cat $1 > $T"
  k=0; while kill -0 $R 2>/dev/null && [ $k -lt ${2:-30} ]; do sleep 1; k=$((k+1)); done; t1=$(date +%s)
  if kill -0 $R 2>/dev/null; then sudo -n kill $R; echo "  [$N B] TIMEOUT, got $(wc -c < /tmp/x_rd.bin)"; else
  cmp -s $1 /tmp/x_rd.bin && echo "  [$N B] IDENTICAL in ~$((t1-t0)) s" || echo "  [$N B] MISMATCH (got $(wc -c < /tmp/x_rd.bin))"; fi; }

echo "# $(uname -a)"; date -u; sha256sum $D/devc-irqf $D/devc-irqf-test $D/irqf-guard $D/irqf-supervisor
echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)"; cl

hdr "X1 long loopback through the tty: 100 KiB at 115200 (~9 s on the wire)"
mk /tmp/x_100k.bin 102400; pty_start 120; rt /tmp/x_100k.bin 60

hdr "X2 variable sizes: 1 7 31 32 33 255 1024 4096 bytes"
for n in 1 7 31 32 33 255 1024 4096; do mk /tmp/x_v.bin $n; rt /tmp/x_v.bin 10; done

hdr "X3 bursts: 20 x 512 B written back to back, read as one 10240 B stream"
mk /tmp/x_b.bin 512; : > /tmp/x_burst.bin; for i in $(seq 1 20 2>/dev/null || echo 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20); do cat /tmp/x_b.bin >> /tmp/x_burst.bin; done
N=$(wc -c < /tmp/x_burst.bin); sudo -n sh -c "head -c $N $T > /tmp/x_rd.bin" & R=$!; sleep 1
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do sudo -n sh -c "cat /tmp/x_b.bin > $T"; done
k=0; while kill -0 $R 2>/dev/null && [ $k -lt 20 ]; do sleep 1; k=$((k+1)); done
cmp -s /tmp/x_burst.bin /tmp/x_rd.bin && echo "  BURSTS IDENTICAL $N bytes" || { sudo -n kill $R 2>/dev/null; echo "  BURSTS MISMATCH (got $(wc -c < /tmp/x_rd.bin))"; }
pty_stop; cl

hdr "X4 buffer pressure: 64 KiB written with NO reader -> losses must be COUNTED, never silent"
mk /tmp/x_64k.bin 65536; pty_start 60
sudo -n sh -c "cat /tmp/x_64k.bin > $T" & W=$!; sleep 12
echo "  writer finished: $(kill -0 $W 2>/dev/null && echo no || echo yes)"; sudo -n kill $W 2>/dev/null
sudo -n sh -c "stty +flush < $T"
pty_stop; cl
g() { sed -n "s/.*[ :]$1=\([0-9]*\).*/\1/p" /tmp/x.txt | tail -n 1; }
RX=$(g rx_bytes); DR=$(g rx_drops); OUT=$(g out); HELD=$(g held); PEND=$(g rx_pending); SUM=$((DR+OUT+HELD+PEND))
echo "  accounting: rx_bytes $RX = rx_drops $DR + delivered $OUT + held $HELD + ring $PEND = $SUM -> $([ "$RX" = "$SUM" ] && echo CLOSED || echo OPEN)"

hdr "X5 false positives: legitimate maximum traffic (32 B / 50 ms) for 60 s -> 0 quarantines"
sudo -n $D/devc-irqf $B -g 32 -d 60 -n /irqf.x5 -m $V/irqf_x5.rec 2>&1 | grep -E 'final|stat service|re-delivery\)'; cl
echo "-- and 100 KiB through the tty (X1) above: see its final line (quarantines=0 expected)"

hdr "X6 repeated quarantine and operator recovery: storm latches, SIGHUP RESET x3, each re-latches"
sudo -n sh -c "echo \$\$ > /tmp/x6.pid; exec $D/devc-irqf-test $B -x -d 12 -n /irqf.x6 -m $V/irqf_x6.rec" > /tmp/x6.txt 2>&1 & X=$!
for k in 1 2 3; do sleep 3; echo "  RESET $k"; sudo -n kill -HUP $(cat /tmp/x6.pid); done; wait $X
grep -cE 'trace: LATCHED' /tmp/x6.txt | sed 's/^/  latch episodes: /'; grep -E 'final|transition.*LATCHED' /tmp/x6.txt | tail -n 5; cl

hdr "X7 corrupt latch mirror + blank shm -> fail-safe LATCHED (reason 6); truncated mirror too"
sudo -n sh -c "printf 'IRQFjunkjunkjunkjunkjunkjunkjunk' > $V/irqf_x7.rec"
sudo -n $D/devc-irqf $B -d 1 -n /irqf.x7 -m $V/irqf_x7.rec 2>&1 | grep -E 'CORRUPT|state=|last_reason'; cl
sudo -n sh -c "printf 'IRQF' > $V/irqf_x7.rec"
sudo -n $D/devc-irqf $B -d 1 -n /irqf.x7 -m $V/irqf_x7.rec 2>&1 | grep -E 'CORRUPT|state=|last_reason'; cl

hdr "X8 guard killed DURING a storm under the supervisor: orphan stopped, record intact, new driver honours it"
sudo -n sh -c "echo \$\$ > /tmp/sup.pid; exec $D/irqf-supervisor -n /irqf.sup_x -w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.x8 -m $V/irqf_x8.rec -- $D/devc-irqf-test $B -x -d 30 -n /irqf.x8 -m $V/irqf_x8.rec" > /tmp/x8.txt 2>&1 & SP=$!
sleep 2; GP=$(sudo -n $D/irqf-supervisor -q -n /irqf.sup_x | sed -n 's/.* guard_pid=\([0-9]*\).*/\1/p'); echo "  SIGKILL guard $GP mid-storm"
sudo -n kill -KILL $GP; sleep 4; echo "  record: $(sudo -n cksum $V/irqf_x8.rec)"
sudo -n kill -TERM $(cat /tmp/sup.pid); wait $SP; echo "  supervisor rc=$?"
grep -E 'irqf-supervisor: \[|state=LATCHED|base=' /tmp/x8.txt; sudo -n rm -f /dev/shmem/irqf.sup_x; cl

hdr "END"; echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)  stray: $(sudo -n pidin -f an | grep -cE 'devc-irqf|irqf-guard|irqf-supervisor')"
echo "UART2 FR: $(sudo -n $D/pl011-peek fe201400 18)"
