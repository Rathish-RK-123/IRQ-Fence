# Generic deployment guide

This guide deploys the hardware-independent framework on a QNX 8.0.0 target. It installs **no** device-specific binary. The Raspberry Pi 4 reference adapter is optional and covered in section 7.

## 1. Build (on the target or with an SDP)

The verified route is native, on a QNX 8.0.0 image that ships its own compiler:

```sh
cd <source root>
sh build/build_portable.sh      # strict ISO C11 core + portable tests -> out/portable
sh build/build_framework.sh     # generic framework -> out/fw (fails if a PL011 symbol appears)
sh tests/check_platform_independence.sh
```

An SDP host build may use `CC=qcc CCFLAGS=-Vgcc_ntoaarch64le sh build/build_framework.sh`. That route is **not verified** (no SDP was available).

## 2. Deployment package

**Packaged form (API 2):** `sh build/make_package.sh` assembles `out/pkg/irqf-fw-api2/` and `.tar` — service, `irqf-svcctl`, `irqf-caps`, `libirqf_client.a`/`.so.2`, public headers, configuration example, `irqf-start.sh`/`irqf-stop.sh`, the sample driver (binary and sources with a Makefile that builds from the package), `irqf-test-rdi`, documentation and `SHA256SUMS`. Installation and verification: `deploy/generic/INSTALL.md`; automated check: `tests/qnx/package_install_test.sh`. The table below lists the complete set of framework binaries for a manual installation.

| Path on target (suggested) | From `out/fw` | Purpose |
|---|---|---|
| `<prefix>/bin/irqf-svcd` | yes | integration service for drivers that own their interrupts |
| `<prefix>/bin/irqf-svcctl` | yes | operator / diagnostics client |
| `<prefix>/bin/irqf-caps` | yes | capability report |
| `<prefix>/bin/irqf-guard`, `irqf-supervisor` | yes | supervision of OWNED hosts |
| `<prefix>/bin/irqf-ledgerd` | yes | optional system-wide admission ledger (`/dev/irqf/ledger`) |
| `<prefix>/bin/irqf-tele`, `irqf-sigdfl`, `irqf-timing` | yes | telemetry viewer, launcher, timer characterisation |
| `<prefix>/bin/irqf-host-mock`, `irqf-mockdrv` | yes | hardware-free self-test and demonstration |
| `<prefix>/test/irqf-test-fw`, `irqf-test-qnx` | yes | acceptance tests |
| `<prefix>/lib/libirqf_client.a` + `include/irqf/*.h` | yes | for driver developers (link into the driver) |
| `<prefix>/lib/libirqf_core.a`, `libirqf_qnx.a` | yes | for device-host developers |
| `<prefix>/etc/irqf.conf` | write it | policy and service configuration (section 4) |
| `<state_dir>` | created by `irqf-svcd` (mode 0700) | per-registration fault records |

None of these contains PL011, BCM2711 or Raspberry Pi code; `build_framework.sh` checks this with `nm`. Do **not** copy anything from `out/rpi4` unless the target is that board.

## 3. Start the integration service

```sh
irqf-svcd -s /data/irqf/state                  # default name irqf/svc
irqf-svcd -s /data/irqf/state -C 4:200000      # also offer per-CPU budget (4 CPUs, 20 % each)
irqf-svcd -s /data/irqf/state -N               # no asynchronous notification (drivers poll)
irqf-svcd -f /etc/irqf.conf                     # from a configuration file
```

It needs the PATHSPACE ability for `name_attach` (root by default). It maps no device memory and attaches no interrupt. SIGTERM or SIGINT stops it. Check that it is up:

```sh
irqf-svcctl info          # api 2, scaps, registrations n/32, _NTO_VERSION, instance
irqf-svcctl list          # every registration with state, strikes, counters
irqf-svcctl tele disk0    # incl. live, owner pid/uid, heartbeats, timeouts, directive failures
irqf-svcctl history disk0 # fault history: crash / disconnect / timeout / heartbeat / storm / device fault
irqf-svcctl quarantine disk0 [latch]  # root or owner
irqf-svcctl recover disk0             # root or owner; needs a live owner to carry out the probe
```

