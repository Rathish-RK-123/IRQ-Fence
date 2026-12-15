# IRQ-Fence — Technical Feasibility on the Actual Setup

Assessed 2026-12-14. Every "Observed" line below is from a command actually run in this session. "Expected / to verify" lines come from public BCM2711 knowledge and **have not been checked on this Pi**.

## 1. Environment as observed

| Item | Observed |
|---|---|
| Project dir | Holds only `docs/` with the proposal PDF. No source and no `irqfence-final.zip` |
| QNX SDP 8.0.5 | **Not found.** No `QNX_HOST`/`QNX_TARGET` env vars, no `qcc` on PATH, no `qcc*.exe` under `%USERPROFILE%` or `C:\Program Files`, no `C:\qnx800` |
| Host C compiler | **None.** No `gcc`, `clang`, `cl`, `make` or `cmake`. `python` is the Windows Store stub path |
| WSL | Not installed |
| git | Not installed. The project is not a git repo |
| SSH client | `C:\WINDOWS\System32\OpenSSH\ssh.exe` present |
| SSH key `$HOME\.ssh\irqfence_qnx` | **Does not exist.** `~/.ssh` holds only `known_hosts` and `known_hosts.old` |
| Pi <PI_OLD_ADDRESS> | **Obsolete address** (unreachable at the time). The target was later **<PI_OLD_ADDRESS>**, and is now **<PI_ADDRESS>** (`build/pi_target.conf`); see `ENVIRONMENT_ASSESSMENT.md` |
| Network | The Mobile Hotspot adapter (`Local Area Connection* 2`) is <HOTSPOT_HOST>/24, **and** the `Wi-Fi` adapter is <WIFI_ADDRESS>/24. Two interfaces claim the same /24 with equal metric 256. That is a likely routing conflict. Nothing was changed |

**Consequence:** nothing can be compiled (Q1) or run on the target (E-gates) from this machine until the SDP, the key and connectivity are restored. I did not inspect the DDK APIs, the BSP sources or the compiler environment, because none of them is installed.

## 2. Platform mismatch: proposal versus Raspberry Pi 4

| Proposal assumes | Pi 4 / QNX 8.0.5 reality | Impact |
|---|---|---|
| x86_64 | AArch64 | The build must target `aarch64le`. The C11 core is unaffected |
| 16550 UART, port I/O, IIR/IER/LSR | BCM2711 has **PL011** UARTs (UART0, UART2–5) and a **mini-UART** (AUX), all **MMIO** | `uart/hw_16550.c` cannot run. A **PL011 HAL** is needed (UARTMIS/UARTICR/UARTIMSC instead of IIR/IER) |
| `PROCMGR_AID_IO` for port access | MMIO needs `mmap_device_memory`/`mmap_device_io` → **`PROCMGR_AID_MEM_PHYS`** at map time | The ability table changes: MEM_PHYS is needed until the map is done, then can be dropped. The proposal itself anticipates this ("only an MMIO HAL needs it") |
| IRQ 4, exclusive | Expected: all PL011 UARTs share **one** GIC SPI (121 → QNX vector 153); the mini-UART shares the AUX SPI (93 → 125) with SPI1/SPI2. **To verify on target** | The proposal's v1 is "exclusive lines only". An exclusive attach works only if **no other driver** is attached to that vector. If the console driver is on it, `_NTO_INTR_FLAGS_EXCLUSIVE` returns EBUSY, and masking it would freeze the console |
| QEMU `edu` stuck source | No QEMU on the Pi | E1 needs a real-hardware substitute (see §4) |
| Port-I/O RX trigger 8 | PL011 RX FIFO level select (IFLS) 1/8, 1/4, 1/2, 3/4, 7/8 of 16 (32 on some revisions) | "RX trigger 8" maps to IFLS = 1/2 on a 16-deep FIFO. Re-derive the 0.69 ms slack |
| BSP 16550 driver as a base | QNX's RPi4 BSP ships its own serial driver(s). Which ones (likely a mini-UART driver for the console, possibly a PL011 driver) is **to verify** from `/proc/boot` and the BSP source | Base `devc-irqf` on the BSP's PL011 io-char driver source if the BSP ships it |

## 3. Feature-by-feature feasibility

Legend: **Day** = realistic within one day once the toolchain and Pi are back. **HW+** = needs extra hardware or components. **No** = cannot be demonstrated on this setup as written.

