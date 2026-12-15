# Deployment Guide

> **Framework branch note (feature/qnx-native-independent):** this document describes RC2 (build 29) as released on `main`. On this branch the Raspberry Pi/PL011 files moved to `adapters/rpi4_pl011/` (`uart/` → adapter, `qnx/irqf_drv.c` → adapter, `tests/hw/` → `adapters/rpi4_pl011/tests/hw/`, `tools/irqf-demo.sh` → `adapters/rpi4_pl011/demo/`, `build/build_native.sh` → `adapters/rpi4_pl011/build/build_rpi4_legacy.sh`). Full path map: `docs/PLATFORM_INDEPENDENCE_AUDIT.md` section 4. Build-29 binaries are byte-reproducible only from `main`.

Files go only to `/data/IRQ-Fence/{bin,var,logs}`. Nothing touches:
- `/proc/boot`, the boot image or `config.txt`;
- `io-sock`;
- the console (`devc-serminiuart`, vector 0x7d) or any existing driver's interrupt.

## 0. Access
`ssh -i ~/.ssh/irqfence_qnx -m hmac-sha2-512 qnxuser@<PI_ADDRESS>` (`IRQF_PI_HOST` in `build/pi_target.conf`). The addresses .42 and .50 are obsolete: the Pi is on DHCP and its address changed after the second power loss.

## 1. Safety pre-check (read-only), before every hardware run

```
sudo -n pidin irqs | grep -E '0x99|0x7d'
```
- **Required:** no owner on 0x99, and the console present on 0x7d.
- If 0x99 is owned by anything, **stop**: IRQ-Fence attaches EXCLUSIVE and must not compete with another driver.

## 2. Build and deploy
See BUILD_GUIDE §1 (`build/rebuild_deploy_native.sh`). Binaries land in `/data/IRQ-Fence/bin`:
- `devc-irqf`
- `devc-irqf-test`
- `irqf-guard`
- `irqf-test-core`

## 3. Run (on the Pi, QNX sh). These are the commands actually used for the evidence

Root is needed for the interrupt, physical-memory and I/O abilities.

```
B=/data/IRQ-Fence/bin; V=/data/IRQ-Fence/var
$B/irqf-test-core                                                     # T1, no privilege
sudo -n $B/devc-irqf -b fe201400 -i 153 -L -d 3 -n /irqf.r1 -m $V/r1.rec      # R1 attach, no traffic
sudo -n $B/devc-irqf -b fe201400 -i 153 -L -g 8 -d 10 -n /irqf.r2 -m $V/r2.rec   # R2 loopback traffic
sudo -n $B/devc-irqf-test -b fe201400 -i 153 -L -x -d 3 -n /irqf.s1 -m $V/s1.rec  # S1 synthetic stuck source
sudo -n rm -f /dev/shmem/irqf.s1 /dev/shmem/irqf.s1.tele                      # reboot analogue
sudo -n $B/devc-irqf -b fe201400 -i 153 -L -d 2 -n /irqf.s1 -m $V/s1.rec      # S2: must start LATCHED
sudo -n kill -HUP <pid>                                                       # operator reset
sudo -n $B/irqf-guard -n /irqf.s3 -m $V/s3.rec -r 6 -- $B/devc-irqf-test -b fe201400 -i 153 -L -K 3 -d 1 -n /irqf.s3 -m $V/s3.rec   # S3
```

Production form, under the guard:

```
sudo -n /data/IRQ-Fence/bin/irqf-guard -n /irqf.ser9 -m /data/IRQ-Fence/var/irqf.rec -- \
        /data/IRQ-Fence/bin/devc-irqf -b fe201400 -i 153 -L
```

Without `-L` the UART drives real pins. That needs a pin-mux overlay and a verified UARTCLK (L-19, L-20), so it is not done.

## 4. Afterwards
- `sudo -n pidin irqs | grep -c 0x99` must be 0 after the driver exits.
- Latch records are root-owned 0600 files in `/data/IRQ-Fence/var`; read them with `sudo -n od -A d -t x1 <file>`.
- To clear a latch, either send SIGHUP to a running driver, or delete the record **and** the shm object `/dev/shmem/<name>`.

## 5. Rollback
1. Stop any running `devc-irqf` or `irqf-guard` by pid (SIGTERM).
2. `sudo -n rm -f /dev/shmem/irqf.*`
3. `rm -r /data/IRQ-Fence ~/irqf`

Nothing else was changed.

## RC1 run examples (build 25)

    D=/data/IRQ-Fence/bin
    # supervised driver, real traffic, data path, least privilege:
    sudo -n $D/irqf-guard -w 1000 -n /irqf.u2 -m /data/IRQ-Fence/var/u2.rec -- \
         $D/devc-irqf -b fe201400 -i 153 -L -s /dev/ser9 -u 1000:1000 -n /irqf.u2 -m /data/IRQ-Fence/var/u2.rec
    # ledger first (optional), then the driver with -C cpu -l /dev/irqf/ledger:
    sudo -n $D/irqf-ledgerd -u 1000:1000 &
    # operator reset of a latched driver:
    sudo -n kill -HUP <driver pid>

The full regression is `sh tests/hw/regression_rc1.sh` (see TEST_PLAN).
## RC2 run examples (build 29), as used for the evidence

Supervisor, guard and driver:
```sh
sudo -n /data/IRQ-Fence/bin/irqf-supervisor -n /irqf.sup -w 1000 -- \
  /data/IRQ-Fence/bin/irqf-guard -w 1000 -r 5 -n /irqf.ser9 -m /data/IRQ-Fence/var/irqf_ser9.rec -- \
  /data/IRQ-Fence/bin/devc-irqf -b fe201400 -i 153 -L -n /irqf.ser9 -m /data/IRQ-Fence/var/irqf_ser9.rec
sudo -n /data/IRQ-Fence/bin/irqf-supervisor -q -n /irqf.sup      # status
sudo -n kill -TERM <supervisor pid>                              # orderly stop of all three
```

tty access through the pty bridge:
```sh
sudo -n /data/IRQ-Fence/bin/devc-irqf -b fe201400 -i 153 -L -d 600 -P /tmp/ptyname -n /irqf.p -m /data/IRQ-Fence/var/irqf_p.rec &
T=$(cat /tmp/ptyname); sudo -n stty baud=9600 bits=7 par=even < $T
```

Persistent ledger:
```sh
sudo -n /data/IRQ-Fence/bin/irqf-ledgerd -u 1000:1000                       # state in /data/IRQ-Fence/var/ledger
```

Notes:
- Before any manual UART2 use, check `sudo -n pidin irqs | grep 0x99` (must be empty) **as root**. Plain `pidin` as qnxuser does not show root's processes (H1).
- Rollback: copy back from `/data/IRQ-Fence/bin_prev/<stamp>/`.
  - Build 29 replaced build 28 (`bin_prev/20261215T020822Z`).
  - RC1 build 25 is in `bin_prev/RC1_build25_20261215T012431Z` and in `/data/IRQ-Fence/release/RC1`.
- Startup scripts were **not** changed. Nothing starts automatically at boot.
