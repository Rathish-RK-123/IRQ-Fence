# io-char Integration (RC2 Phase 3)

## 1. Verdict
- **Native io-char driver: BLOCKED.** IRQ-Fence cannot *be* an io-char driver on this image. The library and headers that a `devc-ser*` driver is built from are not installed (§2).
- **Implemented instead (REAL_HARDWARE_TESTED, build 29):** a **pty bridge**, `devc-irqf -L -P <namefile>`. The fenced PL011 is exposed as a pseudo-terminal slave, `/dev/ttypN`, served by the system's own **devc-pty**, and devc-pty *is* an io-char driver. Clients therefore get the real QNX termios and line-discipline implementation (stty, canonical mode, echo, flow-control flags). termios changes are carried through to the PL011 registers.
- **This is not io-char equivalence.** The tty is devc-pty's, not devc-irqf's. §5 lists exactly what differs.

## 2. Investigation: what exists and what is missing (read-only)
Evidence: `evidence/rc2/P0_toolchain_and_iochar_investigation.txt`, `P3_pty_api_investigation.txt`, and RC1 `evidence/pi/recon_5_ham_iochar_resmgr.txt`.

| Item searched | Found? | Detail |
|---|---|---|
| `libio-char.a` / `.so`, any `*iochar*` / `*io-char*` file | **No** | `find /` finds only IRQ-Fence's own evidence files |
| `<sys/iochar.h>` (the `TTYDEV`/`ttc()`/`tti()`/`tto()` API) | **No** | Not in `/usr/include` |
| Serial-driver sources or BSP samples (`devc-ser8250`, `devc-serpl011` sources) | **No** | No BSP source tree on the image |
| io-char *inside* existing drivers | Yes, **statically linked** | `strings /proc/boot/devc-serminiuart` shows `io-char: timer_tick …`, `io-char: Unable to create dispatch structure`, etc. Not reusable without its headers and library |
| A PL011 devc driver | **No** | Only `devc-serminiuart` (the console, IRQ 0x7d) and `devc-pty` |
| `devc-pty` | **Yes, running** | `/system/bin/devc-pty` (root); `/dev/ptyp0..7`, `/dev/ttyp*` |
| pty API | **Yes** | `posix_openpt`, `grantpt`, `unlockpt`, `ptsname` work; `openpty` is declared in `<unix.h>`. Setting the **slave** to 9600 with `tcsetattr` is visible as `cfgetospeed(master) == 9600` |
| `stty` | **Yes** | QNX syntax: `baud=`, `bits=`, `par=none/odd/even/mark/space`, `stopb=`, `+ihflow/+ohflow`, `+icanon`, … |

**Exact missing dependency:** the QNX character-I/O DDK. That is, `libio-char` (static or shared) and `<sys/iochar.h>` (with the `TTYDEV`/`TTYCTRL` types, the `ttc()` control entry and the `tti()`/`tto()` data entries), normally shipped with the QNX SDP / BSP and not on a target image.

**Can it be made available without modifying the installed OS?** Only by building on a host with the **QNX SDP 8.0** installed (licensed). There, `devc-irqf` could be linked statically against `libio-char.a`, as the system's own `devc-ser*` drivers are, and copied to `/data/IRQ-Fence/bin`, with nothing in the OS image touched. The SDP is not installed on the Windows host (gate Q1, BLOCKED). Installing an unverified copy of the library on the target was not considered (directive).

## 3. What was built: the pty bridge (`qnx/irqf_pty.c`)

```
 client (stty, cat, any termios program)
      │ open/read/write/tcsetattr on /dev/ttypN
      ▼
 devc-pty  ← real io-char: termios, ICANON, ECHO, VMIN/VTIME, flow flags, select
      │ master side (/dev/ptypN), held by devc-irqf
      ▼
 devc-irqf pty-in thread ── TX ring (SPSC) ──► handler thread ── PL011 TX FIFO ─┐ internal
 devc-irqf pty-out thread ◄─ RX ring (SPSC) ─── handler thread ◄─ PL011 RX FIFO ┘ loopback
        │ tcgetattr(master) every wake-up: termios changed?
        └─ pl011_format_encode() → one atomic word (gen<<32 | packed) → CODE_CFG pulse
                                    → handler applies pl011_set_format() in phase SERVICE
```

Design points:
- **Only the handler programs the PL011** (invariant I3). The bridge threads never touch a register: they run below the handler's priority, communicate only through two SPSC rings, one 64-bit atomic configuration word and pulses, and never take a lock.
- **termios → PL011.** Speed gives the divisor (rounded, `4·UARTCLK/baud`, IBRD 1..65535). `CSIZE` gives WLEN; `PARENB`/`PARODD` give PEN/EPS; `CSTOPB` gives STP2; `IHFLOW|OHFLOW` gives CR RTSEN|CTSEN. Formats the PL011 cannot express are **refused** and counted, with the hardware unchanged: stick (mark/space) parity, and speeds outside the divisor range. The change is applied with the TRM procedure: disable, wait bounded for BUSY, flush the FIFOs, program IBRD/FBRD/LCRH, re-enable, then read every register back.
- **Formats survive a probe.** After a quarantine probe re-runs `pl011_setup` (default 8N1), the active termios format is re-applied, so `stty` settings do not silently revert after a storm.
- **Raw start.** The slave is opened by the driver and set raw at 115200 8N1, with no echo. In internal loopback an echoing line discipline would feed every byte back into itself forever.
- **Back-pressure and loss accounting:**
  - TX: a full TX ring makes pty-in wait, so the tty blocks the writer (no loss).
  - RX: bytes the tty does not accept are kept in the bridge (`held`) and retried; bytes that do not fit the RX ring are dropped and counted (`rx_drops`). Losses are never silent.
