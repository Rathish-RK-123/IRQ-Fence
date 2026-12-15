#!/bin/sh
# irqf-demo.sh - IRQ-Fence RC2 (build 29) terminal demonstration for the Raspberry Pi 4 / QNX 8.0.0.
#
#   sh irqf-demo.sh            interactive menu
#   sh irqf-demo.sh <0-9>      run one menu option non-interactively; exit code = its result
#
# Every option runs the REAL deployed build-29 binaries in /data/IRQ-Fence/bin
# and prints their complete output and exit codes. Nothing is simulated by this
# script. The only extra programs (demo addendum, /data/IRQ-Fence/demo/bin) are:
#   irqf-tele   (tools/irqf_tele_dump.c) read-only viewer: maps the driver's own
#               shared memory and records read-only and decodes them;
#   irqf-sigdfl (tools/irqf_sigdfl.c) launcher: restores the default SIGHUP/
#               SIGTERM/SIGINT disposition and execs the program unchanged (same
#               pid). Without it, a SIGHUP ignored by the caller (nohup) is
#               inherited by the driver and its operator RESET is lost (T07).
#
# Hardware scope: PL011 UART2 (0xfe201400, vector 153) in INTERNAL LOOPBACK
# (UARTCR.LBE: no pin is driven). The console UART (devc-serminiuart, vector
# 0x7d) is never touched. No boot configuration, pin mux, clock, interrupt
# routing or startup script is changed, and nothing reboots.
#
# Resources owned by the demo (and the ONLY ones it cleans up):
#   processes it starts (pids recorded in /data/IRQ-Fence/demo/run/*.pid and
#   verified by name before any signal), shared memory /dev/shmem/irqf.demo*,
#   logs in /data/IRQ-Fence/demo/run, records in /data/IRQ-Fence/var/demo
#   (fault records are KEPT: they are the persistent fault history).
#
# Result codes per option: 0 PASS, 1 FAIL, 2 BLOCKED (a precondition is not met:
# missing binary, no permission, vector 153 held by a process the demo did not start).

D=${IRQF_BIN:-/data/IRQ-Fence/bin}
T=${IRQF_DEMO_BIN:-/data/IRQ-Fence/demo/bin}
SRC=${IRQF_SRC:-/data/home/qnxuser/irqf}
R=/data/IRQ-Fence/demo/run
V=/data/IRQ-Fence/var/demo
H=$V/history
UART=fe201400
VEC=153
B="-b $UART -i $VEC -L"
SVC=/irqf.demo          # demo service shared memory
SUPSHM=/irqf.demo_sup   # demo supervisor status region
TAU=250                 # driver default tau (us), as used by every demo run
BURST=4                 # driver default burst
SIGDFL=""               # set by preflight to $T/irqf-sigdfl when present

# ------------------------------------------------------------------ helpers
hr()   { echo "----------------------------------------------------------------------"; }
say()  { echo; hr; echo "== $*"; hr; }
note() { echo "   note: $*"; }
res()  { # res <option> <rc> <text>
    case $2 in 0) w=PASS;; 2) w=BLOCKED;; *) w=FAIL;; esac
    echo; echo ">> option $1 result: $w (rc $2) $3"; return $2; }

need() { # need <binary>... -> 0 if all exist and are executable
    m=0
    for b in "$@"; do
        if [ ! -x "$b" ]; then echo "   BLOCKED: required binary missing or not executable: $b"; m=1; fi
    done
    return $m; }

owners() { sudo -n pidin irqs 2>/dev/null | grep -c "0x99"; }
console_line() { sudo -n pidin irqs 2>/dev/null | grep "0x7d" | head -1; }

# is <pid> alive and running program <name>? (guards every signal we send)
is_ours() { [ -n "$1" ] && sudo -n pidin -p "$1" -f n 2>/dev/null | grep -q "$2"; }

svc_pid() { cat $R/service.pid 2>/dev/null; }
svc_running() { is_ours "$(svc_pid)" irqf-supervisor; }

# history: keep the previous record instead of overwriting it
archive() { # archive <record file>
    if [ -f "$1" ]; then
        n=$(( $(cat $V/.seq 2>/dev/null || echo 0) + 1 )); echo $n > $V/.seq
        dst=$H/$(basename "$1" .rec).$n.rec
        sudo -n mv "$1" "$dst" && echo "   previous record kept as $dst"
    fi; }
