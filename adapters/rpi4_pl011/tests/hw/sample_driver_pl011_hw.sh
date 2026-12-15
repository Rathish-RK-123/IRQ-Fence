#!/bin/sh
# sample_driver_pl011_hw.sh - REAL driver integration on REAL hardware: the
# independent sample driver (examples/qnx/irqf_sample_driver) with the PL011
# hardware backend is a separate QNX driver process that OWNS the PL011 UART2
# interrupt (0xfe201400, vector 153, internal loopback) and is governed by
# irqf-svcd in DRIVER_MANAGED mode through libirqf_client only.
# Run as qnxuser (passwordless sudo -n) from the source root after
#   sh build/build_framework.sh && sh adapters/rpi4_pl011/build/build_rpi4.sh
# Uses ONLY: UART2 in internal loopback, its own service name, state directory
# and driver path, and processes it starts itself (stopped by their own pids).
# Never the console (0x7d).
#   [RHI] real hardware interrupt   [SFI] synthetic fault injection (stuck TX cause) on the real line
F=${IRQF_FW_OUT:-out/fw}
O=${IRQF_RPI4_OUT:-out/rpi4}
PEEK=$O/pl011-peek
SVC=irqf/hwsd$$
ST=/tmp/irqf-hwsd-$$
N=hwsd$$
P=/dev/irqf-sample/$N
B="base=fe201400,vector=153,loopback=1"
hdr() { echo; echo "########## $*"; }
st() { sudo -n cat $P 2>/dev/null; }
key() { st | grep "^$1=" | head -1 | cut -d= -f2; }
cmd() { sudo -n sh -c "printf '%s' '$1' > $P"; }
svc() { sudo -n $F/irqf-svcctl -n $SVC "$@"; }
waitkey() { # key value timeout_s
  i=0; while [ $i -lt $(($3 * 20)) ]; do [ "$(key $1)" = "$2" ] && return 0; sleep 0.05; i=$((i + 1)); done; return 1
}
start_drv() { # binary, extra -B arguments, extra options
  sudo -n sh -c "echo \$\$ > $ST/drv.pid; exec $1 -n $N -s $SVC -B $B$2 $3" >> $ST/drv.log 2>&1 &
  i=0; while [ $i -lt 60 ] && [ ! -e $P ]; do sleep 0.05; i=$((i + 1)); done
  DRV=$(cat $ST/drv.pid)
}
stop_pid() { sudo -n kill -$2 $1 2>/dev/null; i=0; while [ $i -lt 60 ] && sudo -n kill -0 $1 2>/dev/null; do sleep 0.05; i=$((i + 1)); done; }
v() { R="$1: $2"; shift 2; if "$@"; then echo "PASS  $R"; PASSN=$((PASSN + 1)); else echo "FAIL  $R"; FAILN=$((FAILN + 1)); fi; }
PASSN=0; FAILN=0

echo "# $(uname -a)"; date -u
echo "0x99 owners at start: $(sudo -n pidin irqs | grep -c 0x99)"; sudo -n pidin irqs | grep 0x7d
mkdir -p $ST            # owned by the invoking user: the logs below are redirected by this shell
sudo -n sh -c "echo \$\$ > $ST/svcd.pid; exec $F/irqf-svcd -s $ST -n $SVC" > $ST.svcd.log 2>&1 &
sleep 1; SVCD=$(sudo -n cat $ST/svcd.pid)
echo "irqf-svcd pid $SVCD: interrupts owned by it: $(sudo -n pidin -p $SVCD irqs 2>/dev/null | grep -c '0x')"

hdr "H0 refusals of the hardware backend (no attach happens)"
sudo -n $O/irqf-sample-driver-pl011 -n ${N}x -s $SVC -B vector=153 > /dev/null 2>&1; v H0a "no base -> refused (rc $?)" [ $? -eq 3 ]
sudo -n $O/irqf-sample-driver-pl011 -n ${N}x -s $SVC -B base=fe201000,vector=153 > /dev/null 2>&1; v H0b "UART0 (console) -> refused" [ $? -eq 3 ]
sudo -n $O/irqf-sample-driver-pl011 -n ${N}x -s $SVC -B $B,storm=1 > /dev/null 2>&1; v H0c "storm=1 in a release build -> refused" [ $? -eq 3 ]