Start it before the drivers that integrate with it. A driver that finds no service gets `IRQF_E_UNAVAIL` and follows its own safe behaviour (`QNX_DRIVER_INTEGRATION.md`, A.6).

## 4. Configuration

`key = value` lines, `#` comments. Unknown keys, duplicates and invalid values are errors: a configuration is never half-applied.

**Policy keys** apply to an OWNED host (`irqf-host-* -f file`). `irqf-svcd` **refuses** them (exit 2), because for the service the policy is chosen per registration by each driver (`irqf_reg_req_t`), and a service-wide setting would be silently ignored. All policy keys are optional; defaults are the RC2 values:

| Key | Meaning | Default |
|---|---|---|
| `tau_us` | token refill period | 250 |
| `burst` | bucket depth | 4 |
| `k_defer` | holds within `hold_window_ms` → strike | 8 |
| `hold_window_ms` | window for `k_defer` | 20 |
| `stuck_limit` | consecutive unproductive passes → strike | 16 |
| `backoff_min_ms` / `backoff_max_ms` | quarantine back-off, doubling | 100 / 5000 |
| `probe_ms` | PROBING trial | 100 |
| `clean_s` | clean time in ARMED that clears strikes | 60 |
| `max_strikes` | strikes → LATCHED | 5 |
| `crash_limit` | device-evidence deaths → LATCHED | 3 |

Service keys (`irqf-svcd -f`): `state_dir`, `service_name`, `cpu_budget = ncpu:cap_ppm`. Command-line options take precedence. Device-host keys are claimed by the host. For example, `irqf-host-pl011` claims `base` and `vector`, and any key left unclaimed is reported as unknown.

## 5. Running an OWNED device host under supervision

```sh
irqf-guard -n /irqf.mydev -m /data/irqf/mydev.rec -r 6 -w 1000 -- \
    /opt/irqf/bin/irqf-host-mydev <device options> -n /irqf.mydev -m /data/irqf/mydev.rec
```

- Use one shm name and one mirror file per line.
- The guard counts crashes and hangs in SERVICE or RESET as device evidence; 3 latch the line.
- `irqf-supervisor` supervises the guard (RC2 design, `docs/SUPERVISOR_DESIGN.md`).
- Operator signals to the host: `SIGHUP` resets a LATCHED line (probe, then trial), `SIGUSR1` recovers a QUARANTINED line now, `SIGTERM` stops it.
- The host blocks these signals and receives them in a dedicated thread after resetting them to their defaults. A launcher that ignored SIGHUP (e.g. `nohup`) no longer disables reset. This fixes RC2 L-50; measured in `framework_validation.txt` H3.

## 6. Acceptance on the target (no hardware needed)

```sh
sh tests/qnx/run_framework_validation.sh > validation.txt 2>&1
```

It builds everything, runs the portable suite, the capability checks, the QNX integration suite (as root), host and service scenarios, and cleans up. **All interrupts in it are simulated**: it proves the QNX mechanisms and the governance logic, not any real device.

The real-driver integration suite runs the service and independent sample-driver processes (T01–T20, synthetic event source):

```sh
sudo out/fw/irqf-test-rdi -b out/fw          # or, installed: sudo <prefix>/bin/irqf-test-rdi -b <prefix>/bin
sh tests/qnx/package_install_test.sh         # package: install, build from it, start, test, stop, remove
```

## 7. Optional: Raspberry Pi 4 reference adapter

Only for a Raspberry Pi 4 (BCM2711) with PL011 UART2 free:

```sh
sh adapters/rpi4_pl011/build/build_rpi4.sh          # -> out/rpi4 (never deploys)
sudo irqf-host-pl011 -b fe201400 -i 153 -L -n /irqf.u2 -m /data/irqf/u2.rec
sh adapters/rpi4_pl011/tests/hw/host_pl011_hw.sh    # hardware check, internal loopback only
sh adapters/rpi4_pl011/tests/hw/sample_driver_pl011_hw.sh   # the sample driver owning the real line
```

Neither base nor vector has a default, and UART0 is refused. The RC2 driver `devc-irqf`, its demo and its regression suite are in the same adapter directory; see `adapters/rpi4_pl011/README.md`.

## 8. Removal

