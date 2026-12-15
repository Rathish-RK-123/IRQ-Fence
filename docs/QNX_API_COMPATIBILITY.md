# QNX API compatibility layer

Source: `fw/qnx/irqf_qnx_compat.h` and `.c`. Tool: `irqf-caps`.

IRQ-Fence does not assume that every QNX release, BSP or security policy offers the same facilities. Compatibility is decided in three separate steps, and none of them guesses.

## 1. Version check (compile time)

```c
#if _NTO_VERSION != 800 && !defined(IRQF_ALLOW_UNVERIFIED_QNX)
#error "IRQ-Fence is verified on QNX 8.0.0 (_NTO_VERSION 800) only; ..."
#endif
```

`_NTO_VERSION` comes from the SDK's `<sys/nto_version.h>`. A build for any other release fails unless the integrator defines `IRQF_ALLOW_UNVERIFIED_QNX`. That is a deliberate statement that they will validate it themselves, and the binaries then report `UNVERIFIED` at run time. A non-QNX SDK fails with "not a QNX Neutrino SDK". The portable core (layer A) has no such check because it contains no QNX code.

## 2. Feature detection (compile time)

Features come from macros the SDK headers define, never from a version number where a macro exists.

| Macro | Derived from | Used for | If absent |
|---|---|---|---|
| `IRQF_QNX_HAVE_INTR_EXCLUSIVE` | `_NTO_INTR_FLAGS_EXCLUSIVE` | OWNED attach must be exclusive | **OWNED path refused** (`IRQF_QNX_OWNED_SUPPORTED` = 0; `irqf_qnx_line_attach` returns `ENOTSUP`): sharing a line with an unknown driver is never acceptable |
| `IRQF_QNX_HAVE_INTR_NO_UNMASK` | `_NTO_INTR_FLAGS_NO_UNMASK` | attach masked (G4: no event before the device is set up) | flag omitted; the host masks before enabling the source |
| `IRQF_QNX_HAVE_INTR_TRK_MSK` | `_NTO_INTR_FLAGS_TRK_MSK` | kernel tracks the mask count so the line is unmasked when the process dies | flag omitted |
| `IRQF_QNX_HAVE_TIMER_PRECISE` | `TIMER_PRECISE` | precise token/back-off timers | ordinary timers (tick resolution) |
| `IRQF_QNX_HAVE_REG_EVENTS` | `_NTO_COF_REG_EVENTS` | the client registers its notify event with `MsgRegisterEvent` (QNX 8 secure events) before handing it to the service | the client hands the event over unregistered (the pre-QNX 8 rule). **Unverified**: no such release was tested |
| `IRQF_QNX_HAVE_SCHED_SPORADIC` | `SCHED_SPORADIC` | reported only | - |
| `IRQF_QNX_HAVE_AID_INTERRUPT` | `PROCMGR_AID_INTERRUPT` | reported only | - |
| `IRQF_QNX_HAVE_CHF_PRIVATE` | `_NTO_CHF_PRIVATE` | private channel for the host | ordinary channel |

## 3. Run-time capabilities

`irqf_qnx_caps_probe()` never fails. Whatever it cannot use is reported absent. Every probe cleans up after itself: the I/O-privilege probe runs in a short-lived thread, and the test shm object and timer are removed again.

| Capability | Probe |
|---|---|
| `IRQF_QCAP_CHANNEL` | `ChannelCreate` + `ConnectAttach` + `MsgSendPulse` |
| `IRQF_QCAP_TIMER` / `_TIMER_PRECISE` | `timer_create(CLOCK_MONOTONIC)` with a pulse, with and without `TIMER_PRECISE` |
| `IRQF_QCAP_SHM` | `shm_open` + `mmap` of a private test object, then unlink |
| `IRQF_QCAP_IO_PRIV` | `ThreadCtl(_NTO_TCTL_IO)` in a throw-away thread |
| `IRQF_QCAP_NAME_SVC` | `/dev/name/local` exists |
| `IRQF_QCAP_INTR_ATTACH` | compiled with exclusive `InterruptAttachEvent` |
| `IRQF_QCAP_REG_EVENTS` | compiled with `MsgRegisterEvent` |
| `IRQF_QCAP_ROOT` | effective uid 0 |