| Feature (proposal ID) | Verdict | Reason / smallest valid alternative |
|---|---|---|
| C11 core: token bucket + G2 guard (T1) | **Day** | Pure C11. Must be rewritten, because the zip is missing |
| Six-state machine, strikes, latch (T2) | **Day** | Pure C11 |
| Latch codec, 2× CRC copies, phase byte (I1) | **Day** | Pure C11 |
| Seqlock telemetry | **Day** | C11 atomics |
| Ledger admission arithmetic (T3 core) | **Day** | Pure C11 |
| Host-side tests | **Day**, with a compiler | Needs either a Windows C compiler (not installed) **or** building the tests with `qcc` and running them on the Pi. The second option uses the same compiler as the driver and produces target evidence |
| `devc-irqf` with libio-char on a PL011 (Q1, E4) | **Day, if** the SDP and BSP are installed and an unused PL011 is available | Base it on the BSP PL011 driver. Use **internal loopback (UARTCR.LBE)**, so there is no wiring and no conflict with the console pins |
| Event-delivered handler, `InterruptAttachEventPriority` with `EXCLUSIVE`, `NO_UNMASK` (G4) | **Day, if** the PL011 vector has no other attacher | Check with `pidin irqs` first. If it is shared with the console: **No** for the exclusive mode. The fallback is non-exclusive governance of a **dedicated** vector, if one can be found (see §4) |
| Runaway storm (T1/E2) | **Day** | Loopback + a flood writer generates genuine RX/TX interrupts |
| Stuck source (T2/E1) | **Day (substitute)** | Replaces `edu`: an `IRQF_TEST` build option that makes the HAL skip `UARTICR` for one cause, so the hardware keeps the level asserted. This is a genuine hardware interrupt with **software-injected** driver behaviour, and must be labelled that way. Expected PL011 behaviour, to verify on target |
| `SCHED_SPORADIC`, runmask (E5) | **Day** (configuration); E5's 10⁵-period deadline test is likely **stretch** | Supported in 8.0 per the proposal's sources. The setparam call can be shown working; full E5 is extra time |
| `timer_create` + tolerance + high-res ability (M5/G3) | **Day** | Standard API. Verify `PROCMGR_AID_HIGH_RESOLUTION_TIMER` and timer tolerance on 8.0.5 headers |
| Control resmgr `/dev/irqf/ser9` (status, RESET) | **Day** | Standard iofunc/resmgr |
| Reporter + disk mirror (tmp/fsync/rename) | **Day** | Needs a writable fs on the Pi (to verify: `df`) |
| HAM heartbeat (T4/E7) | **Uncertain** | Needs `ham` in the image and `libham`. If absent: `irqf-guard` checks a shared-memory heartbeat itself. This is a valid substitute but **not HAM**, and must be labelled that way |
| `irqf-guard` respawn, evidence-gated latch (E6) | **Day** | `posix_spawn` + `waitpid`, with the phase byte in shm |
| `irqf-ledger` resmgr process (E8) | **Stretch** | The core arithmetic is Day. The resmgr process plus a second governed driver to over-subscribe it is extra. A second governed "driver" can be a dummy client |
| Ability drop / non-root uid (E11) | **Stretch** | Needs an `irqf` user on the Pi (an image/passwd change). Show the `procmgr_ability` calls; full E11 is later |
| Latch across reboot (E10) | **No without approval** | Needs a Pi reboot, which is not allowed without explicit approval. The mirror file write and reload-at-start can be shown by restarting the **driver**, not the board |
| E9 IST affinity | **Day** (observation only) | `pidin` output |
| E3 measurements c, c_o | **Day** | `ClockCycles()` high-water marks in telemetry |
| secpol type | **No (today)** | Needs a secpol-enabled image |
| Shared lines, MSI-X | Out of scope | Excluded by the proposal itself |

## 4. Critical risk: the interrupt line

The proposal's mechanism is "leave the line masked". On BCM2711 the PL011s are expected to share one GIC line. Before any driver work, run these **read-only** commands on the Pi:

```sh
pidin irqs                      # who is attached to which vector
pidin -p devc arg               # which serial drivers run, with what options
ls /proc/boot; cat /proc/boot/*.build 2>/dev/null | head   # the image contents (if the build file is present)
```

Decision table:
1. **PL011 vector unused** (console on the mini-UART, no BT driver) → use UART0 or UART2 in loopback with an `EXCLUSIVE` attach. This matches the proposal.
2. **PL011 vector used by the console** → do not touch it. Smallest valid alternative: a GPIO interrupt (output pin jumpered to input pin) as the governed source. This needs a jumper wire, and the GPIO bank vector must also be unused. It keeps T1/T2 genuine, but the device is no longer a UART, so E4 is dropped.
3. Neither free → the governor can only be shown non-exclusively on a shared line, which breaks the proposal's v1 assumption and risks the console. **Not recommended.**

## 5. What is technically infeasible as written, and the smallest valid replacement

| As written | Why not here | Replacement |
|---|---|---|
| 16550 HAL, port I/O | No 16550 on the Pi | PL011 HAL (MMIO) behind the same `apply_ier()`-style gate (`apply_imsc()`) |
| `edu` stuck-source test | QEMU-only | `IRQF_TEST` HAL fault: skip `UARTICR` for one cause → real level-held interrupt |
| x86_64 Makefile | Wrong arch | `qcc -Vgcc_ntoaarch64le` (verify the exact variant name in 8.0.5 with `qcc -V`) |
| "Host-tested" results in §7 | The source zip is absent | Re-implement and re-run, and report only the new results |
| E10 reboot | Reboot not approved | Driver-restart reload from the mirror, with E10 left open |

## 6. Bottom line
The architecture **can** be built on a Pi 4 with QNX 8.0.5. It needs a PL011 HAL in place of the 16550 HAL, and its interrupt-exclusivity assumption must be confirmed on the actual image. It **cannot** be built or demonstrated from this PC right now: there is no SDP, no compiler, no SSH key and no route to the Pi.