- **LATCHED:** writes to the tty are discarded and counted (`dropped_latched`). The raw path answers EIO instead.

## 4. Test results on the target
Script `tests/hw/rc2_pty_termios.sh` plus Phase 7 `rc2_hw_extended.sh`; evidence `evidence/rc2/FINAL_pty_termios_build29.txt` and `FINAL_hw_extended_build29.txt`.

| Test | Observed |
|---|---|
| P1 device registration | `/dev/ttyp1` created by devc-pty (`crw--w---- root`), name written to the `-P` file; loopback self-test ok |
| P2 `stty -a` recognises it | `Name: /dev/ttyp1  Type: pseudo`; `-icanon -echo`; registers `IBRD=0x1a FBRD=0x03 LCRH=0x70 CR=0x0381` |
| P3/P4 open / blocking read / write | 15 B and 2930 B round trips **identical** |
| P5 baud | `stty baud=9600` → handler log `IBRD=312 FBRD=32 … APPLIED`; registers read by `pl011-peek`: `IBRD=0x138 FBRD=0x20`; 15 B and 2930 B still identical |
| P6 data bits / parity / stop bits | `bits=7 par=even stopb=2` → `LCRH=0x5e`; `par=odd` → `0x5a`; data identical |
| P7 flow control | `+ihflow +ohflow` → `CR=0xc381` (RTSEN, CTSEN); data identical (loopback RTS→CTS) |
| P8 unsupported format | `par=mark` → "line format not supported … hardware unchanged"; registers unchanged; `cfg_rejected=1` |
| P9 restore | `baud=115200 bits=8 par=none stopb=1 -ihflow -ohflow` → `26/3, 0x70, 0x0381`; 2930 B identical |
| P10 input processing by the **system** line discipline | `+icanon -echo`: reader still blocked after `abc`, returns `[abcdef]` after `def\n` |
| P11 cleanup / counters | `in=8872 out=8872 held=0 dropped_latched=0 cfg_requests=6 cfg_rejected=1 cfg_applied=6 cfg_failed=0`; quarantines=0 |
| P12 LATCHED behind the tty | Storm latched; a later tty write is discarded and counted (`dropped_latched=12`) |
| X1 long transfer | 100 KiB identical in about 9 s (the 115200 line rate) |
| X2 sizes | 1, 7, 31, 32, 33, 255, 1024 and 4096 B all identical |
| X3 bursts | 20 × 512 B back to back → 10240 B identical; 118119 B total with 0 quarantines (no false positives) |
| X4 buffer full / overflow | 64 KiB with no reader: `rx_bytes 65536 = rx_drops 59392 + delivered 2043 + held 5 + ring 4096` → **accounting CLOSED** |

## 5. Differences from a genuine io-char driver (why this is not "equivalence")
1. **The tty belongs to devc-pty.** `devc-irqf` registers no `/dev/serN` of its own. Device names, permissions and lifetime follow pty rules: the node exists before and after the driver, and the slave is owned by root with mode 0620.
2. **Modem lines and line events do not cross the pty.** There is no DCD/DSR/RI, break is not transmitted or detected (`tcsendbreak`, BRKINT on received breaks), and **parity, framing and overrun errors are not delivered as termios events**. The HAL counts them (`rx_errors`) but the pty cannot carry PARMRK markers from the hardware.
3. **Configuration is polled.** termios changes are detected when the bridge wakes up: on RX activity or every 50 ms. A program that changes the speed and writes immediately can have its first bytes sent at the old speed (at most 50 ms of data). A native io-char driver gets the change synchronously through `ttc()`.
4. **`tcdrain`** waits for the pty, not for the PL011 shift register.
5. **Flow control in hardware** (`IHFLOW|OHFLOW` → RTSEN|CTSEN) is programmed, but it was only exercised in internal loopback (RTS wired to CTS inside the UART). Real CTS behaviour needs external wiring (pending hardware gate).
6. **Throughput:** two extra copies (master and slave) and one extra context switch per direction. Measured: 100 KiB at the line rate with no loss, at 115200.

The raw `/dev/ser9` resource manager (`-s`) from RC1 remains available and unchanged. `-s` and `-P` are mutually exclusive (one consumer per ring).

## 6. Path to genuine integration (when the dependency exists)
With the SDP's `libio-char.a` and `<sys/iochar.h>`:
1. Replace `qnx/irqf_pty.c` with a `TTYDEV`-based glue.
2. `tto()` becomes the TX-ring producer.
3. The handler's RX drain calls `tti()`.
4. `ttc(TTC_SET_OPTION…)` calls the existing, already hardware-tested `pl011_format_encode` / `pl011_set_format`.
5. The governor, rings, self-test and supervisor are unchanged.

Everything in that path except the glue itself is implemented and tested now.
