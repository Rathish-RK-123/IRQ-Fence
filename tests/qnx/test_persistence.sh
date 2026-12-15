#!/bin/sh
# test_persistence.sh - persistence and recovery of irqf-svcd's fault records.
#
#   sudo sh tests/qnx/test_persistence.sh [bin_dir]      (default out/fw)
#
# Runs a private irqf-svcd (name irqf/pt<pid>, state /tmp/irqf-pt-<pid>) and
# idle irqf-sample-driver processes (synthetic backend, no hardware). Stops
# only the processes it started. Question answered throughout: can a LATCHED
# (or otherwise faulted) registration ever come back ARMED because state was
# lost, corrupted, or the service died?
#
# Covered: graceful restart, SIGKILL of the service, driver restart, corrupt
# record, truncated record, deleted record, deleted / corrupt state index,
# wiped state directory (default and strict mode), stale temporary files,
# SIGKILL during rapid record writes, 50 kill/restart cycles.
# NOT covered here (no claim made): power loss, SD-card write failure or full
# file system, media corruption below the file system.
B=${1:-out/fw}
ID=$$
SVC=irqf/pt$ID
SD=/tmp/irqf-pt-$ID
LOG=/tmp/irqf-pt-$ID.log          # irqf-svcd (stderr is unbuffered: one writer per file)
DLOG=/tmp/irqf-pt-$ID.drv.log      # sample drivers
PF=pt$((ID % 100000))-
NP=0
NF=0
SP=
DRV=

ck() {  # ck <0|1> description
    if [ "$1" = 0 ]; then NP=$((NP + 1)); echo "  PASS  $2"; else NF=$((NF + 1)); echo "  FAIL  $2"; fi
}
grp() { echo; echo "== $1"; }

svc_up() {
    "$B/irqf-svcd" -s "$SD" -n "$SVC" "$@" >>"$LOG" 2>&1 &
    SP=$!
    n=0
    while [ $n -lt 200 ]; do
        "$B/irqf-svcctl" -n "$SVC" info >/dev/null 2>&1 && return 0
        kill -0 $SP 2>/dev/null || return 1
        sleep 0.02
        n=$((n + 1))
    done
    return 1
}
svc_term() { [ -n "$SP" ] && kill -TERM $SP 2>/dev/null; wait $SP 2>/dev/null; SP=; }
svc_kill() { [ -n "$SP" ] && kill -KILL $SP 2>/dev/null; wait $SP 2>/dev/null; SP=; }

drv_up() {  # drv_up NAME
    "$B/irqf-sample-driver" -n "$PF$1" -s "$SVC" >>"$DLOG" 2>&1 &
    eval "DP_$1=$!"
    DRV="$DRV $!"
    n=0
    while [ $n -lt 200 ]; do
        [ -e "/dev/irqf-sample/$PF$1" ] && return 0
        sleep 0.02
        n=$((n + 1))
    done
    return 1
}
drv_down() { eval "p=\$DP_$1"; kill -TERM $p 2>/dev/null; wait $p 2>/dev/null; }

field() {  # field NAME KEY -> value from irqf-svcctl tele (state is column 3)
    l=$("$B/irqf-svcctl" -n "$SVC" tele "$PF$1" 2>/dev/null)
    if [ "$2" = state ]; then echo "$l" | awk '{print $3}'; else echo "$l" | tr ' ' '\n' | grep "^$2=" | cut -d= -f2; fi
}
wstate() {  # wstate NAME STATE ms
    n=0
    while [ $n -lt $(($3 / 20)) ]; do
        [ "$(field "$1" state)" = "$2" ] && return 0
        sleep 0.02
        n=$((n + 1))
    done
    return 1
}
regd() {  # wait until the driver is registered (live=1)
    n=0
    while [ $n -lt 150 ]; do
        [ "$(field "$1" live)" = 1 ] && return 0
        sleep 0.02
        n=$((n + 1))
    done
    return 1
}
rec() { echo "$SD/$PF$1.rec"; }
recok() { "$B/irqf-tele" -m "$(rec "$1")" >/dev/null 2>&1; }
tv() { eval "[ $1 ]" && echo 0 || echo 1; }   # tv "<test expr>" -> 0/1

