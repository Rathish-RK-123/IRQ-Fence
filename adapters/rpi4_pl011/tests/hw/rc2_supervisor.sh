#!/bin/sh
# rc2_supervisor.sh - RC2 Phase 2 on the Pi: irqf-supervisor -> irqf-guard ->
# devc-irqf -> PL011 UART2 (internal loopback, vector 153). Run as qnxuser
# (passwordless sudo -n) from ~/irqf. Uses only its own shm objects
# (/irqf.sup_t, /irqf.s*), its own records ($V/irqf_s*.rec) and processes it
# starts itself; every kill targets a pid read from the supervisor's own status
# region. Startup scripts are not touched.
D=${IRQF_BIN:-/data/IRQ-Fence/bin}; V=/data/IRQ-Fence/var
B="-b fe201400 -i 153 -L"
SUP=/irqf.sup_t
hdr() { echo; echo "########## $*"; }
own_clean() { sudo -n rm -f /dev/shmem/irqf.s[0-9]* /dev/shmem/irqf.sup_t $V/irqf_s*.rec; }
q() { sudo -n $D/irqf-supervisor -q -n $SUP; }
fld() { q | sed -n "s/.* $1=\([0-9-]*\).*/\1/p"; }
# start: sup_start <log> <supervisor opts> -- <guard opts> -- <driver + opts>
sup_start() { L=$1; shift; sudo -n sh -c "echo \$\$ > /tmp/sup.pid; exec $D/irqf-supervisor -n $SUP $*" > $L 2>&1 & SP=$!; sleep 1; }
owners() { sudo -n pidin irqs | grep -c 0x99; }
summary() { echo "status: $(q)"; echo "0x99 owners: $(owners)"; }

echo "# $(uname -a)"; date -u; sha256sum $D/irqf-supervisor $D/irqf-guard $D/devc-irqf $D/devc-irqf-test
echo "0x99 owners at start: $(owners)"; own_clean

hdr "S0 option validation and query without a region"
for a in "-r x" "-r 2000" "-w 50" "-W 0" ""; do sudo -n $D/irqf-supervisor $a > /tmp/s0.txt 2>&1; echo "[$a] rc=$? $(head -1 /tmp/s0.txt)"; done
sudo -n $D/irqf-supervisor -q -n /irqf.nosuch; echo "query rc=$?"
sudo -n $D/irqf-guard -r abc -- /bin/true > /tmp/s0.txt 2>&1; echo "guard -r abc rc=$? $(head -1 /tmp/s0.txt)"

hdr "S1 driver normal exit -> guard exits 0 -> supervisor STOPPED, no restart"
sup_start /tmp/s1.txt "-w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.s1 -m $V/irqf_s1.rec -- $D/devc-irqf $B -g 8 -d 2 -n /irqf.s1 -m $V/irqf_s1.rec"
wait $SP; echo "supervisor rc=$?"; grep -E 'irqf-supervisor|irqf-guard|final' /tmp/s1.txt; summary

hdr "S2 driver crashes in SERVICE x3 (device evidence) -> guard latches the line, supervisor does NOT count it"
own_clean
sup_start /tmp/s2.txt "-w 1000 -- $D/irqf-guard -w 1000 -r 6 -n /irqf.s2 -m $V/irqf_s2.rec -- $D/devc-irqf-test $B -K 3 -d 1 -n /irqf.s2 -m $V/irqf_s2.rec"
wait $SP; echo "supervisor rc=$?"; grep -E 'irqf-supervisor|irqf-guard|last_reason' /tmp/s2.txt; summary
echo "IMSC after: $(sudo -n $D/pl011-peek fe201400 38)"

hdr "S3 driver killed while IDLE -> guard restarts it (NOT evidence); supervisor untouched"
own_clean
sup_start /tmp/s3.txt "-w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.s3 -m $V/irqf_s3.rec -- $D/devc-irqf $B -g 8 -d 4 -n /irqf.s3 -m $V/irqf_s3.rec"
sleep 1; DP=$(fld driver_pid); echo "killing driver pid $DP (SIGKILL)"; sudo -n kill -KILL $DP
wait $SP; echo "supervisor rc=$?"; grep -E 'irqf-supervisor|irqf-guard|final' /tmp/s3.txt; summary
echo "record for /irqf.s3 (expect none: not evidence): $(ls $V/irqf_s3.rec 2>&1)"

hdr "S4 driver hangs in SERVICE (-H 5) -> guard SIGABRT, evidence, latch; guard keeps beating, supervisor quiet"
own_clean
sup_start /tmp/s4.txt "-w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.s4 -m $V/irqf_s4.rec -- $D/devc-irqf-test $B -g 8 -H 5 -d 2 -n /irqf.s4 -m $V/irqf_s4.rec"
wait $SP; echo "supervisor rc=$?"; grep -E 'irqf-supervisor|irqf-guard|last_reason' /tmp/s4.txt; summary