histlog() { # histlog <label> <log>: append the real fault transitions of a run to the history log
    grep -E 'transition|trace: (QUARANTINED|LATCHED)|CORRUPT|DEVICE EVIDENCE|-> LATCHED|PROCESS evidence|\[RECOVERING\]|\[GAVE_UP\]' "$2" 2>/dev/null \
        | sed "s|^|[session $SESSION $1] |" >> $V/history.log; }

# run <label> <timeout_s> <command...>: run as root with its pid recorded,
# enforce a timeout (SIGTERM, then SIGKILL, to that pid only), print the
# complete output and the exit code. Sets RC.
run() {
    lbl=$1; lim=$2; shift 2
    log=$R/$lbl.log; pidf=$R/$lbl.pid; rm -f "$pidf"
    echo "\$ sudo $*"
    sudo -n sh -c 'echo $$ > "$0"; exec "$@"' "$pidf" $SIGDFL "$@" > "$log" 2>&1 &
    w=$!; k=0
    while kill -0 $w 2>/dev/null; do
        if [ $k -ge $lim ]; then
            p=$(cat "$pidf" 2>/dev/null)
            echo "!! TIMEOUT after ${lim} s: SIGTERM to pid $p (started by this demo)"
            [ -n "$p" ] && sudo -n kill -TERM $p 2>/dev/null; sleep 3
            kill -0 $w 2>/dev/null && { echo "!! still running: SIGKILL to pid $p"; sudo -n kill -KILL $p 2>/dev/null; }
            break
        fi
        sleep 1; k=$((k + 1))
    done
    wait $w; RC=$?
    cat "$log"
    echo "[exit $RC]  (complete output kept in $log)"
    rm -f "$pidf"; }

# start_bg <label> <command...>: background start as root, pid in $R/<label>.pid
start_bg() { lbl=$1; shift
    sudo -n sh -c 'echo $$ > "$0"; exec "$@"' "$R/$lbl.pid" $SIGDFL "$@" > "$R/$lbl.log" 2>&1 &
    BG=$!; }

# stop_own <label> <program name>: SIGTERM our own process, wait up to 10 s, SIGKILL if needed
stop_own() { p=$(cat "$R/$1.pid" 2>/dev/null)
    if is_ours "$p" "$2"; then
        echo "   stopping $2 pid $p (SIGTERM; started by this demo)"
        sudo -n kill -TERM $p; k=0
        while is_ours "$p" "$2" && [ $k -lt 10 ]; do sleep 1; k=$((k + 1)); done
        is_ours "$p" "$2" && { echo "   still alive after 10 s: SIGKILL $p"; sudo -n kill -KILL $p; sleep 1; }
    fi
    rm -f "$R/$1.pid"; }

clean_shm() { for f in /dev/shmem/irqf.demo*; do [ -e "$f" ] && sudo -n rm -f "$f"; done; }

# the line must be free: stop the demo's own service if it holds it, refuse otherwise
need_line() {
    if svc_running; then
        echo "   the demo service holds vector $VEC (attached EXCLUSIVE); stopping it first"
        svc_stop
    fi
    o=$(owners)
    if [ "$o" != "0" ]; then
        echo "   BLOCKED: vector $VEC (0x99) is attached by a process this demo did not start:"
        sudo -n pidin irqs | grep -B3 "0x99"
        echo "   (the demo never stops processes it did not start)"
        return 2
    fi
    return 0; }

svc_stop() {
    if [ -f $R/service.pid ]; then
        stop_own service irqf-supervisor
        echo "   service log (complete):"; sed 's/^/   | /' $R/service.log
        histlog service $R/service.log
    fi
    sudo -n rm -f /dev/shmem/irqf.demo /dev/shmem/irqf.demo.tele /dev/shmem/irqf.demo_sup; }

