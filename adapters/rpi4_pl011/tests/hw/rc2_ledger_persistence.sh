#!/bin/sh
# rc2_ledger_persistence.sh - RC2 Phase 1 on the Pi: persistent CPU ledger.
# Run as qnxuser (passwordless sudo -n) from ~/irqf. Uses only its own state
# directory ($S), the ledger node /dev/irqf/ledger (no other ledgerd may run),
# processes it starts itself (stopped by pid) and, in L13, the unowned PL011
# UART2 in internal loopback. These are PROCESS restarts of irqf-ledgerd, not
# reboots: a reboot is simulated only by a different boot identity (-X, L11).
D=${IRQF_BIN:-/data/IRQ-Fence/bin}; V=/data/IRQ-Fence/var; S=$V/ledger_rc2test
B="-b fe201400 -i 153 -L"
hdr() { echo; echo "########## $*"; }
N=0
LDQ=0
ld_start() { N=$((N+1)); sudo -n sh -c "echo \$\$ > /tmp/ld.pid; exec $D/irqf-ledgerd -u 1000:1000 -s $S $*" > /tmp/ld_$N.txt 2>&1 &
             sleep 1; echo "--- ledgerd start #$N (pid $(cat /tmp/ld.pid)) $*"; [ $LDQ -eq 1 ] || cat /tmp/ld_$N.txt; }
ld_stop()  { sudo -n kill -TERM $(cat /tmp/ld.pid); sleep 1
             echo "--- ledgerd #$N stopped; alive: $(kill -0 $(cat /tmp/ld.pid) 2>/dev/null && echo yes || echo no)"; }
table() { sudo -n cat /dev/irqf/ledger | grep -E 'cpu1|id='; }
slots() { sudo -n ls -l $S; }
grep_ld() { echo "(log of start #$N:)"; grep "$@" /tmp/ld_$N.txt; }
# long-lived client: admits on fd 3; on go1 opens fd 4 and admits again (adoption
# by the same pid); on go2 closes fd 4 (release); then idles until killed.
cat > /tmp/lclient.sh <<'EOF'
n=$1; shift; line="$*"
exec 3<>/dev/irqf/ledger; echo $$ > /tmp/$n.pid
echo "$line" >&3; echo "admit rc=$?" > /tmp/$n.st
while [ ! -f /tmp/$n.go1 ]; do sleep 1; done
exec 4<>/dev/irqf/ledger; echo "$line" >&4; echo "re-admit rc=$?" >> /tmp/$n.st; cat <&4 > /tmp/$n.adopt
while [ ! -f /tmp/$n.go2 ]; do sleep 1; done
exec 4>&- ; echo "fd4 closed" >> /tmp/$n.st
exec sleep 600
EOF
client() { rm -f /tmp/$1.go1 /tmp/$1.go2 /tmp/$1.st /tmp/$1.adopt; sudo -n sh /tmp/lclient.sh "$@" > /dev/null 2>&1 & sleep 1
           echo "client $1 pid $(cat /tmp/$1.pid): $(cat /tmp/$1.st)"; }
killc() { sudo -n kill -TERM $(cat /tmp/$1.pid) 2>/dev/null; sleep 1; }

echo "# $(uname -a)"; date -u; sha256sum $D/irqf-ledgerd
echo "other ledgerd running: $(sudo -n pidin -f an | grep -c irqf-ledgerd)"
command -v dd >/dev/null && echo "dd available" || echo "dd MISSING"
sudo -n rm -f $S/ledger.A $S/ledger.B $S/ledger.A.tmp $S/ledger.B.tmp; sudo -n rmdir $S 2>/dev/null

hdr "L1 clean start: no state -> both slots ABSENT, initial record written"
ld_start; slots

hdr "L2 admit + save (client c1, cpu1 class A, 160000 ppm of 200000)"
client c1 admit 1 A 40000 250000 250000
table; slots

hdr "L3 ledgerd restart -> c1 restored as ORPHAN with its pid"
ld_stop; ld_start; table