hdr "S5+S10 guard SIGKILLed -> orphaned driver stopped, guard restarted, traffic resumes (healthy resume)"
own_clean
sup_start /tmp/s5.txt "-w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.s5 -m $V/irqf_s5.rec -- $D/devc-irqf $B -g 8 -d 60 -n /irqf.s5 -m $V/irqf_s5.rec"
sleep 1; GP=$(fld guard_pid); DP=$(fld driver_pid); echo "guard $GP driver $DP; SIGKILL guard"
sudo -n kill -KILL $GP; sleep 4
echo "old driver $DP alive: $(kill -0 $DP 2>/dev/null && echo yes || echo no); new guard $(fld guard_pid) new driver $(fld driver_pid); 0x99 owners: $(owners)"
sleep 2; sudo -n kill -TERM $(cat /tmp/sup.pid); wait $SP; echo "supervisor rc=$?"
grep -E 'irqf-supervisor|irqf-guard|final' /tmp/s5.txt; summary

hdr "S6 guard heartbeat lost (guard SIGSTOPped) -> HANG detected, guard killed, orphan stopped, restarted"
own_clean
sup_start /tmp/s6.txt "-w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.s6 -m $V/irqf_s6.rec -- $D/devc-irqf $B -g 8 -d 60 -n /irqf.s6 -m $V/irqf_s6.rec"
sleep 1; GP=$(fld guard_pid); echo "SIGSTOP guard $GP"; sudo -n kill -STOP $GP; sleep 5
echo "new guard $(fld guard_pid); 0x99 owners: $(owners)"
sudo -n kill -TERM $(cat /tmp/sup.pid); wait $SP; echo "supervisor rc=$?"
grep -E 'irqf-supervisor|HANG' /tmp/s6.txt; summary

hdr "S7 repeated guard failures -> bounded back-off 200, 400, 800 ms"
own_clean
sup_start /tmp/s7.txt "-r 5 -w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.s7 -m $V/irqf_s7.rec -- $D/devc-irqf $B -d 60 -n /irqf.s7 -m $V/irqf_s7.rec"
for k in 1 2 3; do sleep 1; GP=$(fld guard_pid); echo "[$k] SIGKILL guard $GP"; sudo -n kill -KILL $GP; sleep 3; done
sudo -n kill -TERM $(cat /tmp/sup.pid); wait $SP; echo "supervisor rc=$?"
grep -E 'restart in|final state' /tmp/s7.txt; summary

hdr "S8 restart limit: -r 2, three guard failures -> GAVE_UP (rc 4), no loop, line released"
own_clean
sup_start /tmp/s8.txt "-r 2 -w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.s8 -m $V/irqf_s8.rec -- $D/devc-irqf $B -d 60 -n /irqf.s8 -m $V/irqf_s8.rec"
for k in 1 2 3; do sleep 1; GP=$(fld guard_pid); echo "[$k] SIGKILL guard $GP"; sudo -n kill -KILL $GP; sleep 3; done
wait $SP; echo "supervisor rc=$?"; grep -E 'irqf-supervisor' /tmp/s8.txt; summary
echo "supervisor still running: $(kill -0 $SP 2>/dev/null && echo yes || echo no)"

hdr "S9 latch preserved across a guard failure: LATCHED line, guard killed, restarted driver still LATCHED"
own_clean
sudo -n $D/irqf-guard -r 6 -n /irqf.s9 -m $V/irqf_s9.rec -- $D/devc-irqf-test $B -K 3 -d 1 -n /irqf.s9 -m $V/irqf_s9.rec 2>&1 | grep -E 'LATCHED'
echo "record before: $(sudo -n cksum $V/irqf_s9.rec)"
sup_start /tmp/s9.txt "-w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.s9 -m $V/irqf_s9.rec -- $D/devc-irqf $B -d 60 -n /irqf.s9 -m $V/irqf_s9.rec"
sleep 1; GP=$(fld guard_pid); echo "SIGKILL guard $GP"; sudo -n kill -KILL $GP; sleep 4
sudo -n kill -TERM $(cat /tmp/sup.pid); wait $SP; echo "supervisor rc=$?"
grep -E 'irqf-supervisor|state=|last_reason' /tmp/s9.txt
echo "record after:  $(sudo -n cksum $V/irqf_s9.rec)"; summary

own_clean
hdr "END"; echo "0x99 owners at end: $(owners)"
echo "stray: $(sudo -n pidin -f an | grep -cE 'devc-irqf|irqf-guard|irqf-supervisor')"