preflight() {
    echo "IRQ-Fence terminal demo, session $SESSION"
    echo "target: $(uname -a)"
    pidin info | head -1
    if ! sudo -n true 2>/dev/null; then
        echo "BLOCKED: passwordless 'sudo -n' is required (interrupt attach and physical memory need root)"; return 2
    fi
    echo "build-29 binaries in $D:"
    for b in devc-irqf devc-irqf-test irqf-guard irqf-supervisor irqf-test-core pl011-peek; do
        if [ -x $D/$b ]; then echo "   $(sha256sum $D/$b | cut -c1-16)...  $b"; else echo "   MISSING  $b"; fi
    done
    if [ -x $T/irqf-tele ]; then echo "   viewer: $T/irqf-tele"; else echo "   viewer MISSING: $T/irqf-tele (options 4, 5 and 7 need it; build with adapters/rpi4_pl011/demo/build_demo_tools.sh)"; fi
    echo "console UART (vector 0x7d, never touched): $(console_line)"
    if [ -x $T/irqf-sigdfl ]; then SIGDFL=$T/irqf-sigdfl; echo "   launcher: $SIGDFL (default SIGHUP/SIGTERM/SIGINT for every process the demo starts)"
    else echo "   launcher MISSING: $T/irqf-sigdfl (build with adapters/rpi4_pl011/demo/build_demo_tools.sh); options 6 and 9 need it"; fi
    echo "vector $VEC (0x99) owners now: $(owners)$(svc_running && echo '  (the demo service)')"
    return 0; }

tele() { sudo -n $T/irqf-tele "$@"; }

# ------------------------------------------------------------------ options
opt1() {
    say "1. Start IRQ-Fence service and guard (supervisor -> guard -> devc-irqf, UART2 internal loopback)"
    need $D/irqf-supervisor $D/irqf-guard $D/devc-irqf || { res 1 2 "missing binary"; return 2; }
    if svc_running; then
        echo "   already running (supervisor pid $(svc_pid)):"
        sudo -n $D/irqf-supervisor -q -n $SUPSHM
        res 1 0 "service already running; nothing started"; return 0
    fi
    rm -f $R/service.pid
    need_line || { res 1 2 "vector $VEC not available"; return 2; }
    archive $V/service.rec
    echo "   legitimate traffic: the driver's generator injects 8 bytes every 50 ms into the loopback (real RX interrupts)"
    echo "\$ sudo $D/irqf-supervisor -n $SUPSHM -w 1000 -- $D/irqf-guard -w 1000 -r 5 -n $SVC -m $V/service.rec -- $D/devc-irqf $B -g 8 -d 3600 -n $SVC -m $V/service.rec"
    start_bg service $D/irqf-supervisor -n $SUPSHM -w 1000 -- $D/irqf-guard -w 1000 -r 5 -n $SVC -m $V/service.rec -- \
          $D/devc-irqf $B -g 8 -d 3600 -n $SVC -m $V/service.rec
    sleep 3
    echo "   startup output so far:"; sed 's/^/   | /' $R/service.log
    echo "   supervisor status region:"; sudo -n $D/irqf-supervisor -q -n $SUPSHM; q=$?
    echo "   interrupt ownership:"; sudo -n pidin irqs | grep -E "0x99|0x7d"
    st=$(sudo -n $D/irqf-supervisor -q -n $SUPSHM 2>/dev/null | sed -n 's/.*state=\([A-Z_]*\).*/\1/p')
    if [ $q -eq 0 ] && [ "$st" = "RUNNING" ] && [ "$(owners)" = "1" ] && grep -q "self-test ok" $R/service.log; then
        res 1 0 "service RUNNING (supervisor pid $(svc_pid)); stays up until option 0, a line-using option, or 3600 s"
    else
        res 1 1 "service did not reach RUNNING with vector $VEC attached (state=$st)"; return 1
    fi; }