cleanup() {
    svc_kill
    for p in $DRV; do kill -KILL $p 2>/dev/null; done
    wait 2>/dev/null
}
trap cleanup EXIT

if [ "$(id -u)" != 0 ]; then echo "test_persistence: needs root (name_attach, resmgr_attach)"; exit 2; fi
for t in irqf-svcd irqf-svcctl irqf-sample-driver irqf-tele; do
    [ -x "$B/$t" ] || { echo "test_persistence: $B/$t missing (build first)"; exit 2; }
done
mkdir -p "$SD" && chmod 700 "$SD"
: >"$LOG"; : >"$DLOG"
echo "test_persistence: service $SVC, state $SD (file system: $(df "$SD" | tail -1 | awk '{print $1}')), log $LOG"

# ---------------------------------------------------------------------- P01
grp "P01 operator latch survives a graceful service restart"
svc_up; ck $? "irqf-svcd started"
drv_up a; drv_up b; drv_up c
regd a && regd b && regd c; ck $? "three idle sample drivers registered (a, b, c)"
for n in b c; do
    "$B/irqf-svcctl" -n "$SVC" quarantine "$PF$n" >/dev/null
done
wstate b ARMED 3000 && wstate c ARMED 3000 && recok b && recok c
ck $? "'b' and 'c' had one strike (operator quarantine, automatic probe recovery): valid records on disk, ARMED"
"$B/irqf-svcctl" -n "$SVC" quarantine "${PF}a" latch >/dev/null
wstate a LATCHED 1000; ck $? "operator latched 'a'"
recok a; ck $? "'a' record valid on disk (CRC ok)"
[ -f "$SD/irqf.index" ] && grep -q "^${PF}a\$" "$SD/irqf.index"; ck $? "state index lists 'a'"
svc_term
svc_up; ck $? "service restarted (same state directory)"
regd a; ck $? "driver 'a' re-registered by itself"
ck $(tv "\"$(field a state)\" = LATCHED -a \"$(field a reason)\" = operator") "'a' still LATCHED, reason $(field a reason)"
wstate b ARMED 1000; ck $? "'b' still ARMED (no spurious latch)"

# ---------------------------------------------------------------------- P02
grp "P02 latch survives SIGKILL of the service"
svc_kill
svc_up; ck $? "service restarted after SIGKILL"
regd a; ck $(tv "\"$(field a state)\" = LATCHED") "'a' still LATCHED after an abrupt service death"

# ---------------------------------------------------------------------- P03
grp "P03 corrupt record (one byte flipped) -> fail-safe LATCHED"
svc_term
printf 'X' | dd of="$(rec b)" bs=1 seek=20 conv=notrunc 2>/dev/null
recok b; ck $(tv "$? != 0") "'b' record now fails its CRC check"
svc_up; regd b
ck $(tv "\"$(field b state)\" = LATCHED -a \"$(field b reason)\" = record-corrupt") "'b' starts LATCHED, reason $(field b reason)"
recok b; ck $? "a valid LATCHED record replaced the corrupt one"

# ---------------------------------------------------------------------- P04
grp "P04 truncated record (interrupted write without rename) -> LATCHED"
svc_term
dd if="$(rec c)" of="$SD/trunc.tmp" bs=10 count=1 2>/dev/null && mv "$SD/trunc.tmp" "$(rec c)"
ck $(tv "$(wc -c <"$(rec c)") -eq 10") "'c' record truncated to 10 bytes"
svc_up; regd c
ck $(tv "\"$(field c state)\" = LATCHED -a \"$(field c reason)\" = record-corrupt") "'c' starts LATCHED, reason $(field c reason)"

# ---------------------------------------------------------------------- P05
grp "P05 deleted record of a known registration -> LATCHED (was fail-open before the state index)"
drv_up d; regd d; wstate d ARMED 1000
"$B/irqf-svcctl" -n "$SVC" quarantine "${PF}d" latch >/dev/null
wstate d LATCHED 1000; ck $? "'d' latched by the operator"
svc_term
rm -f "$(rec d)"
svc_up; regd d
ck $(tv "\"$(field d state)\" = LATCHED -a \"$(field d reason)\" = record-corrupt") "record missing but listed in the index: 'd' LATCHED, reason $(field d reason)"
grep -q "record of '${PF}d' is MISSING" "$LOG"; ck $? "the service logged the missing record"

