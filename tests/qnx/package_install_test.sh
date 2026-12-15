#!/bin/sh
# package_install_test.sh - verify the generic deployment package WITHOUT the
# source tree and WITHOUT any hardware: install it to a temporary prefix, build
# the sample driver from the installed headers and library only (static and
# shared), start the service with the packaged start script, register a
# driver, run the real-driver integration suite from the package, stop the
# service with the packaged stop script, remove everything.
# Run as qnxuser (passwordless sudo -n) from the source root after
#   sh build/build_framework.sh && sh build/make_package.sh
# Uses only: /tmp/irqf-pkgtest-<pid>, the service name irqf/pkg<pid>, the
# driver path /dev/irqf-sample/pk<pid>, processes it starts (own pids).
VER=${IRQF_PKG_VERSION:-api2}
T=/tmp/irqf-pkgtest-$$
PFX=$T/prefix
N=pk$$
SVC=irqf/pkg$$
PASSN=0; FAILN=0
v() { R="$1: $2"; shift 2; if "$@"; then echo "PASS  $R"; PASSN=$((PASSN + 1)); else echo "FAIL  $R"; FAILN=$((FAILN + 1)); fi; }
hdr() { echo; echo "########## $*"; }
echo "# $(uname -a)"; date -u

hdr "P1 install the package to a temporary prefix (untar only)"
mkdir -p $PFX
v P1a "archive unpacked" tar -xf out/pkg/irqf-fw-$VER.tar -C $T
cp -R $T/irqf-fw-$VER/. $PFX/ && rm -rf $T/irqf-fw-$VER
find $PFX -type f | sed "s|$PFX/|  |" | sort
if [ -f $PFX/SHA256SUMS ] && command -v sha256sum > /dev/null 2>&1; then
    v P1b "SHA256SUMS verify" sh -c "cd $PFX && sha256sum -c SHA256SUMS > /dev/null"
fi

hdr "P2 build the sample driver from the PACKAGE only (headers + libirqf_client)"
B=$T/build
mkdir -p $B
cp $PFX/share/irqf/examples/irqf_sample_driver/* $B/
v P2a "static link: make IRQF_PREFIX=$PFX" sh -c "cd $B && make IRQF_PREFIX=$PFX CFLAGS='-std=c11 -D_QNX_SOURCE -O2 -Wall -Wextra -Werror' > $T/make1.txt 2>&1"
cat $T/make1.txt
mv $B/irqf-sample-driver $B/irqf-sample-driver.static 2>/dev/null
v P2b "shared link: make SHARED=1" sh -c "cd $B && make IRQF_PREFIX=$PFX SHARED=1 CFLAGS='-std=c11 -D_QNX_SOURCE -O2 -Wall -Wextra -Werror' > $T/make2.txt 2>&1"
cat $T/make2.txt
if command -v readelf > /dev/null 2>&1; then
    readelf -d $B/irqf-sample-driver | grep -E 'NEEDED|RUNPATH|RPATH' | sed 's/^/  /'
    v P2d "the shared build needs libirqf_client.so.2" sh -c "readelf -d $B/irqf-sample-driver | grep NEEDED | grep -q 'libirqf_client.so.2'"
    v P2e "the static build does not" sh -c "! readelf -d $B/irqf-sample-driver.static | grep NEEDED | grep -q irqf"
fi
v P2c "the package build uses no IRQ-Fence source tree path" sh -c "! grep -q 'irqf-native' $T/make1.txt $T/make2.txt"

hdr "P3 start the service with the packaged script and configuration"
sed -e "s|^state_dir = .*|state_dir = $T/state|" -e "s|^service_name = .*|service_name = $SVC|" \
    $PFX/etc/irqf-svcd.conf.example > $PFX/etc/irqf-svcd.conf
grep -v '^#' $PFX/etc/irqf-svcd.conf | grep .
# installation step (INSTALL.md 2): the example configuration is strict, so the state index is created once
sudo -n $PFX/bin/irqf-svcd -s $T/state -I; RC=$?
v P3i "state index initialised at installation (irqf-svcd -I) rc=$RC" [ $RC -eq 0 ]
sudo -n env IRQF_PREFIX=$PFX sh $PFX/sbin/irqf-start.sh; RC=$?
v P3a "irqf-start.sh rc=$RC" [ $RC -eq 0 ]
sudo -n env IRQF_PREFIX=$PFX sh $PFX/sbin/irqf-start.sh > $T/dup.txt 2>&1; RC=$?
v P3b "a second start is refused (rc=$RC: $(cat $T/dup.txt))" [ $RC -eq 1 ]
$PFX/bin/irqf-svcctl -n $SVC info

hdr "P4 the package-built drivers register (static, then shared)"
for k in static shared; do
    BIN=$B/irqf-sample-driver; [ $k = static ] && BIN=$B/irqf-sample-driver.static
    sudo -n sh -c "echo \$\$ > $T/drv.pid; exec $BIN -n $N -s $SVC" > $T/drv_$k.txt 2>&1 &
    i=0; while [ $i -lt 60 ] && [ ! -e /dev/irqf-sample/$N ]; do sleep 0.05; i=$((i + 1)); done
    sleep 0.3
    v P4$k "$k build: registered, DRIVER_MANAGED, ARMED" sh -c "sudo -n cat /dev/irqf-sample/$N | grep -q '^svc_state=ARMED'"
    $PFX/bin/irqf-svcctl -n $SVC tele $N
    sudo -n kill -TERM $(cat $T/drv.pid); i=0
    while [ $i -lt 60 ] && [ -e /dev/irqf-sample/$N ]; do sleep 0.05; i=$((i + 1)); done
    cat $T/drv_$k.txt
done

hdr "P5 real-driver integration suite run from the PACKAGE binaries"
sudo -n $PFX/bin/irqf-test-rdi -b $PFX/bin > $T/rdi.txt 2>&1; RC=$?
grep -E '^(== |  FAIL)|passed' $T/rdi.txt
v P5a "irqf-test-rdi from the package (rc=$RC)" [ $RC -eq 0 ]
# remove only the log file of THIS run (other runs' logs are evidence)
RL=$(sed -n 's/^logs of the service and the drivers: \(\/tmp\/irqf-rdi-[0-9]*\.logs\)$/\1/p' $T/rdi.txt | tail -1)
[ -n "$RL" ] && sudo -n rm -f "$RL"

hdr "P6 stop the service with the packaged script"
sudo -n env IRQF_PREFIX=$PFX sh $PFX/sbin/irqf-stop.sh; RC=$?
v P6a "irqf-stop.sh rc=$RC" [ $RC -eq 0 ]
v P6b "service name gone" [ ! -e /dev/name/local/$SVC ]
echo "service log:"; sudo -n cat $PFX/var/run/irqf-svcd.log | sed 's/^/  /'

hdr END
sudo -n rm -rf $T
echo "stray: $(sudo -n pidin ar | grep -E 'irqf-(svcd|sample-driver|test-rdi)' | grep -v grep | wc -l)"
echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99) (the package attaches no interrupt)"
echo "package install test: $PASSN passed, $FAILN failed"
[ $FAILN -eq 0 ]