opt2() {
    say "2. Normal UART internal-loopback test (no fault; real PL011 RX/TX interrupts)"
    need $D/devc-irqf || { res 2 2 "missing binary"; return 2; }
    need_line || { res 2 2 "vector $VEC not available"; return 2; }
    clean_shm; archive $V/loop.rec; archive $V/pty.rec
    echo "-- 2a: driver traffic generator, 32 bytes every 50 ms for 5 s"
    run loop_gen 20 $D/devc-irqf $B -g 32 -d 5 -n /irqf.demo_loop -m $V/loop.rec
    a=$RC; fl=$(grep 'final state' $R/loop_gen.log)
    rx=$(echo "$fl" | sed -n 's/.*rx_bytes=\([0-9]*\).*/\1/p'); q=$(echo "$fl" | sed -n 's/.* quarantines=\([0-9]*\).*/\1/p')
    u=$(echo "$fl" | sed -n 's/.*u1_viol=\([0-9]*\).*/\1/p')
    echo "   check: exit 0, quarantines=0, u1_viol=0, rx_bytes>0 -> rc=$a quarantines=$q u1_viol=$u rx_bytes=$rx"
    echo "   (tx_bytes can exceed rx_bytes by the last 32-byte burst still in flight when the run stops)"
    ok_a=1; [ "$a" = 0 ] && [ "$q" = 0 ] && [ "$u" = 0 ] && [ -n "$rx" ] && [ "$rx" -gt 0 ] && ok_a=0
    echo; echo "-- 2b: 4096-byte round trip through the tty (/dev/ttypN of devc-pty) -> UART2 loopback -> back, compared with cmp"
    awk 'BEGIN{for(i=0;i<4096;i++){printf "%c",(i%64==63)?10:33+(i*7)%94}}' > $R/loop_in.bin
    rm -f $R/pty.name
    echo "\$ sudo $D/devc-irqf $B -d 30 -P $R/pty.name -n /irqf.demo_pty -m $V/pty.rec"
    start_bg loop_pty $D/devc-irqf $B -d 30 -P $R/pty.name -n /irqf.demo_pty -m $V/pty.rec; P=$BG
    k=0; while [ ! -s $R/pty.name ] && [ $k -lt 5 ]; do sleep 1; k=$((k + 1)); done
    TTY=$(cat $R/pty.name 2>/dev/null); ok_b=1
    if [ -n "$TTY" ]; then
        echo "   tty: $TTY"
        sudo -n sh -c "head -c 4096 $TTY > $R/loop_out.bin" & RD=$!
        sleep 1; sudo -n sh -c "cat $R/loop_in.bin > $TTY"
        k=0; while kill -0 $RD 2>/dev/null && [ $k -lt 15 ]; do sleep 1; k=$((k + 1)); done
        if kill -0 $RD 2>/dev/null; then echo "   TIMEOUT: reader still waiting after 15 s"; sudo -n kill $RD 2>/dev/null
        elif cmp $R/loop_in.bin $R/loop_out.bin; then echo "   4096 bytes IDENTICAL after the round trip"; ok_b=0
        else echo "   MISMATCH: received $(wc -c < $R/loop_out.bin) bytes"; fi
    else
        echo "   no tty name was written by the driver"
    fi
    stop_own loop_pty devc-irqf; wait $P; prc=$?
    echo "   driver output (complete):"; sed 's/^/   | /' $R/loop_pty.log; echo "   [driver exit $prc]"
    [ $prc -ne 0 ] && ok_b=1
    clean_shm
    if [ $ok_a -eq 0 ] && [ $ok_b -eq 0 ]; then res 2 0 "generator traffic clean and 4096-byte tty round trip identical"
    else res 2 1 "2a=$([ $ok_a -eq 0 ] && echo ok || echo FAIL) 2b=$([ $ok_b -eq 0 ] && echo ok || echo FAIL)"; return 1; fi; }

opt3() {
    say "3. Controlled SYNTHETIC event storm"
    echo "   WHAT THIS IS: the IRQF_TEST build (devc-irqf-test -x) enables the PL011 TX interrupt and never clears"
    echo "   the interrupt causes. The PL011 then really asserts its level interrupt on vector $VEC again and again,"
    echo "   so the kernel delivers REAL interrupts, but the fault itself is INJECTED in software."
    echo "   It is NOT a physical/external interrupt storm (no wiring, no electrical fault, internal loopback only)."
    need $D/devc-irqf-test || { res 3 2 "missing binary"; return 2; }
    need_line || { res 3 2 "vector $VEC not available"; return 2; }
    clean_shm; archive $V/storm.rec
    run storm 20 $D/devc-irqf-test $B -x -d 3 -n /irqf.demo_storm -m $V/storm.rec
    histlog storm $R/storm.log
    n=$(grep -c 'trace: LATCHED' $R/storm.log); u=$(sed -n 's/.*u1_viol=\([0-9]*\).*/\1/p' $R/storm.log | tail -1)
    echo "   persisted fault record:"; [ -x $T/irqf-tele ] && tele -m $V/storm.rec
    echo "   UART2 interrupt mask after the run: $(sudo -n $D/pl011-peek $UART 38)"
    echo "   vector $VEC owners after the run: $(owners)"
    clean_shm
    if [ "$RC" = 0 ] && [ "$n" = 1 ] && [ "$u" = 0 ]; then res 3 0 "storm contained and LATCHED (see 'trace: LATCHED' line), u1_viol=0"
    else res 3 1 "expected exit 0, one LATCHED trace, u1_viol=0 (got rc=$RC latched=$n u1=$u)"; return 1; fi; }

