#!/bin/sh
# rc2_pty_termios.sh - RC2 Phase 3 on the Pi: the fenced PL011 UART2 served as a
# genuine io-char tty of the system's devc-pty (devc-irqf -P). INTERNAL LOOPBACK
# only: every byte written to the tty goes out of the PL011 transmitter and comes
# back through its receiver. Uses UART2, a pty pair, own shm/records, and
# processes it starts itself (stopped by pid). Run as qnxuser from ~/irqf.
D=${IRQF_BIN:-/data/IRQ-Fence/bin}; V=/data/IRQ-Fence/var; P=$D/pl011-peek
B="-b fe201400 -i 153 -L"
hdr() { echo; echo "########## $*"; }
cl() { sudo -n rm -f /dev/shmem/irqf.pt* $V/irqf_pt*.rec /tmp/ptyname; }
regs() { echo "  IBRD=$($P fe201400 24 2>/dev/null | sed 's/.*= //') FBRD=$($P fe201400 28 | sed 's/.*= //') LCRH=$($P fe201400 2c | sed 's/.*= //') CR=$($P fe201400 30 | sed 's/.*= //')"; }
P="sudo -n $P"
rt() { # round trip: rt <bytes-file>  (reader started first, then writer)
  N=$(wc -c < $1); sudo -n sh -c "head -c $N $T > /tmp/pt_rd.bin" & R=$!; sleep 1
  sudo -n sh -c "cat $1 > $T"; k=0; while kill -0 $R 2>/dev/null && [ $k -lt 20 ]; do sleep 1; k=$((k+1)); done
  if kill -0 $R 2>/dev/null; then sudo -n kill $R 2>/dev/null; echo "  ROUND TRIP TIMEOUT ($N bytes)"; else
  cmp $1 /tmp/pt_rd.bin > /dev/null && echo "  ROUND_TRIP_IDENTICAL $N bytes" || echo "  ROUND TRIP MISMATCH ($N bytes, got $(wc -c < /tmp/pt_rd.bin))"; fi; }
sty() { sudo -n sh -c "stty $* < $T"; sleep 1; echo "  stty $* -> rc=$?"; grep -E 'termios ->|not supported' /tmp/pt.txt | tail -n 1; regs; }

echo "# $(uname -a)"; date -u; sha256sum $D/devc-irqf $D/devc-irqf-test
echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)   devc-pty: $(sudo -n pidin -f an | grep -c devc-pty)"; cl
printf 'hello-irqfence\n' > /tmp/pt_small.txt
i=0; : > /tmp/pt_big.txt; while [ $i -lt 60 ]; do echo "line $i abcdefghijklmnopqrstuvwxyz0123456789ABCD" >> /tmp/pt_big.txt; i=$((i+1)); done

hdr "P1 start: devc-irqf -L -P (pty bridge)"
sudo -n sh -c "echo \$\$ > /tmp/pt.pid; exec $D/devc-irqf $B -d 90 -P /tmp/ptyname -n /irqf.pt -m $V/irqf_pt.rec" > /tmp/pt.txt 2>&1 & X=$!
sleep 2; T=$(cat /tmp/ptyname); echo "tty: $T"; ls -l $T; grep -E 'pty|self-test' /tmp/pt.txt

hdr "P2 the tty is served by the system io-char (devc-pty): stty -a"
sudo -n sh -c "stty -a < $T" | head -n 6; regs

hdr "P3 round trip 15 bytes, P4 bulk 2930 bytes (115200 8N1)"
rt /tmp/pt_small.txt; rt /tmp/pt_big.txt

hdr "P5 stty baud=9600 -> PL011 divisor reprogrammed (expect IBRD=0x138 FBRD=0x20), data still loops"
sty baud=9600; rt /tmp/pt_small.txt; rt /tmp/pt_big.txt

hdr "P6 stty bits=7 par=even stopb=2 -> LCRH 0x5e (WLEN7|FEN|STP2|EPS|PEN); ASCII loops"
sty bits=7 par=even stopb=2; rt /tmp/pt_small.txt

hdr "P6b par=odd -> EPS cleared (LCRH 0x5a)"
sty par=odd; rt /tmp/pt_small.txt

hdr "P7 hardware flow control +ihflow +ohflow -> CR RTSEN|CTSEN (0xc381); loopback RTS->CTS keeps data moving"
sty +ihflow +ohflow; rt /tmp/pt_small.txt

hdr "P8 unsupported: par=mark (stick parity) -> refused, hardware unchanged"
sty par=mark

hdr "P9 restore 115200 8N1, no flow control -> 26/3, LCRH 0x70, CR 0x0381"
sty baud=115200 bits=8 par=none stopb=1 -ihflow -ohflow; rt /tmp/pt_big.txt

hdr "P10 canonical mode of the SYSTEM line discipline applies to UART data (+icanon -echo)"
sudo -n sh -c "stty +icanon -echo < $T"
sudo -n sh -c "head -n 1 $T > /tmp/pt_line.txt" & R=$!; sleep 1
sudo -n sh -c "printf 'abc' > $T"; sleep 1; echo "  reader blocked after 'abc' (no newline): $(kill -0 $R 2>/dev/null && echo yes || echo no)"
sudo -n sh -c "printf 'def\n' > $T"; sleep 1; echo "  line read: [$(cat /tmp/pt_line.txt)]"
sudo -n kill $R 2>/dev/null; sudo -n sh -c "stty -icanon < $T"

hdr "P11 stop (SIGTERM): bridge counters"
sudo -n kill -TERM $(cat /tmp/pt.pid); wait $X; echo "driver rc=$?"
grep -E 'termios ->|pty bridge:|final|data path|WARNING' /tmp/pt.txt
regs; cl

hdr "P12 LATCHED line behind a tty: storm (-x) latches, later tty output is discarded and counted"
sudo -n sh -c "echo \$\$ > /tmp/pt.pid; exec $D/devc-irqf-test $B -x -d 6 -P /tmp/ptyname -n /irqf.pt2 -m $V/irqf_pt2.rec" > /tmp/pt2.txt 2>&1 & X=$!
sleep 4; T=$(cat /tmp/ptyname); echo "tty: $T"; sudo -n sh -c "printf 'after-latch\n' > $T"; wait $X
grep -E 'trace: LATCHED|pty bridge:|final' /tmp/pt2.txt; cl

hdr "END"; echo "0x99 owners: $(sudo -n pidin irqs | grep -c 0x99)  stray: $(sudo -n pidin -f an | grep -c devc-irqf)"
