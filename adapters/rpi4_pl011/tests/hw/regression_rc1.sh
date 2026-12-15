#!/bin/sh
# regression_rc1.sh - IRQ-Fence RC1 full regression on the Pi (QNX 8.0, BCM2711).
# Run as qnxuser (passwordless sudo -n) from ~/irqf:   sh adapters/rpi4_pl011/tests/hw/regression_rc1.sh
# Uses ONLY: the unowned PL011 UART2 (0xfe201400, vector 153) in INTERNAL
# LOOPBACK, its own shm objects (/irqf.r*), its own records under
# /data/IRQ-Fence/var/irqf_r*.rec, and processes it starts itself (stopped by
# their own pids). It never touches the console (0x7d), pin muxing, clocks or
# boot configuration. Every test is labelled with its class:
#   QTS = QNX_TARGET_SOFTWARE_TEST, RHI = REAL_HARDWARE_INTERRUPT_TEST,
#   RUA = REAL_UART_HARDWARE_TEST (internal loopback only), SFI = SYNTHETIC_FAULT_INJECTION
D=${IRQF_BIN:-/data/IRQ-Fence/bin}; V=/data/IRQ-Fence/var; P=$D/pl011-peek
B="-b fe201400 -i 153 -L"
own_clean() { sudo -n rm -f /dev/shmem/irqf.r* $V/irqf_r*.rec; }
hdr() { echo; echo "########## $*"; }
echo "# $(uname -a)"; pidin info | head -1; date -u
echo "# deployed binaries (sha256):"; sha256sum $D/*
echo "0x99 owners at start: $(sudo -n pidin irqs | grep -c 0x99)"; sudo -n pidin irqs | grep 0x7d
own_clean

hdr "T1 [QTS] portable core suite on the target"
$D/irqf-test-core | grep -E 'stress|passed'

hdr "R1 [RHI] start/attach/stop, no traffic, 3 s"
sudo -n $D/devc-irqf $B -d 3 -n /irqf.r1 -m $V/irqf_r1.rec > /tmp/r1.txt 2>&1 & X=$!
sleep 1; echo "attached: $(sudo -n pidin irqs | grep 0x99)"; wait $X; echo "rc=$?"
grep -E 'SCHED|abilities|final' /tmp/r1.txt; echo "after stop 0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)"

hdr "R2 [RHI][RUA] legitimate traffic 8 B / 50 ms, 10 s"
sudo -n $D/devc-irqf $B -g 8 -d 10 -n /irqf.r2 -m $V/irqf_r2.rec 2>&1 | grep -E 'final|service pass|re-delivery'

hdr "R3 [RHI][RUA] legitimate traffic 32 B / 50 ms, 10 s"
sudo -n $D/devc-irqf $B -g 32 -d 10 -n /irqf.r3 -m $V/irqf_r3.rec 2>&1 | grep -E 'final|service pass|re-delivery'

hdr "S1 [SFI on RHI] synthetic stuck source: quarantine, backoff, probe, latch (3 trials)"
for k in 1 2 3; do own_clean
  sudo -n $D/devc-irqf-test $B -x -d 3 -n /irqf.r4 -m $V/irqf_r4.rec 2>&1 | grep -E 'trace: LATCHED|final|timer lateness|persistence' | sed "s/^/[trial $k] /"
done
sudo -n $D/devc-irqf-test $B -x -d 3 -n /irqf.r4b -m $V/irqf_r4b.rec 2>&1 | grep -E 'transition'

hdr "S1L [SFI] stuck source under 4-core CPU load (defect D13 regression), FIFO default, 3 trials"
for k in 1 2 3; do own_clean
  : > /tmp/hogs; for c in 1 2 3 4; do sh -c 'while :; do :; done' & echo $! >> /tmp/hogs; done
  sudo -n $D/devc-irqf-test $B -x -d 3 -n /irqf.r5 -m $V/irqf_r5.rec 2>&1 | grep -E 'SCHED|trace: LATCHED|quarantines=|timer lateness' | sed "s/^/[load $k] /"
  kill $(cat /tmp/hogs)
done
echo "-- for comparison: opt-in sporadic (-S 11, low priority above the hogs)"
own_clean; : > /tmp/hogs; for c in 1 2 3 4; do sh -c 'while :; do :; done' & echo $! >> /tmp/hogs; done
sudo -n $D/devc-irqf-test $B -x -d 3 -S 11 -n /irqf.r5 -m $V/irqf_r5.rec 2>&1 | grep -E 'SCHED|trace: LATCHED|quarantines=|timer lateness'
kill $(cat /tmp/hogs)

hdr "S2 [SFI] latch survives restart: mirror only (shm deleted), then operator RESET (SIGHUP)"
sudo -n rm -f /dev/shmem/irqf.r4 /dev/shmem/irqf.r4.tele
own_clean; sudo -n $D/devc-irqf-test $B -x -d 3 -n /irqf.r4 -m $V/irqf_r4.rec > /dev/null 2>&1
sudo -n rm -f /dev/shmem/irqf.r4 /dev/shmem/irqf.r4.tele
sudo -n sh -c "echo \$\$ > /tmp/r6.pid; exec $D/devc-irqf $B -d 3 -n /irqf.r4 -m $V/irqf_r4.rec" > /tmp/r6.txt 2>&1 & X=$!
sleep 1; sudo -n kill -HUP $(cat /tmp/r6.pid); wait $X
grep -E 'state=|last_reason|transition' /tmp/r6.txt

hdr "S3 [SFI] guard: 3 crashes in SERVICE -> LATCHED; L3 crash quiesce"
own_clean
sudo -n $D/irqf-guard -n /irqf.r7 -m $V/irqf_r7.rec -r 6 -- $D/devc-irqf-test $B -K 3 -d 1 -n /irqf.r7 -m $V/irqf_r7.rec 2>&1 | grep -E 'irqf-guard|last_reason'
echo "IMSC after crashes: $(sudo -n $P fe201400 38)"

hdr "S4 [SFI] corrupt mirror + blank shm -> fail safe LATCHED (reason 6)"
own_clean; sudo -n sh -c "printf 'IRQFjunkjunkjunkjunkjunkjunkjunk' > $V/irqf_r8.rec"
sudo -n $D/devc-irqf $B -d 1 -n /irqf.r8 -m $V/irqf_r8.rec 2>&1 | grep -E 'CORRUPT|state=|last_reason'

hdr "H1 [SFI] guard heartbeat: hang inside SERVICE (-H 5) -> SIGABRT, evidence, LATCHED after 3"
own_clean
sudo -n $D/irqf-guard -w 1000 -r 5 -n /irqf.r9 -m $V/irqf_r9.rec -- $D/devc-irqf-test $B -g 8 -H 5 -d 2 -n /irqf.r9 -m $V/irqf_r9.rec 2>&1 | grep -E 'irqf-guard|last_reason'
echo "IMSC after hang kills: $(sudo -n $P fe201400 38)"

hdr "H2 [SFI] false-latch prevention: driver SIGSTOPped while IDLE -> killed, restarted, NOT evidence"
own_clean
sudo -n $D/irqf-guard -w 1000 -r 3 -n /irqf.ra -m $V/irqf_ra.rec -- $D/devc-irqf $B -d 3 -n /irqf.ra -m $V/irqf_ra.rec > /tmp/ra.txt 2>&1 & G=$!
sleep 2; FP=$(sed -n 's/^irqf-guard: spawned pid \([0-9]*\).*/\1/p' /tmp/ra.txt | head -1); sudo -n kill -STOP $FP
wait $G; echo "guard rc=$?"; grep -E 'irqf-guard|last_reason' /tmp/ra.txt
echo "record written for /irqf.ra (expect none): $(ls $V/irqf_ra.rec 2>&1)"