hdr "L4 no double admission: another process asks for the same load -> refused (cap)"
sudo -n sh -c 'exec 3<>/dev/irqf/ledger; echo "admit 1 A 40000 250000 250000" >&3; echo "other process admit rc=$?"; cat <&3 | head -1'

hdr "L5 owner re-claims (same pid, new descriptor) -> adopted, not counted twice"
touch /tmp/c1.go1; sleep 3; cat /tmp/c1.st; echo "reply: $(head -1 /tmp/c1.adopt)"; table

hdr "L6 release (owner closes the descriptor) -> released, persisted, NOT restored"
touch /tmp/c1.go2; sleep 3; cat /tmp/c1.st; table
ld_stop; ld_start; table; killc c1

hdr "L7 stale owner: c2 admitted, ledgerd stopped, c2 exits, ledgerd started -> dropped"
client c2 admit 1 B 20000 250000 500000
ld_stop; killc c2; echo "c2 alive: $(kill -0 $(cat /tmp/c2.pid) 2>/dev/null && echo yes || echo no)"
ld_start; table

hdr "L7b orphan sweep: c3 restored as orphan, then c3 exits -> released within ~1 s"
client c3 admit 1 C 10000 100000 400000
ld_stop; ld_start; table; killc c3; sleep 2
grep -E 'released orphan' /tmp/ld_$N.txt; table

hdr "L8 repeated restart x5 with a live owner (c4): restored every time, load constant"
client c4 admit 1 A 20000 250000 250000
LDQ=1; for k in 1 2 3 4 5; do ld_stop; ld_start; grep_ld -E 'state |restored'; echo "[restart $k] $(table | grep cpu1)"; done; LDQ=0
slots

hdr "L9 corrupt newest slot (1 byte flipped) -> rejected (CRC), older slot used"
ld_stop
NEW=$(sudo -n ls -t $S | grep -v tmp | head -1); echo "newest slot: $NEW"
printf '\125' | sudo -n dd of=$S/$NEW bs=1 seek=300 conv=notrunc 2>/dev/null
ld_start; grep_ld -E 'state |restored|EMPTY'; table

hdr "L12 sequence recovery: the next save overwrites the corrupt slot with a higher seq"
ld_stop; ld_start; grep_ld -E 'state '

hdr "L10 both slots truncated -> SHORT/SHORT, starts EMPTY (fail-safe), then recovers"
ld_stop
for s in ledger.A ledger.B; do sudo -n dd if=$S/$s of=/tmp/trunc.bin bs=700 count=1 2>/dev/null; sudo -n cp /tmp/trunc.bin $S/$s; done
slots
ld_start; grep_ld -E 'state |EMPTY|restored'; table
ld_stop; ld_start; grep_ld -E 'state |restored'

hdr "L11 different boot identity (-X, reboot simulation only) -> nothing restored"
ld_stop; ld_start -X 12345; grep_ld -E 'state |another boot|restored'; table
killc c4

echo "UART2 before L13: $(sudo -n $D/pl011-peek fe201400 18)"
hdr "L13 real client: devc-irqf admits through -l, ledgerd restarted under it, driver exits -> swept"
ld_stop; ld_start
sudo -n rm -f /dev/shmem/irqf.rl* $V/irqf_rl.rec
sudo -n sh -c "echo \$\$ > /tmp/dl.pid; exec $D/devc-irqf $B -g 8 -d 6 -C 1 -l /dev/irqf/ledger -n /irqf.rl -m $V/irqf_rl.rec" > /tmp/dl.txt 2>&1 & X=$!
sleep 2; echo "driver pid $(cat /tmp/dl.pid)"; table
ld_stop; ld_start; grep_ld -E 'restored'; table
wait $X; echo "driver rc=$?"; grep -E 'ledger|final' /tmp/dl.txt; sleep 2
grep -E 'released orphan' /tmp/ld_$N.txt; table
sudo -n rm -f /dev/shmem/irqf.rl* $V/irqf_rl.rec

hdr "END"
ld_stop
echo "stray: $(sudo -n pidin -f an | grep -cE 'irqf-ledgerd|devc-irqf|lclient')"; echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)"