hdr "H1 [RHI] the driver owns vector 153; real receive interrupts are reported and accounted"
start_drv $O/irqf-sample-driver-pl011 "" ""
echo "owner of 0x99: $(sudo -n pidin irqs | grep 0x99)"
v H1a "driver registered DRIVER_MANAGED, HARDWARE source" sh -c "[ \"\$(sudo -n cat $P | grep -c -e '^registered=1' -e '^mode=DRIVER_MANAGED' -e '^source=HARDWARE')\" = 3 ]"
v H1b "vector 153 attached by the DRIVER process (pid $DRV)" sh -c "sudo -n pidin -p $DRV irqs | grep -q 0x99"
v H1c "irqf-svcd owns no interrupt" sh -c "! sudo -n pidin -p $SVCD irqs | grep -q 0x99"
for k in 1 2 3 4 5 6 7 8; do cmd "tx 16"; sleep 0.1; done
sleep 0.3
EV=$(key events); ER=$(key events_reported); SE=$(key svc_events); RX=$(key rx_bytes)
echo "driver: events=$EV reported=$ER rx_bytes=$RX hw_deliveries=$(key hw_deliveries) kernel_unmask_calls=$(key kernel_unmask_calls)"
echo "service: $(svc tele $N)"
v H1d "real interrupts delivered (events=$EV > 0) and 128 looped-back bytes received (rx=$RX)" [ "${EV:-0}" -gt 0 -a "${RX:-0}" -ge 128 ]
v H1e "every event reported and accounted: driver $ER == service $SE" [ "$ER" = "$SE" ]
v H1f "state ARMED" [ "$(key svc_state)" = ARMED ]

hdr "H2 [RHI] ownership: while the driver owns 153, the generic IRQ-Fence host is refused (never takes it over)"
sudo -n $O/irqf-host-pl011 -b fe201400 -i 153 -L -d 1 -n /irqf.hwsd -m $ST/host.rec > $ST/h2.txt 2>&1; RC=$?
sed 's/^/  [h2] /' $ST/h2.txt
v H2a "irqf-host-pl011 refused with EBUSY (rc $RC)" sh -c "[ $RC -ne 0 ] && grep -q -i 'busy' $ST/h2.txt"
v H2b "the driver still owns 0x99" sh -c "sudo -n pidin -p $DRV irqs | grep -q 0x99"
stop_pid $DRV TERM
h2c() { ! svc tele $N > /dev/null 2>&1 && [ "$(sudo -n pidin irqs | grep -c 0x99)" = 0 ]; }
v H2c "driver SIGTERM: unregistered (no registration left), line detached" h2c
echo "IMSC after stop: $(sudo -n $PEEK fe201400 38)"
# the other direction: while the generic host owns 153, the driver does not start
sudo -n sh -c "echo \$\$ > $ST/host.pid; exec $O/irqf-host-pl011 -b fe201400 -i 153 -L -d 3 -n /irqf.hwsd -m $ST/host.rec" > $ST/h2d_host.txt 2>&1 &
i=0; while [ $i -lt 40 ] && [ "$(sudo -n pidin irqs | grep -c 0x99)" = 0 ]; do sleep 0.05; i=$((i + 1)); done
sudo -n $O/irqf-sample-driver-pl011 -n ${N}y -s $SVC -B $B > $ST/h2d.txt 2>&1; RC=$?
sed 's/^/  [h2d] /' $ST/h2d.txt
v H2d "while irqf-host-pl011 owns 153 the sample driver is refused EBUSY and exits (rc $RC)" sh -c "[ $RC -eq 3 ] && grep -q -i 'busy' $ST/h2d.txt"
stop_pid "$(sudo -n cat $ST/host.pid)" TERM
sudo -n rm -f /dev/shmem/irqf.hwsd /dev/shmem/irqf.hwsd.tele $ST/host.rec
v H2e "line free again" [ "$(sudo -n pidin irqs | grep -c 0x99)" = 0 ]

