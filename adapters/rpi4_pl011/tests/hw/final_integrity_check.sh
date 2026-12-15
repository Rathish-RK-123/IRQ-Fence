#!/bin/sh
# final_integrity_check.sh - independent integrity verification on the Pi (run from ~/irqf as qnxuser).
#  I1 source-to-binary: rebuild every build-29 binary from ~/irqf with the exact
#     build-29 commands (build/build_native.sh, now adapters/rpi4_pl011/build/build_rpi4_legacy.sh; release and IRQF_TEST variants)
#     into /tmp/irqf_verify ONLY, then cmp against /data/IRQ-Fence/bin and the
#     RC2 package bin/. Nothing is deployed, /data/IRQ-Fence/bin is never written.
#  I2 RC2 and RC1 packages on the Pi: zip sha256 and every MANIFEST entry.
#  I3 the deployed binaries equal the RC2 package binaries.
#  I4 resources: vector 153 owners, console 0x7d, IRQ-Fence processes, irqf shm.
# Package layout on the Pi: $REL/RCn/IRQ-Fence-RCn.zip + extracted $REL/RCn/IRQ-Fence-RCn/.
# Prints everything; ends with one PASS/FAIL line per check and exits with the number of failures.
D=/data/IRQ-Fence/bin; REL=/data/IRQ-Fence/release; O=/tmp/irqf_verify
NF=0; SUM=""
rec() { if [ "$2" = 0 ]; then r=PASS; else r=FAIL; NF=$((NF + 1)); fi; SUM="$SUM
$r  $1  $3"; echo ">>> $1: $r  $3"; }
echo "# $(uname -a)"; pidin info | head -1; echo "# $(cc --version | head -1)"

echo; echo "########## I1 source-to-binary (rebuild into $O, compare)"
rm -rf $O; mkdir -p $O/rel $O/tst
cp adapters/rpi4_pl011/build/build_rpi4_legacy.sh $O/build.sh
# identical commands; only the output directory differs (OUT is not part of any compiled input)
sed 's|^OUT=out/native|OUT=${OUT:-out/native}|' $O/build.sh > $O/build_out.sh
OUT=$O/tst sh $O/build_out.sh test > $O/tst.log 2>&1; t=$?
OUT=$O/rel sh $O/build_out.sh > $O/rel.log 2>&1; r=$?
cat $O/tst.log $O/rel.log; echo "test-variant build rc=$t  release build rc=$r"
[ $t = 0 ] && [ $r = 0 ]; rec I1a-build $? "both variants built with -Werror (rc $t / $r)"
cp $O/tst/devc-irqf $O/rel/devc-irqf-test 2>/dev/null
d=0; n=0
for b in devc-irqf devc-irqf-test irqf-guard irqf-ledgerd irqf-supervisor irqf-test-core irqf-timing pl011-clkprobe pl011-peek; do
    n=$((n + 1))
    if cmp -s $O/rel/$b $D/$b; then s=IDENTICAL; else s=DIFFERENT; d=$((d + 1)); fi
    echo "  $s  $b  rebuilt $(sha256sum < $O/rel/$b | cut -c1-16)  deployed $(sha256sum < $D/$b | cut -c1-16)"
done
rec I1b-rebuild-equals-deployed $d "$((n - d)) of $n rebuilt binaries byte-identical to /data/IRQ-Fence/bin"

echo; echo "########## I2 release packages on the Pi"
for v in RC1 RC2; do
    echo "-- $v (layout: $REL/$v/IRQ-Fence-$v.zip and the extracted folder IRQ-Fence-$v/)"; ls -l $REL/$v
    ( cd $REL/$v/IRQ-Fence-$v && sha256sum -c MANIFEST.sha256 > /tmp/irqf_mf_$v.txt 2>&1 ); c=$?
    ok=$(grep -c ': OK$' /tmp/irqf_mf_$v.txt); bad=$(grep -vc ': OK$' /tmp/irqf_mf_$v.txt)
    grep -v ': OK$' /tmp/irqf_mf_$v.txt
    rec I2-$v-manifest $c "sha256sum -c rc=$c, $ok OK, $bad not OK"
    echo "  zip $(sha256sum $REL/$v/IRQ-Fence-$v.zip)"
done

echo; echo "########## I3 deployed binaries == RC2 package bin/"
d=0; for b in $D/*; do cmp -s $b $REL/RC2/IRQ-Fence-RC2/bin/$(basename $b) || { echo "  differs: $b"; d=$((d + 1)); }; done
echo "deployed: $(ls $D | wc -l) files, package bin/: $(ls $REL/RC2/IRQ-Fence-RC2/bin | wc -l) files"
rec I3-deployed-equals-RC2 $d "$d differences"

echo; echo "########## I4 resources left behind"
sudo -n pidin irqs | grep -E '0x7d|0x99'
o=$(sudo -n pidin irqs | grep -c 0x99); [ $o = 0 ]; rec I4a-vector153-free $? "0x99 owners: $o"
c=$(sudo -n pidin irqs | grep -c 0x7d); [ $c = 1 ]; rec I4b-console-attached $? "0x7d attached: $c"
p=$(sudo -n pidin -f an | grep -E 'devc-irqf|irqf-guard|irqf-supervisor|irqf-ledgerd|irqf-tele' | grep -vc grep); [ $p = 0 ]; rec I4c-no-irqf-processes $? "IRQ-Fence processes: $p"
m=$(ls /dev/shmem | grep -c '^irqf'); ls /dev/shmem | grep '^irqf'; [ $m = 0 ]; rec I4d-no-irqf-shm $? "irqf shm objects: $m"
echo "devc-pty count: $(sudo -n pidin -f an | grep -c devc-pty)  io-sock count: $(sudo -n pidin -f an | grep -c io-sock)"
rm -rf $O /tmp/irqf_mf_RC1.txt /tmp/irqf_mf_RC2.txt

echo; echo "==================== INTEGRITY SUMMARY ===================="; echo "$SUM"
echo "failures: $NF"; [ $NF = 0 ] && echo "INTEGRITY: ALL PASS" || echo "INTEGRITY: $NF FAILED"
exit $NF