hdr "I2 [RHI][QTS] ledger admission (ledgerd as uid 1000) before attach; second driver refused"
own_clean
sudo -n sh -c "echo \$\$ > /tmp/ld.pid; exec $D/irqf-ledgerd -u 1000:1000" > /tmp/ld.txt 2>&1 &
sleep 1
sudo -n $D/devc-irqf $B -g 8 -d 3 -C 1 -l /dev/irqf/ledger -n /irqf.rb -m $V/irqf_rb.rec > /tmp/rb.txt 2>&1 & X=$!
sleep 1; sudo -n cat /dev/irqf/ledger | grep -E 'cpu1|id='
sudo -n $D/devc-irqf $B -d 1 -C 1 -l /dev/irqf/ledger -n /irqf.rc -m $V/irqf_rc.rec 2>&1 | grep -E 'ledger'
wait $X; grep -E 'ledger|final' /tmp/rb.txt
echo "after exit:"; sudo -n cat /dev/irqf/ledger | grep -E 'cpu1'
echo "ledgerd identity: $(pidin -p $(cat /tmp/ld.pid) -F '%U %V' | tail -1)"; cat /tmp/ld.txt
sudo -n kill $(cat /tmp/ld.pid)

hdr "U1 [RHI][RUA] least privilege: driver as uid 1000 with traffic; then storm containment as uid 1000"
own_clean
sudo -n sh -c "echo \$\$ > /tmp/rd.pid; exec $D/devc-irqf $B -g 8 -d 4 -u 1000:1000 -n /irqf.rd -m $V/irqf_rd.rec" > /tmp/rd.txt 2>&1 & X=$!
sleep 2; echo "identity: $(pidin -p $(cat /tmp/rd.pid) -F '%U %V' | tail -1)"; wait $X
grep -E 'now uid|final|precise' /tmp/rd.txt
sudo -n $D/devc-irqf-test $B -x -d 3 -u 1000:1000 -n /irqf.re -m $V/irqf_re.rec 2>&1 | grep -E 'now uid|trace: LATCHED|last_reason'
ls -l $V/irqf_re.rec

