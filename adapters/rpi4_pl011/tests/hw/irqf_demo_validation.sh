#!/bin/sh
# irqf_demo_validation.sh - validates adapters/rpi4_pl011/demo/irqf-demo.sh on the Pi (QNX 8.0.0, build 29).
# Run as qnxuser from ~/irqf:   sh adapters/rpi4_pl011/tests/hw/irqf_demo_validation.sh
# Runs every menu option non-interactively, the interactive menu through stdin,
# and the error paths (already running, missing binary, no sudo, vector held by
# a process the demo did not start, timeout). Prints the complete demo output,
# every exit code and a PASS/FAIL table. It starts and stops only its own
# processes (the one non-demo driver in N3 is started here and ends by itself).
DEMO=adapters/rpi4_pl011/demo/irqf-demo.sh
D=/data/IRQ-Fence/bin; B="-b fe201400 -i 153 -L"
RES=""; NF=0
hdr() { echo; echo "####################################################################"; echo "## $*"; echo "####################################################################"; }
rec() { # rec <id> <expected rc> <actual rc> <description>
    if [ "$2" = "$3" ]; then r=PASS; else r=FAIL; NF=$((NF + 1)); fi
    RES="$RES
$r  $1  (expected rc $2, got $3)  $4"; echo ">>> $1: $r (expected rc $2, got $3)"; }

echo "# $(uname -a)"; pidin info | head -1
echo "# build-29 binaries before:"; sha256sum $D/* > /tmp/demo_bin_before.txt; cat /tmp/demo_bin_before.txt
echo "# demo script: $(sha256sum $DEMO)"
echo "# demo helpers: $(sha256sum /data/IRQ-Fence/demo/bin/irqf-tele /data/IRQ-Fence/demo/bin/irqf-sigdfl)"
echo "# SIGHUP disposition of this shell: $(trap -p 2>/dev/null | grep HUP || echo "(see the caller: nohup ignores it)")"
echo "0x99 owners at start: $(sudo -n pidin irqs | grep -c 0x99)"; sudo -n pidin irqs | grep 0x7d

for o in 1 4 5 2 3 4 5 6 7 9; do
    hdr "OPTION $o"
    sh $DEMO $o; rc=$?
    case $o in
        4) [ -n "$SEEN4" ] && id="O4b(no service)" || id="O4a(service)"; SEEN4=1 ;;
        5) [ -n "$SEEN5" ] && id="O5b(no service)" || id="O5a(service)"; SEEN5=1 ;;
        *) id="O$o" ;;
    esac
    rec "$id" 0 $rc "menu option $o"
    [ $o = 1 ] && { hdr "OPTION 1 again (already running)"; sh $DEMO 1; rec "N1(already running)" 0 $? "option 1 while the service runs: nothing started"; }
done

hdr "OPTION 8 (complete demonstration)"
sh $DEMO 8; rec O8 0 $? "complete demonstration"

hdr "OPTION 0 (exit/cleanup) with the service running"
sh $DEMO 1 > /dev/null 2>&1
sh $DEMO 0; rc=$?
rec O0 0 $rc "exit cleans up"
echo "after option 0: 0x99 owners $(sudo -n pidin irqs | grep -c 0x99), demo shm: $(ls /dev/shmem | grep -c irqf.demo)"
[ "$(sudo -n pidin irqs | grep -c 0x99)" = 0 ] && [ "$(ls /dev/shmem | grep -c irqf.demo)" = 0 ]; rec "O0-check" 0 $? "line released, demo shm removed"

hdr "INTERACTIVE MENU through stdin: choices 7, x (invalid), 0"
printf '7\nx\n0\n' | sh $DEMO > /tmp/demo_menu.txt 2>&1; rc=$?
cat /tmp/demo_menu.txt
grep -q "option 7 result: PASS" /tmp/demo_menu.txt && grep -q "unknown choice: x" /tmp/demo_menu.txt && grep -q "option 0 result: PASS" /tmp/demo_menu.txt
rec "M1(menu)" 0 $? "menu loop: option 7, invalid input rejected, exit (menu rc $rc)"

hdr "N2 missing binaries (IRQF_BIN=/nonexistent): option 3 must report BLOCKED (rc 2)"
IRQF_BIN=/nonexistent sh $DEMO 3; rec N2 2 $? "missing binary -> BLOCKED"

hdr "N3 vector 153 held by a process the demo did not start: option 3 must refuse (rc 2) and leave it running"
sudo -n sh -c 'echo $$ > /tmp/demo_n3.pid; exec '"$D"'/devc-irqf '"$B"' -d 8 -n /irqf.vn3 -m /tmp/vn3.rec' > /tmp/demo_n3.txt 2>&1 & X=$!
sleep 1
sh $DEMO 3; rc=$?
alive=$(sudo -n pidin -p $(cat /tmp/demo_n3.pid) -f n | grep -c devc-irqf)
rec N3 2 $rc "foreign owner -> BLOCKED"
[ "$alive" = 1 ]; rec "N3-untouched" 0 $? "the foreign driver was not signalled (still running)"
wait $X; echo "foreign driver exited by itself, rc $?"; sudo -n rm -f /dev/shmem/irqf.vn3 /dev/shmem/irqf.vn3.tele /tmp/vn3.rec

hdr "N4 no passwordless sudo (a 'sudo' that always fails, first in PATH): preflight must refuse (rc 2)"
mkdir -p /tmp/demo_nosudo; printf '#!/bin/sh\necho "sudo: a password is required" >&2\nexit 1\n' > /tmp/demo_nosudo/sudo; chmod 755 /tmp/demo_nosudo/sudo
PATH=/tmp/demo_nosudo:$PATH sh $DEMO 5; rec N4 2 $? "no sudo -> BLOCKED"
rm -rf /tmp/demo_nosudo

hdr "N5 timeout handler of run(): driver asked to run 30 s, demo limit 3 s -> SIGTERM to that pid, orderly exit"
( IRQF_DEMO_LIB=1; . $DEMO; run val_timeout 3 $D/devc-irqf $B -d 30 -n /irqf.demo_to -m /data/IRQ-Fence/var/demo/timeout.rec; echo "run RC=$RC"; clean_shm ) > /tmp/demo_n5.txt 2>&1
cat /tmp/demo_n5.txt
grep -q "TIMEOUT after 3 s" /tmp/demo_n5.txt && grep -q "final state=STOPPING" /tmp/demo_n5.txt && grep -q "run RC=0" /tmp/demo_n5.txt
rec N5 0 $? "timeout -> SIGTERM -> driver stopped in order (exit 0)"

hdr "N6 caller ignores SIGHUP (trap '' HUP, as under nohup): option 6 must still PASS (6a operator RESET via irqf-sigdfl)"
( trap '' HUP; sh $DEMO 6 ); rec N6 0 $? "operator RESET works although the caller ignores SIGHUP"

hdr "FINAL STATE"
sha256sum $D/* > /tmp/demo_bin_after.txt
cmp -s /tmp/demo_bin_before.txt /tmp/demo_bin_after.txt; rec "F1(build-29 binaries unchanged)" 0 $? "sha256 of /data/IRQ-Fence/bin before == after"
o=$(sudo -n pidin irqs | grep -c 0x99); [ "$o" = 0 ]; rec "F2(line released)" 0 $? "0x99 owners: $o"
c=$(sudo -n pidin irqs | grep -c 0x7d); [ "$c" = 1 ]; rec "F3(console intact)" 0 $? "0x7d still attached: $c"
s=$(sudo -n pidin -f an | grep -cE 'devc-irqf|irqf-guard|irqf-supervisor|irqf-ledgerd'); [ "$s" = 0 ]; rec "F4(no stray processes)" 0 $? "IRQ-Fence processes left: $s (root-visible pidin)"
m=$(ls /dev/shmem | grep -c irqf.demo); [ "$m" = 0 ]; rec "F5(no demo shm left)" 0 $? "demo shm objects left: $m"
sudo -n pidin irqs | grep -E '0x7d|0x99'; pidin info | head -1

echo; echo "==================== VALIDATION SUMMARY ===================="
echo "$RES"
echo "failures: $NF"
[ $NF -eq 0 ] && echo "VALIDATION: ALL PASS" || echo "VALIDATION: $NF FAILED"
exit $NF