opt4() {
    say "4. Live telemetry and token-bucket status"
    need $T/irqf-tele || { res 4 2 "viewer irqf-tele missing"; return 2; }
    echo "   source: the driver's seqlock telemetry block $SVC*.tele in shared memory, read with irqf_tele_read();"
    echo "   rates are computed from consecutive real snapshots. Bucket parameters: driver defaults tau=$TAU us, burst=$BURST."
    echo "   build 29 publishes passes and holds (a hold = an interrupt arrived with NO token and was deferred);"
    echo "   the instantaneous token count is printed by the driver itself in its event timeline (tokens=N, below)."
    if svc_running; then
        echo "-- the demo service is running: sampling it 5 x 1 s (legitimate traffic: holds should stay 0)"
        tele -n $SVC -c 5 -i 1000 -t $TAU -B $BURST; r=$?
        if [ $r -eq 0 ]; then res 4 0 "5 consistent live snapshots of the running service"; else res 4 1 "telemetry read failed (rc $r)"; return 1; fi
        return 0
    fi
    need $D/devc-irqf-test || { res 4 2 "missing binary"; return 2; }
    need_line || { res 4 2 "vector $VEC not available"; return 2; }
    echo "-- the service is not running: starting a temporary SYNTHETIC storm run (see option 3 for what that is)"
    echo "   and sampling its telemetry live every 0.2 s while the token bucket and quarantine act"
    clean_shm; archive $V/live.rec   # a LATCHED record from an earlier run would (correctly) keep the line latched
    echo "\$ sudo $D/devc-irqf-test $B -x -d 4 -n /irqf.demo_live -m $V/live.rec"
    start_bg live $D/devc-irqf-test $B -x -d 4 -n /irqf.demo_live -m $V/live.rec; P=$BG
    # sample from the moment the driver has created its telemetry object (polled every 0.05 s, at most 3 s)
    k=0; while [ ! -e /dev/shmem/irqf.demo_live.tele ] && [ $k -lt 60 ]; do sleep 0.05; k=$((k + 1)); done
    tele -n /irqf.demo_live -c 14 -i 200 -t $TAU -B $BURST; r=$?
    wait $P; prc=$?
    histlog live $R/live.log
    echo "-- token bucket as recorded by the driver in its first-episode event timeline"
    echo "   (I = interrupt pulse, S = service pass, T = token timer; DEFERRED = no token, interrupt held):"
    grep -E 'evt +[0-9]+ ' $R/live.log | head -40 | sed 's/^/   | /'
    echo "   ($(grep -cE 'evt +[0-9]+ ' $R/live.log) timeline entries in total; complete driver output: $R/live.log)"
    grep -E 'trace:|final state' $R/live.log | sed 's/^/   | /'; echo "   [driver exit $prc]"
    clean_shm
    if [ $r -eq 0 ] && [ $prc -eq 0 ] && grep -q 'tokens=' $R/live.log; then res 4 0 "live snapshots read during the run; token timeline printed by the driver"
    else res 4 1 "telemetry rc=$r driver rc=$prc"; return 1; fi; }

