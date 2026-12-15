# Installing the IRQ-Fence integration service (generic QNX 8.0 package)

The package contains the hardware-independent part of IRQ-Fence: the integration service, the driver client library and headers, the operator tool, a sample driver and the integration tests. It needs **no particular hardware**; nothing in it attaches an interrupt or maps device memory. Drivers keep their own interrupts and register with the service.

Validated on: QNX 8.0.0 (`_NTO_VERSION 800`), AArch64, Raspberry Pi 4B, built natively on the target with the QNX clang 22.1.8 toolchain. Other QNX versions, other architectures and the SDP cross-compile route are **not** verified.

## 1. Build the package (on a machine with the target compiler)

```sh
sh build/build_framework.sh       # out/fw: service, library, tools, sample driver, tests
sh build/make_package.sh          # out/pkg/irqf-fw-api2/ and out/pkg/irqf-fw-api2.tar
```

Contents:

| Path | What |
|---|---|
| `bin/irqf-svcd` | integration service (owns no interrupt) |
| `bin/irqf-svcctl` | operator tool: `info`, `list`, `tele`, `history`, `quarantine`, `recover` |
| `bin/irqf-caps` | capability report of this QNX system |
| `bin/irqf-sample-driver` | sample driver, SYNTHETIC event source (no hardware interrupt) |
| `bin/irqf-test-rdi` | real-driver integration test suite (T01–T20) |
| `lib/libirqf_client.a`, `lib/libirqf_client.so.2` (+ `.so` link) | driver client library |
| `include/irqf/irqf_api.h`, `irqf_client.h`, `irqf_names.h` | public API (version 2) |
| `etc/irqf-svcd.conf.example` | service configuration |
| `sbin/irqf-start.sh`, `sbin/irqf-stop.sh` | start/stop by pid file |
| `share/irqf/examples/irqf_sample_driver/` | sample sources + `Makefile` that builds from the package |
| `share/irqf/doc/` | this guide, integration guide, API reference, readiness, limitations |
| `SHA256SUMS` | checksums of every file (when `sha256sum` or `openssl` exists on the build machine) |

## 2. Install

```sh
mkdir -p /opt/irqf && tar -xf irqf-fw-api2.tar -C /tmp && cp -R /tmp/irqf-fw-api2/. /opt/irqf/
cd /opt/irqf && sha256sum -c SHA256SUMS                     # if available
cp etc/irqf-svcd.conf.example etc/irqf-svcd.conf             # edit state_dir / service_name
bin/irqf-svcd -s <state_dir> -I                              # ONCE, as root: create the state index
```

**Initialise the state index once at installation** (`-I`). The example configuration sets `strict_state = 1`: a state directory without an index is treated as *state lost*, and every registration then starts LATCHED (`record-corrupt`) until an operator has checked the devices and run `-I`. This is how a wiped or unmounted state file system is detected. `sbin/irqf-release.sh install` does this step for you, and also manages versioned releases, upgrades and rollback (`docs/GENERIC_DEPLOYMENT_GUIDE.md` §9).

Any prefix works; set `IRQF_PREFIX` for the scripts. The state directory holds the per-registration fault records (LATCHED state and strikes survive a restart of the service); put it on persistent storage.

## 3. Run

As root (name_attach needs the PATHSPACE ability; ConnectClientInfo identity checks need no extra ability):

```sh
IRQF_PREFIX=/opt/irqf sh /opt/irqf/sbin/irqf-start.sh       # pid file + log in $IRQF_PREFIX/var/run
/opt/irqf/bin/irqf-svcctl info                              # api 2, offered capabilities, instance
IRQF_PREFIX=/opt/irqf sh /opt/irqf/sbin/irqf-stop.sh        # SIGTERM to the recorded pid only
```

`IRQF_SVCD_OPTS="-v"` logs routine history events as well as faults; `-N` disables asynchronous notification (drivers then poll); `-C ncpu:cap_ppm` (or `cpu_budget` in the configuration) enables per-CPU budget admission.

To start it at boot, call `sbin/irqf-boot.sh` from the target's startup script. It waits for the file system holding `state_dir`, then starts the service. Start it before the drivers that register. The boot entry point was tested by hand (`tests/qnx/test_lifecycle.sh`), but **not at a real boot**: no boot configuration of the validation target was modified.

## 4. Integrate a driver

Build against `include/` and `lib/` only — see `share/irqf/examples/irqf_sample_driver/Makefile` and `share/irqf/doc/DRIVER_API_REFERENCE.md`. A driver that cannot reach the service must apply its own fail-safe policy (`IRQF_E_UNAVAIL`).

## 5. Verify the installation

```sh
sudo /opt/irqf/bin/irqf-test-rdi -b /opt/irqf/bin    # starts its own service instance and sample drivers
```

It uses its own service name, state directory and driver paths and removes them at the end. Expected: `irqf-test-rdi: N/N passed, 0 failed`. `tests/qnx/package_install_test.sh` in the source tree automates install → build from the package → start → test → stop → removal.

## 6. Uninstall

Stop the service, remove the prefix. Fault records in `state_dir` are the only other files; keep them if the drivers' LATCHED state must survive a reinstall.
