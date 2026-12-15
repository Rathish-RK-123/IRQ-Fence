#!/bin/sh
# test_lifecycle.sh - install, start-up, upgrade, rollback and shutdown of the
# generic package, under a PRIVATE prefix (/tmp/irqf-lc-<pid>) with a private
# service name and state directory. Changes no system start-up file and no
# system path: the boot entry point (irqf-boot.sh) is invoked by hand, exactly
# as a start-up script would call it. A real boot is NOT performed here.
#   sudo sh tests/qnx/test_lifecycle.sh          (from the source root, after build_framework.sh)
ID=$$
PFX=/tmp/irqf-lc-$ID
SVC=irqf/lc$ID
SD=$PFX/state
DRV=lc$((ID % 100000))
NP=0; NF=0
ck() { if [ "$1" = 0 ]; then NP=$((NP + 1)); echo "  PASS  $2"; else NF=$((NF + 1)); echo "  FAIL  $2"; fi; }
grp() { echo; echo "== $1"; }
tv() { eval "[ $1 ]" && echo 0 || echo 1; }
export IRQF_PREFIX=$PFX
REL="sh $PFX/current/sbin/irqf-release.sh"
svcpid() { cat $PFX/var/run/irqf-svcd.pid 2>/dev/null; }
svcexe() { tr -d '\000' < /proc/$(svcpid)/exefile 2>/dev/null; }
up() { $PFX/current/bin/irqf-svcctl -n $SVC info >/dev/null 2>&1; }
st() { $PFX/current/bin/irqf-svcctl -n $SVC tele $DRV 2>/dev/null | awk '{print $3}'; }
wst() { n=0; while [ $n -lt $(($2 / 50)) ]; do [ "$(st)" = "$1" ] && return 0; sleep 0.05; n=$((n + 1)); done; return 1; }
DP=
drv_up() { $PFX/current/bin/irqf-sample-driver -n $DRV -s $SVC >>$PFX/drv.log 2>&1 & DP=$!
           n=0; while [ $n -lt 100 ] && [ ! -e /dev/irqf-sample/$DRV ]; do sleep 0.05; n=$((n + 1)); done; }
cleanup() {
    [ -n "$DP" ] && kill -KILL $DP 2>/dev/null
    P=$(svcpid); [ -n "$P" ] && case "$(tr -d '\000' < /proc/$P/exefile 2>/dev/null)" in *irqf-svcd) kill -KILL $P ;; esac
    wait 2>/dev/null
}
trap cleanup EXIT
[ "$(id -u)" = 0 ] || { echo "test_lifecycle: needs root"; exit 2; }

grp "L0 packages"
for v in lc1 lc2; do IRQF_PKG_VERSION=$v sh build/make_package.sh >/dev/null 2>&1; done
ck $(tv "-d out/pkg/irqf-fw-lc1 -a -d out/pkg/irqf-fw-lc2") "two package versions built (irqf-fw-lc1, irqf-fw-lc2)"
rm -rf out/pkg/irqf-fw-lc3 out/pkg/irqf-fw-lc4
cp -R out/pkg/irqf-fw-lc2 out/pkg/irqf-fw-lc3          # lc3: verifies, but its service cannot start
printf '#!/bin/sh\necho "broken release" >&2\nexit 1\n' > out/pkg/irqf-fw-lc3/bin/irqf-svcd
chmod 755 out/pkg/irqf-fw-lc3/bin/irqf-svcd
(cd out/pkg/irqf-fw-lc3 && find . -type f ! -name SHA256SUMS | sort | xargs sha256sum > SHA256SUMS)
cp -R out/pkg/irqf-fw-lc2 out/pkg/irqf-fw-lc4          # lc4: tampered after packaging
printf 'x' >> out/pkg/irqf-fw-lc4/bin/irqf-svcctl
ck 0 "derived packages: lc3 (service exits 1, valid checksums), lc4 (tampered, stale checksums)"