opt5() {
    say "5. Fault detection and quarantine status (read-only)"
    need $T/irqf-tele $D/pl011-peek || { res 5 2 "missing binary"; return 2; }
    bad=0
    if svc_running; then
        echo "-- running service: live governor state, strikes, quarantines, reason"
        tele -n $SVC -c 1 || bad=1
        echo "-- supervisor status"; sudo -n $D/irqf-supervisor -q -n $SUPSHM || bad=1
    else
        echo "-- the demo service is not running (option 1 starts it)"
    fi
    echo "-- PL011 UART2 registers, read-only (CR, IMSC = enabled sources, RIS = raw causes, MIS = masked causes, FR)"
    for o in 30 38 3c 40 18; do sudo -n $D/pl011-peek $UART $o || bad=1; done
    echo "-- interrupt ownership"; sudo -n pidin irqs | grep -E "0x99|0x7d"
    echo "-- most recent fault-injection runs of this demo (complete trace lines from their logs)"
    for l in storm live recovery_a; do
        [ -f $R/$l.log ] && { echo "   [$l] $R/$l.log"; grep -E 'trace:|final state|last_reason' $R/$l.log | sed 's/^/   | /'; }
    done
    echo "-- persisted fault records of this demo (on disk; a LATCHED record keeps the line latched across restarts)"
    found=0
    for f in $V/*.rec; do [ -e "$f" ] || continue; found=1; tele -m "$f"; done
    [ $found -eq 0 ] && echo "   no records yet (run options 3 or 6)"
    if [ $bad -eq 0 ]; then res 5 0 "status read"; else res 5 1 "a status read failed"; return 1; fi; }

opt6() {
    say "6. Recovery and fault-latching tests (synthetic faults, real driver/guard/supervisor behaviour)"
    need $D/devc-irqf $D/devc-irqf-test $D/irqf-guard $D/irqf-supervisor $D/pl011-peek $T/irqf-sigdfl || { res 6 2 "missing binary"; return 2; }
    need_line || { res 6 2 "vector $VEC not available"; return 2; }
    clean_shm; ok=0

    echo; echo "-- 6a: storm latches the line; the latch survives loss of all RAM state; operator RESET (SIGHUP) recovers"
    archive $V/recovery.rec
    run recovery_a 20 $D/devc-irqf-test $B -x -d 3 -n /irqf.demo_rec -m $V/recovery.rec
    histlog recovery_a $R/recovery_a.log
    grep -q 'trace: LATCHED' $R/recovery_a.log || { echo "   6a: storm did not latch"; ok=1; }
    echo "   deleting the shared-memory state (only the on-disk mirror record remains):"
    sudo -n rm -f /dev/shmem/irqf.demo_rec /dev/shmem/irqf.demo_rec.tele
    [ -x $T/irqf-tele ] && tele -m $V/recovery.rec
    echo "\$ sudo $D/devc-irqf $B -d 4 -n /irqf.demo_rec -m $V/recovery.rec   (release driver), SIGHUP after 1 s"
    start_bg recovery_b $D/devc-irqf $B -d 4 -n /irqf.demo_rec -m $V/recovery.rec; P=$BG
    sleep 1; p=$(cat $R/recovery_b.pid 2>/dev/null)
    is_ours "$p" devc-irqf && { echo "   operator RESET: SIGHUP to pid $p"; sudo -n kill -HUP $p; }
    wait $P; prc=$?; cat $R/recovery_b.log; echo "[exit $prc]"
    histlog recovery_b $R/recovery_b.log
    if grep -q 'state=LATCHED' $R/recovery_b.log && grep -q -- '-> ARMED' $R/recovery_b.log && [ $prc -eq 0 ]; then
        echo "   6a PASS: restarted LATCHED from the disk record, then RESET -> PROBING -> ARMED"
    else echo "   6a FAIL"; ok=1; fi
    [ -x $T/irqf-tele ] && { echo "   record after the RESET:"; tele -m $V/recovery.rec; }

    echo; echo "-- 6b: guard counts driver crashes in phase SERVICE as DEVICE evidence; 3 -> LATCHED (synthetic SIGSEGV, -K 3)"
    clean_shm; archive $V/crash.rec
    run recovery_c 30 $D/irqf-guard -r 6 -n /irqf.demo_crash -m $V/crash.rec -- $D/devc-irqf-test $B -K 3 -d 1 -n /irqf.demo_crash -m $V/crash.rec
    histlog recovery_c $R/recovery_c.log
    im=$(sudo -n $D/pl011-peek $UART 38); echo "   UART2 IMSC after the crashes: $im"
    if grep -q 'crashes = 3 -> LATCHED' $R/recovery_c.log && [ "$RC" = 0 ] && echo "$im" | grep -q '= 0x00000000'; then
        echo "   6b PASS: 3 device-evidence crashes -> LATCHED, UART sources left off"
    else echo "   6b FAIL"; ok=1; fi
    [ -x $T/irqf-tele ] && tele -m $V/crash.rec

    echo; echo "-- 6c: supervisor recovers from a killed guard (process evidence; device record untouched)"
    clean_shm; archive $V/sv.rec
    echo "\$ sudo $D/irqf-supervisor -n /irqf.demo_sv -w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.demo_svd -m $V/sv.rec -- $D/devc-irqf $B -g 8 -d 60 -n /irqf.demo_svd -m $V/sv.rec"
    start_bg recovery_d $D/irqf-supervisor -n /irqf.demo_sv -w 1000 -- $D/irqf-guard -w 1000 -r 5 -n /irqf.demo_svd -m $V/sv.rec -- \
          $D/devc-irqf $B -g 8 -d 60 -n /irqf.demo_svd -m $V/sv.rec; P=$BG
    sleep 2
    gp=$(sudo -n $D/irqf-supervisor -q -n /irqf.demo_sv | sed -n 's/.* guard_pid=\([0-9]*\).*/\1/p')
    if is_ours "$gp" irqf-guard; then echo "   SIGKILL to the guard pid $gp (started by this demo)"; sudo -n kill -KILL $gp; fi
    sleep 4; echo "   status after recovery:"; sudo -n $D/irqf-supervisor -q -n /irqf.demo_sv
    stop_own recovery_d irqf-supervisor; wait $P; prc=$?
    cat $R/recovery_d.log; echo "[supervisor exit $prc]"
    histlog recovery_d $R/recovery_d.log
    if grep -q 'guard_failures=1 guard_hangs=0 orphan_stops=1' $R/recovery_d.log && grep -q 'start #2' $R/recovery_d.log && [ $prc -eq 0 ]; then
        echo "   6c PASS: guard killed -> orphaned driver stopped -> guard restarted (start #2) -> orderly stop"
    else echo "   6c FAIL"; ok=1; fi
    clean_shm
    echo "   vector $VEC owners after option 6: $(owners)"
    if [ $ok -eq 0 ]; then res 6 0 "6a, 6b and 6c passed"; else res 6 1 "see the FAIL lines above"; return 1; fi; }