# ---------------------------------------------------------------------- P06
grp "P06 deleted state index -> rebuilt from the records"
"$B/irqf-svcctl" -n "$SVC" recover "${PF}b" >/dev/null
wstate b ARMED 3000; ck $? "operator recovered 'b' (ARMED, record rewritten)"
svc_term
rm -f "$SD/irqf.index"
svc_up
grep -q "state index absent: rebuilt from" "$LOG"; ck $? "index rebuilt from the record files"
regd a; regd b
ck $(tv "\"$(field a state)\" = LATCHED -a \"$(field b state)\" = ARMED") "'a' LATCHED, 'b' ARMED: states unchanged"
grep -q "^${PF}d\$" "$SD/irqf.index"; ck $? "rebuilt index lists 'd' again"

# ---------------------------------------------------------------------- P07
grp "P07 corrupt state index -> registrations without a valid record start LATCHED; not cleared by restarts"
drv_up e; regd e; wstate e ARMED 1000
svc_term
printf 'garbage' >"$SD/irqf.index"
rm -f "$(rec e)"
svc_up; regd e; regd b
grep -q "state index CORRUPT" "$LOG"; ck $? "service reported the corrupt index"
ck $(tv "\"$(field e state)\" = LATCHED") "'e' (record also lost) starts LATCHED (state $(field e state))"
ck $(tv "\"$(field b state)\" = ARMED") "'b' (valid record) keeps its state ARMED"
svc_term
svc_up; regd e
ck $(tv "\"$(field e state)\" = LATCHED") "after another restart 'e' is still LATCHED (the doubt is not forgotten)"
svc_term
"$B/irqf-svcd" -s "$SD" -I >>"$LOG" 2>&1; ck $? "operator re-initialised the index (irqf-svcd -I)"
head -2 "$SD/irqf.index" | grep -q "^STATUS OK\$"; ck $? "index valid again (STATUS OK)"
svc_up; regd e
"$B/irqf-svcctl" -n "$SVC" recover "${PF}e" >/dev/null
wstate e ARMED 3000; ck $? "operator recovered 'e' -> ARMED"

# ---------------------------------------------------------------------- P08
grp "P08 stale temporary files are ignored"
svc_term
printf 'junk' >"$(rec a).tmp"
printf 'junk' >"$SD/irqf.index.tmp"
svc_up; regd a; regd e
ck $(tv "\"$(field a state)\" = LATCHED -a \"$(field e state)\" = ARMED") "'a' LATCHED, 'e' ARMED: leftovers of interrupted writes had no effect"

