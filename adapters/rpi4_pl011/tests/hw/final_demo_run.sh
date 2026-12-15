#!/bin/sh
# final_demo_run.sh <step> - one step of the final recorded demonstration (run from ~/irqf).
# Each step runs the real menu option(s) of adapters/rpi4_pl011/demo/irqf-demo.sh and prints the
# wall-clock duration and exit code, so the video guide can quote real timings.
#   id   : QNX version and Raspberry Pi identification (read-only)
#   1..9 : the menu option of the same number
#   end  : option 0 and a final resource check
step=$1
t0=$(date +%s)
case $step in
id)
    echo "\$ uname -a"; uname -a
    echo "\$ pidin info"; pidin info
    echo "\$ sudo -n pidin irqs   (interrupt owners: console 0x7d; 0x99 must be free)"; sudo -n pidin irqs | grep -E 'IRQ|0x7d|0x99'
    echo "\$ ls -l /data/IRQ-Fence/bin"; ls -l /data/IRQ-Fence/bin
    rc=0 ;;
end)
    sh adapters/rpi4_pl011/demo/irqf-demo.sh 0; rc=$?
    echo "--- final resource check"
    sudo -n pidin irqs | grep -E '0x7d|0x99'
    echo "vector 153 owners: $(sudo -n pidin irqs | grep -c 0x99)"
    echo "IRQ-Fence processes: $(sudo -n pidin -f an | grep -E 'devc-irqf|irqf-guard|irqf-supervisor|irqf-ledgerd' | grep -vc grep)"
    echo "irqf shm objects: $(ls /dev/shmem | grep -c '^irqf')" ;;
[0-9])
    sh adapters/rpi4_pl011/demo/irqf-demo.sh $step; rc=$? ;;
*)  echo "usage: final_demo_run.sh id|1..9|end"; exit 2 ;;
esac
echo "STEP=$step EXIT=$rc DURATION_S=$(( $(date +%s) - t0 ))"
exit $rc