It also records the release and version that `uname()` reports, the number of CPUs and the system tick (`ClockPeriod`, read only). The `runtime_matches` flag is true when the running kernel's release starts with the compiled major.minor.

## 4. Requirements and safe failure

Every component states what it needs and refuses to start, with a reason, if something is missing:

| Component | Need | Missing → |
|---|---|---|
| OWNED host (`irqf-host-pl011`, your device host) | `IRQF_QNEED_OWNED` = CHANNEL, TIMER, SHM, IO_PRIV, INTR_ATTACH | exit 1: `requirement 'owned': NOT MET (missing: I/O privilege ...)` |
| synthetic host (`irqf-host-mock`), tests | `IRQF_QNEED_SYNTH` = CHANNEL, TIMER, SHM | exit 1 |
| integration service (`irqf-svcd`) | `IRQF_QNEED_SERVICE` = CHANNEL, TIMER, NAME_SVC | exit 1 |

Measured on the target as qnxuser (`evidence/framework/framework_validation.txt`, T2): `irqf-caps -r owned` → `NOT MET (missing: I/O privilege (ThreadCtl _NTO_TCTL_IO))`, exit 1. As root → met.

## 5. Capability negotiation with drivers

This is separate from OS capabilities. Driver capabilities (`IRQF_DCAP_*`) and service capabilities (`IRQF_SCAP_*`) are negotiated at registration (`QNX_DRIVER_INTEGRATION.md` A.2). A service offers only what is configured *and* supported:
- NOTIFY unless `-N` is given (drivers then poll);
- CPU_BUDGET only with `-C ncpu:cap`.

An unsupported request is refused with `IRQF_E_NOTSUP`. It is never granted partially without saying so.

## 6. Runtime report

```
$ irqf-caps
IRQ-Fence QNX capability report
  compiled for _NTO_VERSION 800 (verified release)
  running on   QNX 8.0.0 2026/06/05-16:21:14EDT RaspberryPi4B (matches compiled release)
  cpus 4, system tick 1000000 ns
  compile-time: INTR_EXCLUSIVE=1 INTR_NO_UNMASK=1 INTR_TRK_MSK=1 TIMER_PRECISE=1 SCHED_SPORADIC=1 REG_EVENTS=1 AID_INTERRUPT=1 CHF_PRIVATE=1
  yes channel+pulses
  ...
```

`irqf-test-qnx` prints it as its first test. The hosts and `irqf-svcd` run the same probe at start-up and print only a failed requirement.

## 7. Other architectures and releases (hardening pass)

`tests/check_cross_compile.sh` runs on the QNX 8.0.0 target, with its own clang and the installed headers, which carry variants for aarch64, arm, x86 and x86_64. It compiles every generic source with `-Werror` for each target triple and checks the public API and wire-protocol structure layouts against the native AArch64 layout (`tests/abi/`, 56 `_Static_assert`s).

| Target | Result |
|---|---|
| `x86_64-pc-qnx8.0.0` | 25/25 sources compile; layout SAME. **Compile-only**: nothing was linked or run |
| `i386-pc-qnx8.0.0` | the QNX 8.0 headers refuse the target ("Endian not defined"): not supported by QNX 8.0 |
| ARMv7 | the compiler has no ARMv7 QNX target: BLOCKED |

The version guard of §1 is unchanged. No other QNX release was available, so no other release's API was checked.

**Interfaces added in this pass**

| Interface | Header | Use |
|---|---|---|
| `TraceEvent(_NTO_TRACE_INSERTSUSEREVENT, ...)` | `<sys/trace.h>` | sample driver `-t`: user markers for the kernel-trace latency measurement |
| `clock_gettime(CLOCK_PROCESS_CPUTIME_ID)` | `<time.h>` | service CPU time. `getrusage` reports `ru_stime = 0` and `ru_maxrss = 0` on QNX 8.0.0, so it is not used |
| `SYSPAGE_ENTRY(qtime)->cycles_per_sec` | `<sys/syspage.h>` | converts `ClockCycles()` to ns |
| `name_open()` before `name_attach()` | `<sys/dispatch.h>` | refuses a duplicate service instance |
| tracelogger `.kev` format (16-byte events, class/event/CPU in the header word) | decoded by `tools/irqf_kev_latency.c` | there is no `traceprinter` or `libtraceparser` on the image (L-45) |