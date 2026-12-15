# IRQ-Fence driver API reference (API version 2)

Public headers: `include/irqf/irqf_api.h` (portable types), `include/irqf/irqf_client.h` (QNX client calls), `include/irqf/irqf_names.h` (state/reason/history names for logs). Library: `libirqf_client.a` or `libirqf_client.so.2`. A driver needs nothing else from IRQ-Fence (`examples/qnx/irqf_sample_driver/Makefile` builds from an installed package only).

Contract and rationale: `docs/QNX_DRIVER_INTEGRATION.md`. Worked example and validation: `docs/REAL_DRIVER_INTEGRATION.md`.

## 1. Conventions

- Every call returns `>= 0` on success or a negative `IRQF_E_*` code. Calls that can produce work return **directive bits** (`IRQF_D_*`) as their non-negative value; `pending` (optional out-parameter) is the number of directive sets still queued for that registration.
- `h` is the registration handle from `irqf_client_register()`. It is opaque; it carries a generation and the service instance, so a handle from before an unregister, an adoption or a service restart is stale (`IRQF_E_NOENT`).
- One `irqf_client_t` may be shared by threads. The directives of one registration must be executed by one thread at a time (the registration's owner thread).
- Every call is one bounded synchronous `MsgSendv` to a local server. If the service is gone the call returns `IRQF_E_UNAVAIL`; it never blocks on another driver.

## 2. Connection

| Call | Description |
|---|---|
| `int irqf_client_open(irqf_client_t **c, const char *svc)` | `name_open()` the service (`NULL` = `"irqf/svc"` → `/dev/name/local/irqf/svc`). `IRQF_E_UNAVAIL` if not running. |
| `int irqf_client_reconnect(irqf_client_t *c)` | Re-open the same name after `IRQF_E_UNAVAIL` (service restart). Old handles are invalid; register again — the fault record restores strikes and LATCHED. |
| `void irqf_client_close(irqf_client_t *c)` | Close. Registrations of this connection become DEAD (disconnect) unless unregistered first. |
| `int irqf_client_info(c, irqf_svc_info_t *o)` | `api_version`, offered `scaps`, `reg_max`/`reg_used`, `os_version` (`_NTO_VERSION` built for), `sentinel_ms`, `instance` (changes on every service start). |

## 3. Registration and capability negotiation

`int irqf_client_register(c, const irqf_reg_req_t *q, irqf_reg_rep_t *rep)`

| Request field | Meaning |
|---|---|
| `api_version` | must be `IRQF_API_VERSION` (2); otherwise `IRQF_E_VERSION` |
| `name` | `[A-Za-z0-9_.-]`, < 32 chars, unique per service instance |
| `mode` | `IRQF_MODE_DRIVER_MANAGED` (enforced) or `IRQF_MODE_OBSERVED` (advisory). `OWNED` → `IRQF_E_NOTSUP` (the service never takes an interrupt) |
| `dcaps` | what the driver can do: `MASK_LINE`, `SOURCE_CTL`, `PROBE`, `SVC_REPORT`, `ADMISSION`, `NOTIFY`, `HEARTBEAT` |
| `want_scaps` | what the driver requires: `ACCOUNTING`, `ADMISSION`, `QUARANTINE`, `LATCH`, `TELEMETRY`, `NOTIFY`, `CPU_BUDGET`, `HEALTH` |
| `flags` | `IRQF_RF_ALLOW_DEGRADE`: accept OBSERVED if DRIVER_MANAGED is impossible |
| `cpu`, `cls`, `cost_ns` | per-CPU budget admission (only with `CPU_BUDGET`) |
| `tau_ns`, `burst`, `k_defer`, `hold_window_ns`, `stuck_limit`, `max_strikes`, `backoff_min_ns`, `backoff_max_ns`, `probe_ns` | policy; 0 = framework default (tau 250 µs, burst 4, k_defer 8, hold window 20 ms, 5 strikes) |
| `heartbeat_ns` | liveness lease (API 2): needs `DCAP_HEARTBEAT` + `SCAP_HEALTH`, ≥ 1 ms |
| `svc_timeout_ns` | longest a SERVICE/PROBE directive may stay unreported (API 2): needs `SCAP_HEALTH`, ≥ 1 ms |

Negotiation rules: unknown bits → `IRQF_E_NOTSUP`/`IRQF_E_INVAL`; a `want_scaps` bit this instance does not offer → `IRQF_E_NOTSUP`; DRIVER_MANAGED needs (`MASK_LINE` or `SOURCE_CTL`) and `SVC_REPORT` and `ADMISSION`; OBSERVED may not want `ADMISSION`/`QUARANTINE`; `heartbeat_ns` without `DCAP_HEARTBEAT` → `IRQF_E_INVAL`; `DCAP_HEARTBEAT` without `heartbeat_ns` is simply not granted. Directives are filtered by the granted `dcaps`.

Reply: `status`, `handle`, granted `mode`/`dcaps`/`scaps`, `state` at registration (LATCHED if a fault record says so), first `directives` (normally `SOURCE_ON | UNMASK`; none if LATCHED), `reason` of a restored latch.

Identity: the service reads the caller's pid and effective uid with `ConnectClientInfo()` — they are not self-declared. A name held by a live owner → `IRQF_E_EXIST`. A DEAD registration is adopted (strikes, crashes, latch, history kept) only by the same uid or by root; otherwise `IRQF_E_PERM`.

`int irqf_client_unregister(c, h)` — clean exit; strikes and latch are persisted. Owner only.

## 4. Reporting (owner only, else `IRQF_E_PERM`)

| Call | When | Returns / effect |
|---|---|---|
| `irqf_client_event(c, h, &pending)` | every interrupt event (line delivered masked) | admission: `SERVICE` (and the rest of the set), or 0 = held (line stays masked) |
| `irqf_client_service_done(c, h, result, dur_ns, &pending)` | after each granted SERVICE pass | `result` = `IRQF_SVC_RES_PRODUCTIVE/IDLE/HAL_ERROR`; follow-up directives (e.g. `UNMASK`) |
| `irqf_client_probe_done(c, h, ok, &pending)` | after PROBE | ok → PROBING trial → ARMED; fail → next strike / LATCHED |
| `irqf_client_fault(c, h, kind, latch)` | driver diagnosed a fault | `IRQF_FAULT_STORM` → reason `driver-storm`; `HAL` → `hal-error`; `TIMEOUT` → `device-timeout`; `latch` = latch at once |
| `irqf_client_health(c, h, health, code)` | health change | `DEGRADED` recorded; `FAILED` = device fault |
| `irqf_client_heartbeat(c, h, &pending)` | at least once per `heartbeat_ns` (API 2) | renews the lease; any report also renews it |
| `irqf_client_directive_failed(c, h, dirs, code, &pending)` | an operation could not be carried out (API 2) | MASK or SOURCE_OFF failed → **LATCHED** (cannot contain); PROBE failed → failed probe; SERVICE failed → HAL error; others → quarantine |
| `irqf_client_poll(c, h)` | on the notify pulse, or periodically when polling | next queued directive set, 0 = none |
| `irqf_client_notify(c, h, &ev)` | once after registering | `MsgRegisterEvent()` + asynchronous delivery of `ev` when directives are queued; `IRQF_E_NOTSUP` if the service runs with `-N` |

A report with no matching outstanding directive returns `IRQF_E_PROTO` and counts a protocol violation; 8 consecutive violations quarantine the registration (reason `contract`). A report that arrives after its directive timed out is accepted and counted as a late report (not a violation).

## 5. Executing directives

```c
typedef struct { int (*mask)(void*); int (*unmask)(void*); int (*source_off)(void*);
                 int (*source_on)(void*); int (*probe)(void*); int (*service)(void*); } irqf_drv_ops_t;
int irqf_client_execute(c, h, int dirs, const irqf_drv_ops_t *ops, void *ctx, irqf_exec_stats_t *st);
```

Runs `dirs` in bit order — `MASK`, `SOURCE_OFF`, `PROBE`, `SERVICE`, `SOURCE_ON`, `UNMASK` — on the driver's own operations; reports PROBE/SERVICE results (with the measured service duration); reports failed operations with `irqf_client_directive_failed()`; follows every directive set those reports return. `ADVISORY` sets are not executed. Operation return values: `mask`/`unmask`/`source_off`/`source_on` 0 = done, -1 = failed (must be idempotent; QNX `InterruptMask` nests, keep your own flag); `probe` 1 healthy / 0 failed / -1 could not run; `service` an `IRQF_SVC_RES_*` / -1. A `NULL` operation that is directed counts as failed. `st` accumulates `sets`, `services`, `probes`, `failures`, `advisories`, `failed_bits`, `svc_ns_last`.

## 6. Operator and telemetry

| Call | Who | Description |
|---|---|---|
| `irqf_client_quarantine(c, h, latch)` | owner or root | operator quarantine (history OPERATOR detail 1) |
| `irqf_client_recover(c, h)` | owner or root | LATCHED → PROBE through the owner's own probe (needs a live owner) |
| `irqf_client_tele(c, h, &t)` | anyone | `irqf_reg_tele_t` snapshot (counters below) |
| `irqf_client_lookup(c, name, &h)`, `irqf_client_list(c, out, max, &n)` | anyone | find registrations |
| `irqf_client_history(c, h, out, max, &n)` | anyone | fault history, oldest first, up to `IRQF_HIST_MAX` (16) entries |

Telemetry (API 2 additions): `live`, `owner_pid`, `owner_uid`, `hist_n`, `heartbeats`, `hb_missed`, `svc_timeouts`, `directive_failures`, `disconnects`, `recoveries`, `registrations`, `late_reports`, `hb_age_ns`; plus the API 1 counters (`events`, `passes`, `holds`, `quarantines`, `probes`, `svc_reports`, `svc_ns_total`, `svc_ns_max`, `over_cost`, `proto_violations`, `unadmitted`, `faults`, `dropped`, `strikes`, `crashes`, `health`).

`irqf-svcctl -n SVC {info|list|tele NAME|history NAME|quarantine NAME|recover NAME}` is the command-line front end.

## 7. Fault history kinds

Each kind is kept distinct so that different failures are never confused:

| Kind | Recorded when |
|---|---|
| `DRIVER_CRASH` | the connection was lost while a SERVICE or PROBE directive was outstanding (device evidence, `crashes++`, 3 latch) |
| `DISCONNECT` | the connection was lost while idle, without unregistering (not evidence) |
| `SVC_TIMEOUT` | a SERVICE (or PROBE) directive stayed unreported longer than `svc_timeout_ns` → quarantine (reason `svc-timeout`) / failed probe |
| `HEARTBEAT_MISSED` / `HEARTBEAT_RESUMED` | no report within `heartbeat_ns` → quarantine (reason `heartbeat`), one strike per episode / reports resumed |
| `DRIVER_STORM` | the driver itself reported a storm (`IRQF_FAULT_STORM`) |
| `DEVICE_FAULT` | the driver reported a device fault (`HAL`, `TIMEOUT`, health `FAILED`) |
| `DIRECTIVE_FAILED` | the driver could not carry out a directive (detail = bits) |
| `CONTRACT` | repeated protocol violations |
| `QUARANTINED`, `LATCHED`, `PROBING`, `RECOVERED` | state changes (reason attached; a bucket-detected storm has reason `defer-limit`) |
| `OPERATOR`, `REGISTERED`, `HEALTH`, `LATE_REPORT` | operator action, (re-)registration / adoption, health change, report after its timeout |

## 8. Errors

| Code | Meaning | Driver behaviour |
|---|---|---|
| `IRQF_E_INVAL` (-1) | malformed request | fix the request |
| `IRQF_E_NOTSUP` (-2) | capability/mode refused | do not pretend to be governed (or re-register without that capability) |
| `IRQF_E_NOSPC` (-3) | 32 registrations in use | configuration error |
| `IRQF_E_EXIST` (-4) | name owned by a live driver | configuration error |
| `IRQF_E_NOENT` (-5) | unknown or stale handle | re-register (after a service restart) |
| `IRQF_E_PERM` (-6) | not the owner / not the same uid / not root | operator error or bug |
| `IRQF_E_BUDGET` (-7) | per-CPU budget refused | do not enable the device |
| `IRQF_E_STATE` (-8) | not valid in this state | — |
| `IRQF_E_PROTO` (-9) | report without a matching directive | bug in the driver's state machine |
| `IRQF_E_UNAVAIL` (-10) | service gone | own fail-safe state; `irqf_client_reconnect()` and register again |
| `IRQF_E_VERSION` (-11) | API mismatch | do not register |

`irqf_strerror(e)` gives the text. `irqf_state_str()`, `irqf_reason_str()`, `irqf_hist_str()`, `irqf_mode_str()` (`irqf_names.h`) give names for logs.

## 9. When the service is unavailable, and failed directives (hardening pass)

The API is unchanged in this pass, at API version 2.
- **Service unavailable.** `irqf_client_open` and every other call return `IRQF_E_UNAVAIL` while no service is running. The driver must then apply its own fail policy: `safe` masks, `ungoverned` runs with a local budget. See `QNX_DRIVER_INTEGRATION.md` §D for the two policies of the sample driver.
- **Failed directive.** `irqf_client_directive_failed(c, h, dirs, code, &pending)` must be called whenever MASK, SOURCE_OFF, PROBE or SERVICE could not be carried out. A failed MASK or SOURCE_OFF **latches** the registration (reason `directive-failed`), because a line that cannot be contained is never reported as contained. In OBSERVED mode the failure is only recorded.
- **Table full.** A 33rd registration on one service returns `IRQF_E_NOSPC` (`irqf-test-rdi` T26).