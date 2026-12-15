# irqf_sample_driver — an independent QNX driver integrated with IRQ-Fence

A separate driver process that **owns its interrupt** and lets IRQ-Fence govern it through the public API only (`include/irqf/*.h` + `libirqf_client`). It uses nothing else from IRQ-Fence.

- `irqf_sample_driver.c` — the driver: resource manager `/dev/irqf-sample/NAME`, event thread, registration (DRIVER_MANAGED), event/service/heartbeat reporting, directive execution through its own operations, fail-safe on service loss, reconnection, clean unregistration.
- `sample_backend.h` — the device interface the driver calls (mask, unmask, source on/off, probe, one service pass, quiesce).
- `sample_backend_synth.c` — **SYNTHETIC** device: a generator thread raises software events. **There is no hardware interrupt in this build.** It exists so that the integration can be exercised on any QNX 8.0 target.
- Hardware backend (optional, Raspberry Pi 4 only): `adapters/rpi4_pl011/sample_backend_pl011.c` — the same driver owns a real PL011 UART interrupt (`build_rpi4.sh` → `out/rpi4/irqf-sample-driver-pl011`).

## Build

From an installed package (headers + library only):

```sh
make IRQF_PREFIX=/opt/irqf                 # static libirqf_client.a
make IRQF_PREFIX=/opt/irqf SHARED=1        # libirqf_client.so.2
```

From the source tree: `sh build/build_framework.sh` → `out/fw/irqf-sample-driver`.

## Run (root: the resource manager and the service need it)

```sh
irqf-svcd -s /var/irqf/state &                       # or sbin/irqf-start.sh
irqf-sample-driver -n demo0 -H 100 -T 50 &            # heartbeat lease 100 ms, service timeout 50 ms
cat /dev/irqf-sample/demo0                            # driver + service view
echo 'storm on'  > /dev/irqf-sample/demo0             # synthetic stuck cause -> QUARANTINED
echo 'storm off' > /dev/irqf-sample/demo0             # -> backoff, probe, trial, ARMED
irqf-svcctl history demo0
kill -TERM %2                                         # mask, source off, unregister
```

Options: `-n NAME` (required) `-s service` `-p path` `-B backend_args` (synthetic: `rate=HZ,svc_us=N,storm=1`) `-m managed|observed` `-H heartbeat_ms` `-T svc_timeout_ms` `-W hold_window_ms` `-S max_strikes` `-K k_defer` `-b backoff_min_ms` `-N` (no notification: poll) `-P prio` `-F safe|ungoverned` (fail policy while the service is unavailable, default `safe`; `docs/QNX_DRIVER_INTEGRATION.md` §D) `-L n` (ungoverned budget: services per 10 ms tick, default 4) `-t` (kernel-trace user markers for latency measurement) `-v`. Exit code 3 = could not start (e.g. the backend's interrupt is owned by another driver, the service refused the registration, or with `-F safe` the service is not running).

Commands and the full contract: `docs/REAL_DRIVER_INTEGRATION.md`, `docs/DRIVER_API_REFERENCE.md`.
