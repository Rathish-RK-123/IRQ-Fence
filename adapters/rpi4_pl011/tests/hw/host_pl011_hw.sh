#!/bin/sh
# host_pl011_hw.sh - the GENERIC QNX host (fw/qnx/irqf_host.c) governing the
# real PL011 through the Raspberry Pi 4 reference adapter.
# Run as qnxuser (passwordless sudo -n) from the source root after
#   sh adapters/rpi4_pl011/build/build_rpi4.sh
# Uses ONLY: PL011 UART2 (0xfe201400, vector 153) in INTERNAL LOOPBACK, its own
# shm objects (/irqf.hp*), its own records (/tmp/irqf_hp*.rec) and processes it
# starts itself (stopped by their own pids). Never the console (0x7d).
#   [RHI] real hardware interrupt   [SFI] synthetic fault injection (stuck TX cause)
O=${IRQF_RPI4_OUT:-out/rpi4}
P=$O/pl011-peek
B="-b fe201400 -i 153"
hdr() { echo; echo "########## $*"; }
clean() { sudo -n rm -f /dev/shmem/irqf.hp* /tmp/irqf_hp*.rec; }
run() { # label, then the command; prints rc and the full output
  l=$1; shift
  sudo -n "$@" > /tmp/hp_out.txt 2>&1; rc=$?
  echo "[$l] rc=$rc"; sed "s/^/[$l] /" /tmp/hp_out.txt
}
echo "# $(uname -a)"; date -u
echo "0x99 owners at start: $(sudo -n pidin irqs | grep -c 0x99)"; sudo -n pidin irqs | grep 0x7d
clean

hdr "G0 [QTS] refusals: no base/vector default, UART0, -x without -L / release build"
run g0a $O/irqf-host-pl011 -n /irqf.hp0 -m /tmp/irqf_hp0.rec
run g0b $O/irqf-host-pl011 -b fe201000 -i 153 -n /irqf.hp0 -m /tmp/irqf_hp0.rec
run g0c $O/irqf-host-pl011-test $B -x -n /irqf.hp0 -m /tmp/irqf_hp0.rec
run g0d $O/irqf-host-pl011 $B -L -x -n /irqf.hp0 -m /tmp/irqf_hp0.rec

hdr "G1 [RHI] generic host attaches 153 exclusively, loopback self-test, idle 3 s, stops"
sudo -n $O/irqf-host-pl011 $B -L -d 3 -n /irqf.hp1 -m /tmp/irqf_hp1.rec > /tmp/hp1.txt 2>&1 & X=$!
sleep 1; echo "attached: $(sudo -n pidin irqs | grep 0x99)"
wait $X; echo "rc=$?"; cat /tmp/hp1.txt
echo "after stop 0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)   IMSC=$(sudo -n $P fe201400 38)"

hdr "G2 [SFI on RHI] stuck TX cause: generic FSM quarantines, backs off, probes, LATCHES (3 trials)"
for t in 1 2 3; do
  sudo -n rm -f /dev/shmem/irqf.hp2 /tmp/irqf_hp2.rec
  run "trial $t" $O/irqf-host-pl011-test $B -L -x -d 3 -n /irqf.hp2 -m /tmp/irqf_hp2.rec
  echo "[trial $t] IMSC after: $(sudo -n $P fe201400 38)"
done

hdr "G3 [SFI] LATCHED survives restart (record), then operator RESET (SIGHUP, parent ignores HUP)"
( trap "" HUP; exec sudo -n sh -c "echo \$\$ > /tmp/hp3.pid; exec $O/irqf-host-pl011 $B -L -d 3 -n /irqf.hp2 -m /tmp/irqf_hp2.rec" ) > /tmp/hp3.txt 2>&1 &
sleep 1; sudo -n kill -HUP $(cat /tmp/hp3.pid); sleep 3
cat /tmp/hp3.txt

hdr "G4 [RHI] ownership: a line owned by another driver is refused, never taken over"
sudo -n $O/devc-irqf $B -L -d 4 -n /irqf.hp4 -m /tmp/irqf_hp4.rec > /tmp/hp4.txt 2>&1 & X=$!
sleep 1; echo "owner: $(sudo -n pidin irqs | grep 0x99)"
run g4 $O/irqf-host-pl011 $B -L -d 1 -n /irqf.hp5 -m /tmp/irqf_hp5.rec
echo "owner still: $(sudo -n pidin irqs | grep 0x99)"
wait $X; echo "devc-irqf rc=$?"; grep final /tmp/hp4.txt
# reverse: the generic host owns the line exclusively; the legacy driver is refused
sudo -n $O/irqf-host-pl011 $B -L -d 3 -n /irqf.hp5 -m /tmp/irqf_hp5.rec > /tmp/hp5.txt 2>&1 & X=$!
sleep 1
run g4r $O/devc-irqf $B -L -d 1 -n /irqf.hp4 -m /tmp/irqf_hp4.rec
wait $X; echo "generic host rc=$?"; grep final /tmp/hp5.txt

hdr END
clean
echo "0x99 owners at end: $(sudo -n pidin irqs | grep -c 0x99)"; sudo -n pidin irqs | grep 0x7d
echo "stray: $(sudo -n pidin ar | grep -E 'irqf-host|devc-irqf' | grep -v grep | wc -l)"
