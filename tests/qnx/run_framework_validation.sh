#!/bin/sh
# run_framework_validation.sh - build and validate the GENERIC IRQ-Fence
# framework on a QNX 8.0 target with NO hardware: every interrupt here is
# SIMULATED (mock device + synthetic line). Nothing hardware-specific is
# built or touched; no interrupt vector is attached.
# Run as a user with passwordless sudo -n, from the source root:
#   sh tests/qnx/run_framework_validation.sh
# Uses only: ./out, shm objects /irqf.fwv*, records under /tmp/irqf_fwv*,
# the name /dev/name/local/irqf/fwv.<pid>, processes it starts (own pids).
B=$PWD/out/fw
S=irqf/fwv.$$
SD=/tmp/irqf_fwv_state.$$
hdr() { echo; echo "########## $*"; }
clean() { rm -f /dev/shmem/irqf.fwv* /tmp/irqf_fwv*.rec 2>/dev/null; }
echo "# $(uname -a)"; date -u
clean

hdr "B1 portable core: strict ISO C11, no QNX headers, include audit, tests"
sh build/build_portable.sh 2>&1 | grep -v '^+ cc'; echo "rc=$?"
hdr "B2 generic QNX framework build (-Werror), PL011-symbol check"
sh build/build_framework.sh > /tmp/fwv_build.txt 2>&1; echo "rc=$?"
grep -E 'error|independ|PL011 /|NOT_INDEPENDENT' /tmp/fwv_build.txt | grep -v -- '-Werror'
ls $B | grep -v '\.o$' | tr '\n' ' '; echo

hdr "T1 portable framework tests (QNX build of the same sources)"
$B/irqf-test-fw | tail -1
hdr "T2 capability report and requirement checks"
$B/irqf-caps -r synth; echo "rc=$? (qnxuser, synth)"
$B/irqf-caps -r owned > /tmp/fwv_c.txt 2>&1; echo "rc=$? (qnxuser, owned: must fail safe)"; tail -1 /tmp/fwv_c.txt
sudo -n $B/irqf-caps -r owned | tail -1; echo "rc=$? (root, owned)"
hdr "T3 QNX integration suite (in-process services, mock drivers, child processes)"
sudo -n $B/irqf-test-qnx > /tmp/fwv_q.txt 2>&1; echo "rc=$?"; grep -v '^  \(yes\|no \)' /tmp/fwv_q.txt | grep -v -E '^IRQ-Fence QNX|compiled for|running on|cpus|compile-time'

hdr "H1 generic host + mock device: normal traffic 2 s @ 1 kHz"
$B/irqf-host-mock -n /irqf.fwv1 -m /tmp/irqf_fwv1.rec -d 2 -r 1000 -q 2>&1; echo "rc=$?"
hdr "H2 synthetic storm that never heals -> 5 strikes -> LATCHED; restart stays LATCHED"
$B/irqf-host-mock -n /irqf.fwv2 -m /tmp/irqf_fwv2.rec -d 3 -r 200 -x 300 -q 2>&1; echo "rc=$?"
$B/irqf-host-mock -n /irqf.fwv2 -m /tmp/irqf_fwv2.rec -d 1 -r 200 -q 2>&1; echo "rc=$?"
hdr "H3 operator RESET by SIGHUP while the parent ignores SIGHUP (RC2 L-50)"
( trap "" HUP; exec $B/irqf-host-mock -n /irqf.fwv2 -m /tmp/irqf_fwv2.rec -d 3 -r 500 ) > /tmp/fwv_h3.txt 2>&1 &
H=$!; sleep 1; kill -HUP $H; wait $H; echo "rc=$?"; grep -E 'state=|->' /tmp/fwv_h3.txt
$B/irqf-tele -m /tmp/irqf_fwv2.rec
hdr "H4 synthetic storm that heals after one device reset"
$B/irqf-host-mock -n /irqf.fwv3 -m /tmp/irqf_fwv3.rec -d 2 -r 200 -x 300 -H 1 -q 2>&1; echo "rc=$?"
hdr "H5 probe always fails -> LATCHED"
$B/irqf-host-mock -n /irqf.fwv4 -m /tmp/irqf_fwv4.rec -d 3 -r 200 -x 300 -H 1 -P -q 2>&1; echo "rc=$?"
hdr "H6 guard (unchanged RC2 supervisor) + host crashing in SERVICE x3 -> evidence -> LATCHED"
$B/irqf-guard -n /irqf.fwv5 -m /tmp/irqf_fwv5.rec -r 6 -w 1000 -- $B/irqf-host-mock -n /irqf.fwv5 -m /tmp/irqf_fwv5.rec -d 2 -r 500 -K 3 -q > /tmp/fwv_h6.txt 2>&1 &
G=$!; i=0; while [ $i -lt 30 ] && kill -0 $G 2>/dev/null; do sleep 1; i=$((i+1)); done
kill -0 $G 2>/dev/null && { echo "guard still running: stopping my guard $G"; kill $G; }
cat /tmp/fwv_h6.txt