hdr "C1 [RUA] client data path /dev/ser9: blocking read woken by write; 2930-byte round trip; signal unblock"
own_clean
sudo -n sh -c "echo \$\$ > /tmp/rf.pid; exec $D/devc-irqf $B -d 12 -s /dev/ser9 -n /irqf.rf -m $V/irqf_rf.rec" > /tmp/rf.txt 2>&1 & X=$!
sleep 1; ls -l /dev/ser9
sudo -n sh -c 'head -c 15 /dev/ser9 > /tmp/rfr.txt' & RD=$!
sleep 1; echo "blocked before data: $(kill -0 $RD 2>/dev/null && echo yes || echo no)"
sudo -n sh -c 'printf "hello-irqfence\n" > /dev/ser9'; wait $RD; echo "read back: [$(cat /tmp/rfr.txt)]"
i=0; : > /tmp/rfbig.txt; while [ $i -lt 60 ]; do echo "line $i abcdefghijklmnopqrstuvwxyz0123456789ABCD" >> /tmp/rfbig.txt; i=$((i+1)); done
N=$(wc -c < /tmp/rfbig.txt); sudo -n sh -c "head -c $N /dev/ser9 > /tmp/rfbigr.txt" & RD=$!
sleep 1; sudo -n sh -c 'cat /tmp/rfbig.txt > /dev/ser9'; wait $RD
cmp /tmp/rfbig.txt /tmp/rfbigr.txt && echo "BULK_IDENTICAL $N bytes"
sudo -n sh -c 'echo $$ > /tmp/rfh.pid; exec head -c 5 /dev/ser9' > /dev/null 2>&1 & RD=$!
sleep 1; sudo -n kill -INT $(cat /tmp/rfh.pid); wait $RD; echo "unblocked reader rc=$? (130 = SIGINT)"
sudo -n sh -c 'stty < /dev/ser9' 2>&1 | head -1
sudo -n kill -TERM $(cat /tmp/rf.pid); wait $X; grep -E 'serving|final|data path' /tmp/rf.txt
echo "node after stop: $(ls /dev/ser9 2>&1)"

hdr "V1 [QTS] option validation (each refused, rc 2)"
for a in "-C 40" "-t 0" "-B 0" "-c 0" "-S 5" "-S 25" "-l /dev/irqf/ledger" "-u 0:0"; do
  sudo -n $D/devc-irqf $B -d 1 $a -n /irqf.rg -m $V/irqf_rg.rec > /tmp/rg.txt 2>&1; echo "[$a] rc=$?: $(grep -vE '^ |^usage' /tmp/rg.txt | head -1)"
done

hdr "TM [QTS] timer characterisation (ClockPeriod read only)"
sudo -n $D/irqf-timing 2000 250

own_clean
hdr "END"; echo "0x99 owners at end: $(sudo -n pidin irqs | grep -c 0x99)"; sudo -n pidin irqs | grep 0x7d
echo "stray test processes: $(sudo -n pidin -f an | grep -cE 'devc-irqf|irqf-guard|irqf-ledgerd')"; pidin info | head -1