Stop the hosts and `irqf-svcd` with SIGTERM. Remove the shm objects of the hosts (`/dev/shmem/irqf.<name>` and `.tele`) and the state directory if the fault records should be forgotten. Removing them **forgets latches**: do this only deliberately.

## 9. Release management, boot start and recovery (hardening pass)

### 9.1 Layout managed by `irqf-release.sh`

```
<PREFIX>/releases/<version>/      one directory per package version, never overwritten
<PREFIX>/current  -> releases/<v> the release that runs
<PREFIX>/previous -> releases/<v> the release before it (rollback target)
<PREFIX>/etc/irqf-svcd.conf       shared by all releases; created from the example only if absent
<PREFIX>/var/run/                 pid file and service log
<state_dir>                       outside the prefix (fault records + state index): survives upgrades
```

```sh
sh irqf-release.sh install  <pkgdir>   # verifies SHA256SUMS, installs, selects it if nothing is selected,
                                       # creates the state index (irqf-svcd -I) when the state dir has none
sh irqf-release.sh upgrade  <pkgdir>   # verify, install, stop, switch, start; automatic rollback if it does not start
sh irqf-release.sh rollback            # swap current and previous, restart
sh irqf-release.sh status
```

Environment: `IRQF_PREFIX` (default `/opt/irqf`), `IRQF_CONF`, `IRQF_RUN`.

**Rules**
- A package whose checksums do not verify is refused, and nothing is installed or switched.
- Re-installing an existing version is refused.
- A failed upgrade leaves `previous` unchanged.
- `irqf-start.sh` resolves its own release physically, so the running binary always names its release directory.

### 9.2 State directory and strict mode

`irqf-svcd` keeps a **state index** (`<state_dir>/irqf.index`, CRC-protected, written atomically) of every registration that has a fault record. At start, the service treats these cases as **CORRUPT**, which means LATCHED with reason `record-corrupt`. It never treats them as healthy:
- a record that the index lists but that is missing;
- a corrupt index;
- any missing record while the directory is in doubt.

The doubt (`STATUS LOST`) is persisted, so a second restart cannot forget it.

With `strict_state = 1` (the default in `irqf-svcd.conf.example`) or `-S`, a state directory **without an index** is also LOST. This catches a wiped or unmounted state file system. Without strict mode, an empty directory looks like a first start (L-67).

After the operator has checked the devices, run `irqf-svcd -s <state_dir> -I` to accept the current records and clear the doubt. Then recover each latched registration with `irqf-svcctl recover`.

### 9.3 Boot start

Add one line to the target's start-up script, after the file system that holds `<state_dir>` is mounted and before the drivers that integrate:

```sh
IRQF_PREFIX=/opt/irqf sh /opt/irqf/current/sbin/irqf-boot.sh &
```

`irqf-boot.sh` behaves as follows:
- It waits up to `IRQF_BOOT_WAIT` seconds (default 30) for the state file system.
- If the state file system does not appear, it does **not** start the service and exits 2. The drivers then apply their fail policy (`QNX_DRIVER_INTEGRATION.md` §D).
- Otherwise it runs `irqf-start.sh`. That script refuses a second instance, so there are no duplicates. It also ignores a stale pid file.

The service:
- needs the PATHSPACE ability (root);
- attaches no interrupt;
- maps no device memory;
- stops on SIGTERM (`irqf-stop.sh`), with a statistics line in its log.

**Order**
1. State file system.
2. `irqf-svcd`.
3. Integrating drivers. A driver that starts first is handled by its fail policy, then registers once the service is up.

**Tested** by hand with `tests/qnx/test_lifecycle.sh` (32/32): install, the boot entry point, duplicate refusal, upgrade with the fault record kept, a tampered package, a failing upgrade with automatic rollback, manual rollback, graceful stop, a stale pid file, and a missing state file system.

**Not tested:** a real boot. That would need an edit of the image's start-up script and a reboot, which were not approved (L-70). No system configuration was modified.

### 9.4 Supervision

There is no HAM on the reference image (`SUPPORTED_QNX_VERSIONS.md` §HAM). The service does not restart itself. If `irqf-svcd` dies, the following happens:
- drivers continue under their fail policy;
- the next start restores every latch from the records;
- drivers reconnect by themselves. The soak killed the service 18 times, and every driver was registered and ARMED afterwards.