hdr "D1 service daemon as a separate process; drivers and operator as other processes"
sudo -n sh -c "echo \$\$ > /tmp/fwv_svcd.pid; exec $B/irqf-svcd -s $SD -n $S -C 4:200000" > /tmp/fwv_svcd.txt 2>&1 &
sleep 1; SP=$(cat /tmp/fwv_svcd.pid)
echo "service: $(ls /dev/name/local/irqf | grep fwv)"
$B/irqf-svcctl -n $S info; echo "rc=$? (qnxuser client)"
echo "-- normal driver (notification), qnxuser"
$B/irqf-mockdrv -n $S -N nic0 -d 1500 -r 500; echo "rc=$?"
echo "-- storming driver, never heals (notification), qnxuser, kept registered"
$B/irqf-mockdrv -n $S -N disk0 -d 2500 -r 100 -x 100 -k; echo "rc=$?"
echo "-- polling driver with -W 200 whose storm heals"
$B/irqf-mockdrv -n $S -N gpio0 -d 1500 -r 100 -x 100 -H 1 -p -W 200; echo "rc=$?"
echo "-- 16 registrations in 16 threads on one connection"
$B/irqf-mockdrv -n $S -N bulk -t 16 -d 1500 -r 200 | tail -2; echo "rc=$?"
echo "-- CPU budget: 40 us per pass on cpu 1"
$B/irqf-mockdrv -n $S -N budget0 -d 500 -r 100 -B 1:40000; echo "rc=$?"
echo "-- OBSERVED driver with a storm: advisory only"
$B/irqf-mockdrv -n $S -N sensor0 -m observed -c 8 -d 800 -x 100; echo "rc=$?"
echo "-- OWNED requested from the service: refused (never takes an interrupt)"
$B/irqf-mockdrv -n $S -N owned0 -m owned -d 100; echo "rc=$? (1 expected)"
echo "-- operator view"
$B/irqf-svcctl -n $S list
$B/irqf-svcctl -n $S tele disk0
$B/irqf-svcctl -n $S recover disk0; echo "rc=$? (qnxuser, not owner: refused)"
sudo -n $B/irqf-svcctl -n $S recover disk0; echo "rc=$? (root operator; the owner has exited: nobody can probe)"
sudo -n kill -TERM $SP; sleep 1; cat /tmp/fwv_svcd.txt
echo "records: $(sudo -n ls $SD)"
sudo -n sh -c "rm -f $SD/*.rec; rmdir $SD"

hdr END
clean
echo "stray: $(sudo -n pidin ar | grep -E 'irqf-(svcd|host|mockdrv|guard|test)' | grep -v grep | wc -l)"
echo "names: $(ls /dev/name/local/irqf 2>/dev/null | grep -c fwv)   shm: $(ls /dev/shmem | grep -c irqf.fwv)"
echo "interrupts attached by this run: none (pidin irqs 0x99 owners: $(sudo -n pidin irqs | grep -c 0x99))"