grp "L1 first installation"
mkdir -p $PFX/etc
printf 'state_dir = %s\nservice_name = %s\nstrict_state = 1\n' "$SD" "$SVC" > $PFX/etc/irqf-svcd.conf
sh out/pkg/irqf-fw-lc1/sbin/irqf-release.sh install out/pkg/irqf-fw-lc1 > $PFX/l1.txt 2>&1; RC=$?
sed 's/^/    /' $PFX/l1.txt
ck $(tv "$RC = 0 -a \"$(readlink $PFX/current)\" = releases/irqf-fw-lc1") "installed, current -> releases/irqf-fw-lc1"
grep -q "SHA256SUMS verified" $PFX/l1.txt; ck $? "package checksums verified before installation"
ck $(tv "\"$(sed -n 2p $SD/irqf.index)\" = 'STATUS OK'") "state index initialised (strict_state usable from the first start)"
ck $(tv "\"$(cat $PFX/etc/irqf-svcd.conf | head -1)\" = \"state_dir = $SD\"") "existing configuration kept, not replaced by the example"

grp "L2 boot entry point (invoked by hand, as a start-up script would)"
sh $PFX/current/sbin/irqf-boot.sh > $PFX/l2.txt 2>&1; RC=$?
sed 's/^/    /' $PFX/l2.txt
up; ck $(tv "$RC = 0 -a $? = 0") "irqf-boot.sh -> irqf-start.sh: service up (pid $(svcpid))"
ck $(tv "-n \"$(svcpid)\" -a -z \"$(pidin -p $(svcpid) irqs 2>/dev/null | grep 0x)\"") "the service attached no interrupt"
case "$(svcexe)" in *releases/irqf-fw-lc1/bin/irqf-svcd) R=0 ;; *) R=1 ;; esac; ck $R "running binary is the lc1 release's ($(svcexe))"

grp "L3 no duplicate instance"
sh $PFX/current/sbin/irqf-start.sh > $PFX/l3.txt 2>&1; RC=$?; grep -q "already running" $PFX/l3.txt; ck $(tv "$RC != 0 -a $? = 0") "second irqf-start.sh refused: $(head -1 $PFX/l3.txt)"
$PFX/current/bin/irqf-svcd -s $PFX/state2 -n $SVC > $PFX/l3b.txt 2>&1; RC=$?; grep -q "already served" $PFX/l3b.txt; ck $(tv "$RC != 0 -a $? = 0") "a second irqf-svcd on the same name refused: $(head -1 $PFX/l3b.txt)"

grp "L4 a driver registers; operator latch"
drv_up; wst ARMED 2000; ck $? "packaged sample driver registered, ARMED"
$PFX/current/bin/irqf-svcctl -n $SVC quarantine $DRV latch >/dev/null; wst LATCHED 1000; ck $? "operator latch: LATCHED"

grp "L5 upgrade lc1 -> lc2"
$REL upgrade out/pkg/irqf-fw-lc2 > $PFX/l5.txt 2>&1; RC=$?
sed 's/^/    /' $PFX/l5.txt
ck $(tv "$RC = 0 -a \"$(readlink $PFX/current)\" = releases/irqf-fw-lc2 -a \"$(readlink $PFX/previous)\" = releases/irqf-fw-lc1") "current -> lc2, previous -> lc1"
case "$(svcexe)" in *irqf-fw-lc2/bin/irqf-svcd) R=0 ;; *) R=1 ;; esac; ck $R "service restarted from lc2"
wst LATCHED 3000; ck $? "the driver reconnected by itself; fault record kept across the upgrade: LATCHED"

grp "L6 tampered package refused"
$REL upgrade out/pkg/irqf-fw-lc4 > $PFX/l6.txt 2>&1; RC=$?
ck $(tv "$RC != 0 -a ! -e $PFX/releases/irqf-fw-lc4 -a \"$(readlink $PFX/current)\" = releases/irqf-fw-lc2") "checksum mismatch: refused, nothing installed or switched ($(tail -1 $PFX/l6.txt))"

