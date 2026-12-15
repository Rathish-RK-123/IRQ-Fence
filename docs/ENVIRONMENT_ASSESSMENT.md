# Environment Assessment

Updated 2026-12-14. Raw output is in `evidence/env/` and `evidence/pi/`. Reconnaissance was read-only. The only changes on the Pi are the creation of `/data/IRQ-Fence/{bin,var,logs}` (owned by `qnxuser`) and the source tree in `~/irqf`.

## 1. Windows host (editing, orchestration, evidence storage)

| Item | Finding |
|---|---|
| OS / shell | Windows 11 Home SL 10.0.26300, Windows PowerShell 5.1 |
| QNX SDP 8.0.5 (`qcc`) | **Not installed.** A cross-build from Windows is impossible (L-22) |
| Host C compiler / make | None |
| Python | 3.x at `%LOCALAPPDATA%\Python\bin\python.exe` (the PATH `python` is the Store alias). Runs the reference model |
| PDF tools | None (`pdftoppm`, `pdftotext`, `mutool`, `qpdf`, `gs` all absent; re-checked). The `pypdf` install was refused and that refusal is respected |
| OpenSSH | `OpenSSH_for_Windows_9.5p2`. Key `$HOME\.ssh\irqfence_qnx` (created with your approval, authorised by you on the Pi) |

PowerShell 5.1 mangles embedded double quotes in native-command arguments. All Pi commands are therefore sent as LF-normalised scripts on stdin (`ssh … 'sh -s' < script`), never as quoted one-liners.

## 2. Network and access

| Item | Finding |
|---|---|
| Address | **<PI_ADDRESS>** from 2026-12-15 (DHCP from the Windows hotspot, host <HOTSPOT_HOST>; `build/pi_target.conf`). Earlier: .50 until the second power loss; .42 was never reached. ICMP ping is not answered; use TCP 22 |
| SSH | `ssh -i ~/.ssh/irqfence_qnx -m hmac-sha2-512 qnxuser@<PI_ADDRESS>`. ed25519 host key `<SSH host key fingerprint>`, matching `known_hosts` |
| Early-session outage | Port 22 timed out at 21:34 IST (`evidence/env/pi_tcp22.txt`); the Pi was reachable again afterwards |
| Passwords | Never used, stored or scripted |

## 3. QNX target (verified)

| Item | Finding | Evidence |
|---|---|---|
| Kernel | `QNX qnxpi 8.0.0 2026/06/05-16:21:14EDT RaspberryPi4B aarch64le`: **8.0.0** | `recon_1.txt`, every build log |
| CPU / RAM | 4 × Cortex-A72, 8 GB (`FreeMem 7428MB/8128MB`) | `pidin info` |
| User | `qnxuser` uid 1000, group sudo, **passwordless `sudo -n`**; HOME `/data/home/qnxuser` | `recon_1.txt` |
| Toolchain | `/system/bin/gcc` → **QNX clang 22.1.8** (target aarch64-unknown-qnx), GNU make 4.4.1, headers in `/usr/include` | `recon_2_headers_toolchain.txt` |
| Storage | `/data` qnx6, ~17 GB free | `recon_1.txt` |
| HAM | not present | `recon_1.txt` |
| Python | `/system/bin/python3` (not used) | — |
| Clock | `ClockPeriod` 1 ms | `headers_timer_precise.txt` |
| Interrupts | console `devc-serminiuart` on 0x7d; PL011 line 0x99 **unowned** (full map in HARDWARE_ADAPTATION §2) | `recon_3_root_readonly.txt` |
| Boot | `config.txt`: arm_64bit=1, enable_uart=1, kernel=qnx_sdp.ifs, bcm2711-rpi-4-b.dtb. **Read only, not modified** | `recon_4_boot_dt.txt` |

## 4. What was never touched

The boot image, `config.txt`, io-sock, the console driver, every existing interrupt attachment and system configuration such as `ClockPeriod`. There was no reboot: BootTime stayed at 14:21:50 UTC throughout.