# ---------------------------------------------------------------------- P09
grp "P09 SIGKILL of the service during rapid record writes (30 cycles)"
bad=0
k=0
c0=$(grep -c "state index CORRUPT" "$LOG")
while [ $k -lt 30 ]; do
    ( i=0; while [ $i -lt 20 ]; do
          "$B/irqf-svcctl" -n "$SVC" quarantine "${PF}e" >/dev/null 2>&1
          "$B/irqf-svcctl" -n "$SVC" recover "${PF}e" >/dev/null 2>&1
          i=$((i + 1)); done ) &
    w=$!
    sleep 0.0$((k % 9 + 1))
    svc_kill
    wait $w 2>/dev/null
    for f in "$SD"/*.rec; do "$B/irqf-tele" -m "$f" >/dev/null 2>&1 || bad=$((bad + 1)); done
    svc_up || bad=$((bad + 100))
    [ "$(grep -c "state index CORRUPT" "$LOG")" = "$c0" ] || bad=$((bad + 1000))
    k=$((k + 1))
done
ck $(tv "$bad -eq 0") "after every kill: every record file valid, index valid, service restarts (errors $bad)"
regd a; ck $(tv "\"$(field a state)\" = LATCHED") "'a' still LATCHED after 30 kills during writes"

# ---------------------------------------------------------------------- P10
grp "P10 a LATCHED registration never comes back ARMED: 50 SIGKILL/restart cycles"
armed=0
k=0
while [ $k -lt 50 ]; do
    svc_kill
    svc_up || armed=$((armed + 100))
    regd a || armed=$((armed + 10000))
    s=$(field a state)
    [ "$s" = ARMED ] && armed=$((armed + 1))
    k=$((k + 1))
done
regd a
ck $(tv "$armed -eq 0 -a \"$(field a state)\" = LATCHED") "50 cycles: never ARMED (errors $armed), state $(field a state)"

# ---------------------------------------------------------------------- P11
grp "P11 driver restart keeps the service-side state"
eval "kill -KILL \$DP_a"; eval "wait \$DP_a" 2>/dev/null
n=0; while [ $n -lt 50 ] && [ "$(field a live)" != 0 ]; do sleep 0.02; n=$((n + 1)); done
ck $(tv "\"$(field a live)\" = 0 -a \"$(field a state)\" = LATCHED") "driver 'a' killed (SIGKILL): registration dead, still LATCHED"
drv_up a; regd a
ck $(tv "\"$(field a state)\" = LATCHED -a \"$(field a registrations)\" -ge 2") "restarted driver adopted it (registrations $(field a registrations)): still LATCHED"
drv_down a
drv_up a; regd a
ck $(tv "\"$(field a state)\" = LATCHED") "graceful stop (unregister) + start: LATCHED restored from the record"

# ---------------------------------------------------------------------- P12
grp "P12 wiped state directory, default mode (documented limitation)"
svc_term
rm -rf "$SD"
svc_up; regd a
grep -q "new state directory" "$LOG"; ck $? "service treats an empty, index-less directory as a first start"
ck $(tv "\"$(field a state)\" = ARMED") "'a' ARMED: WITHOUT strict mode a wiped state directory forgets the latch (L-67)"

# ---------------------------------------------------------------------- P13
grp "P13 wiped state directory, strict mode (-S) -> every registration starts LATCHED"
"$B/irqf-svcctl" -n "$SVC" quarantine "${PF}a" latch >/dev/null
svc_term
rm -rf "$SD"
svc_up -S; regd a; regd b
grep -q "STRICT state: no state index" "$LOG"; ck $? "strict mode reported the missing state"
ck $(tv "\"$(field a state)\" = LATCHED -a \"$(field b state)\" = LATCHED -a \"$(field a reason)\" = record-corrupt") "'a' and 'b' LATCHED (reason $(field a reason)) until recovered"
"$B/irqf-svcctl" -n "$SVC" recover "${PF}b" >/dev/null
wstate b ARMED 3000; ck $? "operator recovered 'b'"
grep -q "^STATUS LOST\$" "$SD/irqf.index"; ck $? "the index records the doubt (STATUS LOST)"
svc_term
svc_up -S; drv_up f; regd a; regd b; regd f
grep -q "IN DOUBT since an earlier start" "$LOG"; ck $? "restart: the doubt was read back, not forgotten"
ck $(tv "\"$(field a state)\" = LATCHED -a \"$(field b state)\" = ARMED") "'a' LATCHED, 'b' ARMED (both have valid records)"
ck $(tv "\"$(field f state)\" = LATCHED") "'f' (never seen in this directory, no record) starts LATCHED while in doubt"
svc_term
"$B/irqf-svcd" -s "$SD" -I >>"$LOG" 2>&1; ck $? "operator: 'irqf-svcd -I' declares the records present complete"
grep -q "^STATUS OK\$" "$SD/irqf.index"; ck $? "index STATUS OK"
svc_up -S; drv_up g; regd a; regd g
ck $(tv "\"$(field a state)\" = LATCHED") "'a' keeps its LATCHED record"
ck $(tv "\"$(field g state)\" = ARMED") "a new name 'g' now starts ARMED (state no longer in doubt)"

# ---------------------------------------------------------------------- end
grp "cleanup"
for n in a b c d e f g; do drv_down $n; done
svc_term
ck $(tv "-z \"$(ls /dev/irqf-sample 2>/dev/null | grep "^$PF")\"") "no driver path left"
grep -E "stats:" "$LOG" | tail -1
rm -rf "$SD"
echo
echo "test_persistence: $NP/$((NP + NF)) passed, $NF failed (logs $LOG $DLOG)"
[ $NF -eq 0 ]