opt7() {
    say "7. Persistent fault-history records"
    need $T/irqf-tele || { res 7 2 "viewer irqf-tele missing"; return 2; }
    echo "   Each record (32 bytes, CRC-16, written with tmp+fsync+rename) holds the CURRENT latch state of one line:"
    echo "   latched flag, reason, strikes, crashes and a save sequence number. It is not an event log; the demo keeps"
    echo "   every earlier record in $H instead of overwriting it, and appends the real transition lines of each run"
    echo "   to $V/history.log."
    n=0
    echo "-- current records ($V)"
    for f in $V/*.rec; do [ -e "$f" ] || continue; n=$((n + 1)); tele -m "$f"; done
    echo "-- earlier records ($H)"
    for f in $H/*.rec; do [ -e "$f" ] || continue; n=$((n + 1)); tele -m "$f"; done
    echo "-- transition log ($V/history.log, last 40 lines of $(wc -l < $V/history.log 2>/dev/null || echo 0))"
    [ -f $V/history.log ] && tail -n 40 $V/history.log | sed 's/^/   | /'
    if [ $n -gt 0 ]; then res 7 0 "$n records decoded"; else res 7 0 "no records yet (run option 3 or 6 first)"; fi; }

opt8() {
    say "8. Complete demonstration (1 -> 4 -> 5 -> 2 -> 3 -> 4 -> 6 -> 7)"
    S=""
    for step8 in 1 4 5 2 3 4 6 7; do     # unique name: the options use their own loop variables
        opt$step8; S="$S $step8:$?"
    done
    svc_stop >/dev/null 2>&1
    echo; echo "complete demonstration results (option:rc):$S"
    case "$S" in *:1*|*:2*) res 8 1 "at least one step did not pass"; return 1;; esac
    res 8 0 "all steps passed"; }

opt9() {
    say "9. Regression test suite (unit tests on the target + RC1 hardware regression on UART2)"
    need $D/irqf-test-core $T/irqf-sigdfl || { res 9 2 "missing binary"; return 2; }
    [ -f $SRC/adapters/rpi4_pl011/tests/hw/regression_rc1.sh ] || { echo "   BLOCKED: $SRC/adapters/rpi4_pl011/tests/hw/regression_rc1.sh not found"; res 9 2 "regression script missing"; return 2; }
    need_line || { res 9 2 "vector $VEC not available"; return 2; }
    echo "-- 9a: $D/irqf-test-core (portable core, ledger store, supervisor policy; complete output)"
    $D/irqf-test-core > $R/reg_core.log 2>&1; c=$?
    cat $R/reg_core.log; echo "[exit $c]"
    echo; echo "-- 9b: adapters/rpi4_pl011/tests/hw/regression_rc1.sh (about 3 minutes; complete output)"
    echo "   (run through $T/irqf-sigdfl so its S2 operator RESET works even when this shell ignores SIGHUP)"
    ( cd $SRC && $T/irqf-sigdfl sh adapters/rpi4_pl011/tests/hw/regression_rc1.sh ) > $R/reg_hw.log 2>&1; h=$?
    cat $R/reg_hw.log; echo "[exit $h]"
    echo; echo "-- automatic checks on the output above:"
    f=0
    # chk: grep -e, because patterns such as '-> ARMED' start with a dash
    chk() { if grep -qE -e "$2" "$3"; then echo "   ok    $1"; else echo "   FAIL  $1  (pattern: $2)"; f=1; fi; }
    chk "unit tests: 0 failed"                   '[0-9]+ passed, 0 failed' $R/reg_core.log
    chk "T1 on target: 0 failed"                 '[0-9]+ passed, 0 failed' $R/reg_hw.log
    chk "S1 storms latched (3 trials)"           '\[trial 3\].*trace: LATCHED' $R/reg_hw.log
    chk "S2 latch survives restart, RESET"       '-> ARMED' $R/reg_hw.log
    chk "S3 guard: 3 crashes -> LATCHED"         'crashes = 3 -> LATCHED' $R/reg_hw.log
    chk "S4 corrupt record -> LATCHED"           'CORRUPT' $R/reg_hw.log
    chk "C1 client data path bulk identical"     'BULK_IDENTICAL' $R/reg_hw.log
    chk "line released at the end"               '0x99 owners at end: 0' $R/reg_hw.log
    chk "no stray test processes"                'stray test processes: 0' $R/reg_hw.log
    [ $c -ne 0 ] && f=1
    if [ $f -eq 0 ]; then res 9 0 "unit tests and hardware regression checks passed"; else res 9 1 "see FAIL lines"; return 1; fi; }

opt0() {
    say "0. Exit: clean up what this demo started"
    svc_running && svc_stop
    for l in live loop_pty recovery_b; do [ -f $R/$l.pid ] && stop_own $l devc-irqf; done
    [ -f $R/recovery_d.pid ] && stop_own recovery_d irqf-supervisor
    clean_shm
    echo "   removed demo shared memory /dev/shmem/irqf.demo*; kept logs ($R) and fault records ($V)"
    echo "   vector $VEC owners: $(owners); console: $(console_line)"
    res 0 0 "clean"; }

# ------------------------------------------------------------------ main
mkdir -p $R $V $H || { echo "cannot create $R / $V"; exit 2; }
# IRQF_DEMO_LIB=1 with '.': define the helpers only (used by adapters/rpi4_pl011/tests/hw/irqf_demo_validation.sh
# to exercise the timeout handler of run() on a real driver process)
if [ "${IRQF_DEMO_LIB:-0}" = 1 ]; then SESSION=lib; return 0 2>/dev/null; fi
SESSION=$(( $(cat $V/.session 2>/dev/null || echo 0) + 1 )); echo $SESSION > $V/.session
trap 'echo; echo "interrupted: cleaning up"; opt0; exit 130' INT TERM HUP

preflight; pf=$?
[ $pf -ne 0 ] && exit $pf

if [ $# -gt 0 ]; then
    case "$1" in
        [0-9]) opt$1; exit $? ;;
        *) echo "usage: $0 [0-9]"; exit 2 ;;
    esac
fi

while :; do
    echo
    echo "================ IRQ-Fence RC2 (build 29) terminal demo ================"
    echo " service: $(svc_running && echo "RUNNING (supervisor pid $(svc_pid))" || echo stopped)   vector $VEC owners: $(owners)"
    echo " 1. Start IRQ-Fence service and guard"
    echo " 2. Run normal UART internal-loopback test"
    echo " 3. Inject a controlled synthetic event storm"
    echo " 4. Display live telemetry and token-bucket status"
    echo " 5. Display fault detection and quarantine status"
    echo " 6. Execute recovery and fault-latching tests"
    echo " 7. Display persistent fault-history records"
    echo " 8. Run the complete demonstration"
    echo " 9. Run the regression test suite"
    echo " 0. Exit"
    printf "choice: "
    read c || { opt0; exit 0; }
    case "$c" in
        [1-9]) opt$c ;;
        0) opt0; exit 0 ;;
        *) echo "unknown choice: $c" ;;
    esac
done