hdr "H3 [SFI on RHI] stuck TX cause on the real line: quarantine by the driver's own mask/IMSC, then recovery"
start_drv $O/irqf-sample-driver-pl011-test "" "-b 3000"
v H3a "test-build driver ARMED (backoff 3 s)" waitkey svc_state ARMED 2
cmd "storm on"
v H3b "token bucket detected the storm: QUARANTINED" waitkey svc_state QUARANTINED 3
echo "driver: $(st | grep -E '^(events|holds|masks|source_offs|line_masked|source_enabled|imsc_shadow|kernel_mask_calls|kernel_unmask_calls|hw_deliveries)=' | tr '\n' ' ')"
echo "IMSC (register): $(sudo -n $PEEK fe201400 38)"
v H3c "contained by the driver: line masked, UART causes off (source_enabled=0)" sh -c "[ \"\$(sudo -n cat $P | grep -c -e '^line_masked=1' -e '^source_enabled=0')\" = 2 ]"
E1=$(key svc_events); sleep 0.3; E2=$(key svc_events)
v H3d "no event reported during quarantine ($E1 -> $E2)" [ "$E1" = "$E2" ]
cmd "storm off"
v H3e "storm removed: backoff, PROBE (real PL011 setup + loopback self-test), trial, ARMED" waitkey svc_state ARMED 8
RX0=$(key rx_bytes); cmd "tx 16"; sleep 0.3; RX1=$(key rx_bytes)
v H3f "real receive interrupts served again after recovery (rx $RX0 -> $RX1)" [ "$RX1" -ge $((RX0 + 16)) ]
echo "history:"; svc history $N | sed 's/^/  /'
stop_pid $DRV TERM

hdr "H4 [SFI on RHI] LATCHED survives a service restart; operator recover through the driver's own probe"
start_drv $O/irqf-sample-driver-pl011-test "" "-S 2 -b 100"
waitkey svc_state ARMED 2
cmd "storm on"
v H4a "two strikes: LATCHED" waitkey svc_state LATCHED 5
stop_pid $SVCD TERM
v H4b "service stopped: the driver keeps its line masked and its source off" sh -c "sleep 0.5; [ \"\$(sudo -n cat $P | grep -c -e '^registered=0' -e '^line_masked=1' -e '^source_enabled=0')\" = 3 ]"
sudo -n sh -c "echo \$\$ > $ST/svcd.pid; exec $F/irqf-svcd -s $ST -n $SVC" >> $ST.svcd.log 2>&1 &
sleep 1; SVCD=$(sudo -n cat $ST/svcd.pid)
v H4c "service restarted: the driver re-registered, still LATCHED (fault record)" waitkey svc_state LATCHED 3
cmd "storm off"
svc recover $N
v H4d "operator recover -> ARMED" waitkey svc_state ARMED 4
v H4e "line unmasked and source on again" sh -c "[ \"\$(sudo -n cat $P | grep -c -e '^line_masked=0' -e '^source_enabled=1')\" = 2 ]"
stop_pid $DRV TERM

hdr "H5 [RHI] driver crash on the real line: the service records DRIVER_CRASH; the kernel releases the line"
start_drv $O/irqf-sample-driver-pl011 "" ""
waitkey svc_state ARMED 2
cmd "crash-in-service"; cmd "tx 16" 2>/dev/null   # the driver may already be gone (a sentinel pass)
sleep 0.5
v H5a "driver process gone" sh -c "! sudo -n kill -0 $DRV 2>/dev/null"
echo "service: $(svc tele $N)"
h5b() { svc tele $N | grep -q 'live=0' && svc tele $N | grep -q 'crashes=1' && svc history $N | grep -q DRIVER_CRASH; }
v H5b "service: live=0, crashes=1, history DRIVER_CRASH" h5b
echo "history:"; svc history $N | sed 's/^/  /'
v H5c "vector 153 released by the kernel" [ "$(sudo -n pidin irqs | grep -c 0x99)" = 0 ]
echo "IMSC after the abrupt death (no cleanup ran): $(sudo -n $PEEK fe201400 38)"
start_drv $O/irqf-sample-driver-pl011 "" ""
v H5d "a new driver process re-attaches the line, adopts the registration, ARMED" waitkey svc_state ARMED 3
stop_pid $DRV TERM
echo "IMSC after a clean stop: $(sudo -n $PEEK fe201400 38)"

hdr END
stop_pid $SVCD TERM
sudo -n cat $ST/drv.log | sed 's/^/  [drv] /' | tail -40
sudo -n cat $ST.svcd.log | sed 's/^/  [svcd] /' | tail -30
sudo -n rm -rf $ST $ST.svcd.log /dev/shmem/irqf.hwsd /dev/shmem/irqf.hwsd.tele
echo "shm left by this run: $(ls /dev/shmem | grep -c irqf.hwsd)"
echo "0x99 owners at end: $(sudo -n pidin irqs | grep -c 0x99)"; sudo -n pidin irqs | grep 0x7d
echo "stray: $(sudo -n pidin ar | grep -E 'irqf-sample-driver|irqf-svcd|irqf-host' | grep -v grep | wc -l)"
echo "hardware sample-driver integration: $PASSN passed, $FAILN failed"
