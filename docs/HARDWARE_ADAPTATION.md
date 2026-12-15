# Hardware Adaptation: Raspberry Pi 4 (BCM2711)

**Status:** verified on the target (QNX 8.0.0, `RaspberryPi4B aarch64le`) by read-only reconnaissance and by the R/S tests. Evidence: `evidence/pi/`, `evidence/hw/`.

## 1. Proposal platform → Pi 4

| Proposal (x86_64) | Pi 4 substitute | Status |
|---|---|---|
| 16550 UART, port I/O, `PROCMGR_AID_IO` | PL011 MMIO via `mmap_device_memory`, `PROCMGR_AID_MEM_PHYS` | REAL_HARDWARE_VERIFIED (R1–R3) |
| IRQ 4 (ISA) | GIC SPI 121 = **QNX vector 153 (0x99)**, shared by all five PL011s; **unowned** on this image | Verified with `sudo pidin irqs` (`evidence/pi/recon_3_root_readonly.txt`); attached `-NX--` (R1) |
| QEMU `edu` stuck-source device | PL011 internal loopback with the TX interrupt never cleared (`-DIRQF_TEST -L -x`) | SYNTHETIC_FAULT_INJECTION, verified (S1) |
| Real line traffic | PL011 loopback with `-g n` bytes per 50 ms | REAL_UART_HARDWARE_TEST (R2, R3): internal loopback, real interrupts, no pins |

## 2. Interrupt map on the target (read-only, `sudo pidin irqs`)

QNX vector = 32 + GIC SPI.

| Vector | Owner | Relevance |
|---|---|---|
| 0x7d (125) | `devc-serminiuart -e -b115200 -c500000000 -e -F -u1 0xfe215000,125` = **console** `/dev/ser1` (mini-UART) | Never touched. Checked after every run |
| **0x99 (153)** | **none**; used by IRQ-Fence during tests only, 0 owners after each exit | The PL011 line |
| 0x9e | sdmmc + io-sock | not touched |
| 0xbd, 0xbe | genet (Ethernet) | not touched |
| 0x95 / 0x70, 0x96, 0x72, 0x97 / 0x91 / 0x75 / 0x42 | i2c ×2 / spi / rpi_gpio / io-snd / vchiq | not touched |

Boot config (`/boot/config.txt`, read only): `enable_uart=1`, `device_tree=bcm2711-rpi-4-b.dtb`, `kernel=qnx_sdp.ifs`. The DT lists `serial@7e201000/1400/1600/1800/1a00` (arm,pl011) and the aux UART at 7e215040.

## 3. BCM2711 PL011 instances and their quirks

| UART | Base (ARM phys) | Reset values read (`pl011_peek_2.txt`) | Use |
|---|---|---|---|
| UART0 | 0xFE201000 | FR 0x91, CR **0x000**, IFLS 0x492 | refused without `-U` |
| UART2 | **0xFE201400** | FR 0x91, CR 0x300, IFLS 0x492, IMSC 0, RIS 0x0d | **used by all tests** |
| UART3–5 | 0xFE201600 / 1800 / 1A00 | same as UART2 | free |

Quirks that differ from the ARM PL011 TRM, each found on hardware:
1. **Blocks are 0x200 apart.** The PrimeCell ID registers at +0xFE0 do not exist; reading them faults (SIGSEGV, `pl011_peek_1.txt`). The driver uses only in-block registers (DD-15).
2. **IFLS resets to 0x492.** Bits 6–11 are used, not reserved. The driver preserves them (DD-16).
3. All five PL011s are clocked and respond without any `dtoverlay`. Pin muxing is **not** set up, which does not matter for internal loopback.
4. The TX interrupt asserts when the FIFO level passes down through the trigger and stays asserted until cleared. This is what the synthetic stuck source relies on (DD-17).

## 4. Shared-line decision (resolved)

| Observed | Action taken |
|---|---|
| The PL011 line (0x99) is unowned; the console is on the mini-UART (0x7d) | Use UART2 in loopback on 0x99, attached **EXCLUSIVE**. No other driver can share it while IRQ-Fence runs (L-23) |

The GPIO fallback was not needed and is not implemented.

## 5. Privileges

`qnxuser` (uid 1000) has passwordless `sudo -n`. The driver and guard run as root, because INTERRUPT, MEM_PHYS and IO are root-only abilities. After attaching, the driver denies itself SPAWN, FORK and PATHSPACE. A secpol type is future work (L-24).

## 6. Timing facts of this image

- `ClockPeriod` = 1 ms. One-shot timers fire 0.1–1.0 ms late even with `TIMER_PRECISE` (L-15). The storm detector is designed for this (DD-04r).
- Kernel re-delivery of a re-asserted, unmasked level line to the handler thread: mean 25 µs, max 0.6 ms.
- PL011 service pass: ≤ 7 µs.

## 7. Bring-up order actually followed (Barr K3: polling before interrupts)

1. Read-only recon: `pidin irqs`, `pidin arg`, config.txt, DT strings, headers.
2. `irqf-test-core` on the Pi (no privilege).
3. `pl011-peek`: read-only per-register dump. Run 1 faulted at +0xFE0 → fixed.
4. R1: attach, no traffic. Attempt 1 refused the UART (IFLS) → fixed → PASS.
5. R2/R3: loopback traffic → PASS.
6. S1: synthetic stuck source. Run 1 never quarantined → DD-04r → PASS.
7. S2/S4: restart from the record, corrupt-record fail-safe → PASS.
8. S3: guard crash classification → PASS.

## RC1 notes (BCM2711)

- Vector 153 (0x99) carries all five PL011s. IRQ-Fence attaches it EXCLUSIVE and checks `pidin irqs` before and after each test; the console (`devc-serminiuart`, 0x7d) is never touched.
- `-L` sets CR.LBE (internal loopback), so no pins are involved and no pin-mux change is needed. External wiring is untested (L-32).
- `pl011-peek` reads only offsets ≤ 0x1FC within the 0x200 block (the BCM PL011 has no PeriphID registers at +0xFE0).
- The crash and hang paths leave IMSC = 0 (verified with `pl011-peek fe201400 38` in S3 and H1).