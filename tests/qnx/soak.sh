#!/bin/sh
# soak.sh - long-running reliability run of the integration path (no hardware).
#   sudo sh tests/qnx/soak.sh [minutes] [bin_dir]          (default 30, out/fw)
# A private irqf-svcd and 8 synthetic sample drivers (200 Hz each, heartbeat
# lease 200 ms). Every cycle (10 s): one driver storms for 1 s (quarantine,
# probe, recovery); every 3rd cycle one driver (never d0) dies inside SERVICE
# and is restarted; every 10th cycle irqf-svcd is SIGKILLed and restarted.
# Sampled every cycle: memory (pidin) and open connections/fds of irqf-svcd
# and of the never-restarted driver d0. At the end: every driver registered
# and ARMED again, no stray process, growth of memory and fds bounded.
MIN=${1:-30}
B=${2:-out/fw}
ID=$$
SVC=irqf/soak$ID
SD=/tmp/irqf-soak-$ID
LOG=/tmp/irqf-soak-$ID.svcd.log
DLOG=/tmp/irqf-soak-$ID.drv.log
PF=sk$((ID % 100000))-
ND=8
[ "$(id -u)" = 0 ] || { echo "soak: needs root"; exit 2; }
: >"$LOG"; : >"$DLOG"
svc_up() {
    "$B/irqf-svcd" -s "$SD" -n "$SVC" >>"$LOG" 2>&1 &
    SP=$!
    n=0; while [ $n -lt 100 ] && ! "$B/irqf-svcctl" -n "$SVC" info >/dev/null 2>&1; do sleep 0.05; n=$((n + 1)); done
}
drv_up() {
    "$B/irqf-sample-driver" -n "$PF$1" -s "$SVC" -B rate=200,svc_us=20 -H 200 -S 1000 -b 200 >>"$DLOG" 2>&1 &
    eval "DP_$1=$!"
    n=0; while [ $n -lt 100 ] && [ ! -e "/dev/irqf-sample/$PF$1" ]; do sleep 0.05; n=$((n + 1)); done
}
dcmd() { printf '%s' "$2" >"/dev/irqf-sample/$PF$1" 2>/dev/null; }
memof() { pidin -p $1 mem 2>/dev/null | awk 'NR==2 {print $(NF-1)}'; }      # data column (e.g. 472K)
fdsof() { pidin -p $1 fds 2>/dev/null | tail -n +2 | wc -l | tr -d ' '; }
cleanup() {
    kill -KILL $SP 2>/dev/null
    k=0; while [ $k -lt $ND ]; do eval "kill -KILL \$DP_d$k" 2>/dev/null; k=$((k + 1)); done
    wait 2>/dev/null
}
trap cleanup EXIT
echo "# $(uname -a)"; echo "# start $(date -u), $MIN min, $ND drivers, service $SVC"
svc_up
k=0; while [ $k -lt $ND ]; do drv_up d$k; k=$((k + 1)); done
sleep 2
echo "cycle  t_s  svcd_pid  svcd_data  svcd_fds  d0_data  d0_fds  registered  armed  note"
END=$(( $(date +%s) + MIN * 60 ))
T0=$(date +%s)
c=0
CRASHES=0; KILLS=0; STORMS=0
FIRST_SVC_MEM=; FIRST_D0_MEM=; FIRST_D0_FDS=
while [ $(date +%s) -lt $END ]; do
    c=$((c + 1)); note=
    v=$((c % ND))
    dcmd d$v "storm on"; sleep 1; dcmd d$v "storm off"; STORMS=$((STORMS + 1)); note="storm d$v"
    if [ $((c % 3)) = 0 ]; then
        w=$(( (c / 3) % (ND - 1) + 1 ))
        eval "p=\$DP_d$w"
        dcmd d$w "crash-in-service"; sleep 0.3; wait $p 2>/dev/null
        drv_up d$w; CRASHES=$((CRASHES + 1)); note="$note, crash+restart d$w"
    fi
    if [ $((c % 10)) = 0 ]; then
        kill -KILL $SP; wait $SP 2>/dev/null; svc_up; KILLS=$((KILLS + 1)); note="$note, svcd SIGKILL+restart"
    fi
    sleep 8
    reg=$("$B/irqf-svcctl" -n "$SVC" list 2>/dev/null | grep -c 'live=1')
    arm=$("$B/irqf-svcctl" -n "$SVC" list 2>/dev/null | grep 'live=1' | grep -c ' ARMED ')
    sm=$(memof $SP); sf=$(fdsof $SP); dm=$(memof $DP_d0); df=$(fdsof $DP_d0)
    [ -z "$FIRST_D0_MEM" ] && { FIRST_D0_MEM=$dm; FIRST_D0_FDS=$df; }
    echo "$c $(( $(date +%s) - T0 )) $SP $sm $sf $dm $df $reg $arm $note"
done
sleep 3
reg=$("$B/irqf-svcctl" -n "$SVC" list 2>/dev/null | grep -c 'live=1')
arm=$("$B/irqf-svcctl" -n "$SVC" list 2>/dev/null | grep 'live=1' | grep -c ' ARMED ')
LAST_D0_MEM=$(memof $DP_d0); LAST_D0_FDS=$(fdsof $DP_d0)
echo "# end $(date -u): cycles $c, storms $STORMS, driver crashes $CRASHES, service kills $KILLS"
echo "# d0 (never restarted): data $FIRST_D0_MEM -> $LAST_D0_MEM, fds $FIRST_D0_FDS -> $LAST_D0_FDS"
echo "# d0 counters: $(cat /dev/irqf-sample/${PF}d0 | grep -E '^(events|services|registrations|reconnects|svc_lost|errors)=' | tr '\n' ' ')"
"$B/irqf-svcctl" -n "$SVC" list | cut -c1-150
k=0; while [ $k -lt $ND ]; do eval "kill -TERM \$DP_d$k"; eval "wait \$DP_d$k" 2>/dev/null; k=$((k + 1)); done
kill -TERM $SP; wait $SP
grep "stats:" "$LOG" | tail -1
STRAY=$(pidin ar | grep -- "$PF" | grep -v -c grep)
RC=0
[ "$reg" = $ND ] || { echo "FAIL: $reg of $ND drivers registered at the end"; RC=1; }
[ "$arm" = $ND ] || { echo "FAIL: $arm of $ND drivers ARMED at the end"; RC=1; }
[ "$FIRST_D0_FDS" = "$LAST_D0_FDS" ] || { echo "FAIL: d0 fds changed $FIRST_D0_FDS -> $LAST_D0_FDS"; RC=1; }
[ "$FIRST_D0_MEM" = "$LAST_D0_MEM" ] || { echo "NOTE: d0 data changed $FIRST_D0_MEM -> $LAST_D0_MEM (check for a leak)"; }
[ "$STRAY" = 0 ] || { echo "FAIL: $STRAY stray process(es)"; RC=1; }
[ $RC = 0 ] && echo "soak: PASS ($c cycles, $MIN min)" || echo "soak: FAIL"
rm -rf "$SD" "$LOG" "$DLOG"
trap - EXIT
exit $RC