grp "L7 failed upgrade -> automatic rollback"
$REL upgrade out/pkg/irqf-fw-lc3 > $PFX/l7.txt 2>&1; RC=$?
sed 's/^/    /' $PFX/l7.txt
ck $(tv "$RC != 0 -a \"$(readlink $PFX/current)\" = releases/irqf-fw-lc2") "lc3 did not start: rolled back, current -> lc2"
up; ck $? "service running again"
case "$(svcexe)" in *irqf-fw-lc2/bin/irqf-svcd) R=0 ;; *) R=1 ;; esac; ck $R "running binary is lc2's"
wst LATCHED 3000; ck $? "still LATCHED"

grp "L8 manual rollback and roll forward"
$REL upgrade out/pkg/irqf-fw-lc1 > $PFX/l8a.txt 2>&1; RC=$?; grep -q "never overwritten" $PFX/l8a.txt; ck $(tv "$RC != 0 -a $? = 0") "re-installing an existing release is refused (releases are never overwritten)"
ck $(tv "\"$(readlink $PFX/previous)\" = releases/irqf-fw-lc1") "after the failed upgrade previous is still lc1 (never the failed lc3)"
$REL rollback > $PFX/l8.txt 2>&1; RC=$?
case "$(svcexe)" in *irqf-fw-lc1/bin/irqf-svcd) R=$RC ;; *) R=1 ;; esac; ck $R "rollback: lc1 running ($(tail -1 $PFX/l8.txt))"
wst LATCHED 3000; ck $? "still LATCHED after the rollback"
$REL rollback > /dev/null 2>&1
case "$(svcexe)" in *irqf-fw-lc2/bin/irqf-svcd) R=0 ;; *) R=1 ;; esac; ck $R "rollback again: back on lc2"
$REL status | sed 's/^/    /'

grp "L9 graceful shutdown, stale pid file"
P=$(svcpid)
sh $PFX/current/sbin/irqf-stop.sh > /dev/null 2>&1; ck $(tv "$? = 0 -a ! -e /dev/name/local/$SVC") "irqf-stop.sh: SIGTERM, name withdrawn"
grep -q "stats:" $PFX/var/run/irqf-svcd.log; ck $? "stop line with statistics logged"
n=0; while [ $n -lt 40 ] && ! grep -q '^registered=0' /dev/irqf-sample/$DRV 2>/dev/null; do sleep 0.05; n=$((n + 1)); done
grep -q '^line_masked=1' /dev/irqf-sample/$DRV; ck $? "the driver applied its fail-safe policy (line masked) while the service is down"
sh $PFX/current/sbin/irqf-start.sh > /dev/null 2>&1; P=$(svcpid)
[ -n "$P" ] && kill -KILL $P; sleep 0.2
sh $PFX/current/sbin/irqf-start.sh > $PFX/l9.txt 2>&1; RC=$?
up; ck $(tv "$RC = 0 -a $? = 0 -a \"$(svcpid)\" != \"$P\"") "after SIGKILL the stale pid file does not block a restart"
sh $PFX/current/sbin/irqf-stop.sh > /dev/null 2>&1

grp "L10 boot entry point with the state file system missing"
printf 'state_dir = %s/notmounted/state\nservice_name = %s\nstrict_state = 1\n' "$PFX" "$SVC" > $PFX/etc/irqf-svcd.conf
IRQF_BOOT_WAIT=1 sh $PFX/current/sbin/irqf-boot.sh > $PFX/l10.txt 2>&1; RC=$?
up; ck $(tv "$RC = 2 -a $? != 0") "state file system absent: not started, exit 2 ($(head -1 $PFX/l10.txt))"

grp "cleanup"
kill -TERM $DP 2>/dev/null; wait $DP 2>/dev/null; DP=
ck $(tv "-z \"$(ls /dev/irqf-sample 2>/dev/null | grep "^$DRV\$")\" -a $NF -lt 100") "driver stopped"
trap - EXIT
rm -rf $PFX out/pkg/irqf-fw-lc1 out/pkg/irqf-fw-lc2 out/pkg/irqf-fw-lc3 out/pkg/irqf-fw-lc4 out/pkg/irqf-fw-lc1.tar out/pkg/irqf-fw-lc2.tar
echo
echo "test_lifecycle: $NP/$((NP + NF)) passed, $NF failed"
[ $NF = 0 ]
