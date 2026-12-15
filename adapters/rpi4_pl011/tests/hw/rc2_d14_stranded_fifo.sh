#!/bin/sh
# rc2_d14_stranded_fifo.sh - RC2 defect D14 regression (UART2, internal loopback).
# D14: bytes stranded in the TX FIFO of a DISABLED PL011 keep FR.BUSY set
# forever; build <= 26 then refused to start ("stayed BUSY") until a manual
# flush. Build >= 27 flushes them in pl011_setup and proves the transmitter
# with a one-byte loopback self-test. Uses only UART2 and own shm/records.
D=${IRQF_BIN:-/data/IRQ-Fence/bin}; V=/data/IRQ-Fence/var; P25=/data/IRQ-Fence/bin_prev/20261215T014646Z
B="-b fe201400 -i 153 -L"
hdr() { echo; echo "########## $*"; }
cl() { sudo -n rm -f /dev/shmem/irqf.d14* $V/irqf_d14.rec; }
echo "# $(uname -a)"; date -u; sha256sum $D/devc-irqf $D/pl011-clkprobe $P25/devc-irqf
echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)"; cl
hdr "D14-0 transmitter clock probe (UARTCLK running?)"
sudo -n $D/pl011-clkprobe; echo "rc=$?"
hdr "D14-1 strand 32 bytes in the disabled UART, then the OLD build 25 driver -> refuses (defect reproduced)"
sudo -n $D/pl011-clkprobe strand
sudo -n $P25/devc-irqf $B -g 8 -d 2 -n /irqf.d14 -m $V/irqf_d14.rec 2>&1 | grep -E 'BUSY|final'; cl
echo "FR after old build: $(sudo -n $D/pl011-peek fe201400 18)"
hdr "D14-2 same stranded state, build 27 driver -> flushes, self-test ok, traffic flows"
sudo -n $D/devc-irqf $B -g 8 -d 2 -n /irqf.d14 -m $V/irqf_d14.rec 2>&1 | grep -E 'BUSY|self-test|final|WARNING'; cl
hdr "D14-3 strand again, test build with stuck-source storm (-x): recovery + probe self-tests during quarantine/probe cycles"
sudo -n $D/pl011-clkprobe strand > /dev/null
sudo -n $D/devc-irqf-test $B -x -d 3 -n /irqf.d14 -m $V/irqf_d14.rec 2>&1 | grep -E 'self-test|trace: LATCHED|final|probe loopback'; cl
hdr "D14-4 five consecutive starts (no stranding) -> self-test ok every time"
for k in 1 2 3 4 5; do sudo -n $D/devc-irqf $B -d 1 -n /irqf.d14 -m $V/irqf_d14.rec 2>&1 | grep -E 'self-test' | sed "s/^/[$k] /"; cl; done
hdr "END"; echo "FR: $(sudo -n $D/pl011-peek fe201400 18)  0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)"
