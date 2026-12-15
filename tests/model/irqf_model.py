"""
irqf_model.py - executable reference model of core/irqf_bucket.c and core/irqf_fsm.c.

WHAT THIS IS: a line-by-line Python port of the C policy code, run with the
same scenarios as tests/test_core.c. It exists because no C compiler is
available on the build host. It checks the ALGORITHM, not the C code:
a pass here is NOT evidence that the C compiles or behaves the same, and it
is never reported as a C host test. Classification: HOST_TEST (model).

Run:  python -I tests/model/irqf_model.py
"""
import sys

US = 1_000
MS = 1_000_000

ARMED, DEFERRED, QUARANTINED, PROBING, LATCHED, STOPPING = range(6)
NAMES = ["ARMED", "DEFERRED", "QUARANTINED", "PROBING", "LATCHED", "STOPPING"]
PRODUCTIVE, IDLE, HAL_ERROR = range(3)
R_NONE, R_DEFER, R_STUCK, R_HAL, R_PROBE, R_CRASH, R_CORRUPT, R_OPER = range(8)
A_MASK, A_SOURCE_OFF, A_PROBE, A_SERVICE, A_SOURCE_ON, A_UNMASK, A_ARM, A_DISARM, \
    A_SAVE, A_CLR, A_DETACH = (1 << i for i in range(11))


class Bucket:
    def __init__(self, tau, burst, now):
        assert tau > 0 and burst > 0
        self.tau, self.burst, self.tokens, self.epoch = tau, burst, burst, now

    def _refill(self, now):
        if now <= self.epoch:
            return
        k = (now - self.epoch) // self.tau
        if k == 0:
            return
        if self.tokens + k >= self.burst:
            self.tokens, self.epoch = self.burst, now
        else:
            self.tokens += k
            self.epoch += k * self.tau

    def take(self, now):
        self._refill(now)
        if self.tokens == 0:
            return False
        self.tokens -= 1
        return True

    def next_token(self, now):
        self._refill(now)
        return now if self.tokens else self.epoch + self.tau

    def reset(self, now):
        self.tokens, self.epoch = self.burst, now


def cfg_defaults():
    return dict(tau=250 * US, burst=4, k_defer=8, hold_window=20 * MS, stuck_limit=16, backoff_min=100 * MS,
                backoff_max=5000 * MS, probe=100 * MS, clean=60000 * MS, max_strikes=5,
                crash_limit=3)


class Act:
    def __init__(self):
        self.flags, self.deadline = 0, 0


class Fsm:
    def __init__(self):
        self.c = None

    # helpers -------------------------------------------------------------
    def _enter(self, s, now):
        if self.state != s:
            self.last_transition = now
        if s == ARMED and self.state != ARMED:
            self.armed_since = now
        self.state = s

    def _unmask(self, a):
        if self.kmask == 0:
            self.u1_violations += 1
            return
        self.kmask -= 1
        a.flags |= A_UNMASK

    def _arm(self, a, dl):
        dl = dl or 1
        self.deadline = dl
        a.flags |= A_ARM
        a.flags &= ~A_DISARM
        a.deadline = dl

    def _disarm(self, a):
        if self.deadline:
            self.deadline = 0
            a.flags |= A_DISARM

    def _backoff(self):
        b = self.c["backoff_min"]
        i = 1
        while i < self.strikes and b < self.c["backoff_max"]:
            b *= 2
            i += 1
        return min(b, self.c["backoff_max"])

    def _clean(self, a, now):
        if (self.state == ARMED and (self.strikes or self.crashes)
                and now >= self.armed_since and now - self.armed_since >= self.c["clean"]):
            self.strikes = self.crashes = 0
            self.last_reason = R_NONE
            self.armed_since = now
            a.flags |= A_SAVE

    def _quarantine(self, a, now, why):
        self._disarm(a)
        self.in_service = self.sentinel = False
        self.probe_end = 0
        self.hold_count = self.unprod_run = 0
        self.strikes += 1
        self.last_reason = why
        self.ctr["quarantines"] += 1
        a.flags |= A_SOURCE_OFF | A_SAVE
        if self.kmask == 0:
            self.kmask = 1
            a.flags |= A_MASK
        if self.strikes >= self.c["max_strikes"]:
            self._enter(LATCHED, now)
            return
        self._enter(QUARANTINED, now)
        self._arm(a, now + self._backoff())

    def _governed(self, a, now):
        if self.bucket.take(now):
            self.ctr["passes"] += 1
            self.in_service = True
            a.flags |= A_SERVICE
            return
        self.ctr["holds"] += 1
        # DD-04r: holds counted in a window (mirrors core/irqf_fsm.c)
        if self.hold_count == 0 or now - self.hold_win_start > self.c["hold_window"]:
            self.hold_win_start, self.hold_count = now, 0
        self.hold_count += 1
        if self.hold_count >= self.c["k_defer"]:
            self._quarantine(a, now, R_DEFER)
            return
        self.resume = self.state
        self._enter(DEFERRED, now)
        self._arm(a, self.bucket.next_token(now))

    # entry points ----------------------------------------------------------
    def start(self, c, now, strikes=0, crashes=0, latched=False):
        a = Act()
        self.c = dict(c)
        self.bucket = Bucket(c["tau"], c["burst"], now)
        self.kmask, self.in_service, self.hold_count, self.unprod_run = 1, False, 0, 0
        self.hold_win_start = now
        self.strikes, self.crashes, self.last_reason = strikes, crashes, R_NONE
        self.deadline, self.armed_since, self.last_transition = 0, now, now
        self.resume, self.probe_end, self.sentinel = ARMED, 0, False
        self.u1_violations = 0
        self.ctr = dict(irqs=0, passes=0, holds=0, quarantines=0, probes=0, stale=0,
                        early=0, unproductive=0, sentinel=0)
        self.state = ARMED
        if latched or crashes >= c["crash_limit"] or strikes >= c["max_strikes"]:
            self.last_reason = R_OPER if latched else R_CRASH
            self.state = LATCHED
            if not latched:
                a.flags |= A_SAVE
            return a
        a.flags |= A_SOURCE_ON
        self._unmask(a)
        return a

    def on_irq(self, now):
        a = Act()
        self.ctr["irqs"] += 1
        self.kmask += 1
        self._clean(a, now)
        if self.state in (ARMED, PROBING) and not self.in_service:
            self.sentinel = False
            self._governed(a, now)
        return a

    def on_serviced(self, now, r):
        a = Act()
        if not self.in_service:
            return a
        self.in_service = False
        sentinel, self.sentinel = self.sentinel, False
        if r == HAL_ERROR:
            self._quarantine(a, now, R_HAL)
            return a
        if r == IDLE and not sentinel:
            self.ctr["unproductive"] += 1
            self.unprod_run += 1
            if self.unprod_run >= self.c["stuck_limit"]:
                self._quarantine(a, now, R_STUCK)
                return a
        elif r == PRODUCTIVE:
            self.unprod_run = 0
        if self.state == PROBING:
            if now >= self.probe_end:
                self.probe_end = 0
                self._disarm(a)
                self._enter(ARMED, now)
            elif self.deadline != self.probe_end:
                self._arm(a, self.probe_end)
        self._unmask(a)
        return a

    def on_timer(self, now):
        a = Act()
        if self.deadline == 0:
            self.ctr["stale"] += 1
            return a
        if now < self.deadline:
            self.ctr["stale"] += 1
            self._arm(a, self.deadline)
            return a
        self.deadline = 0
        if self.state == DEFERRED:
            if self.bucket.take(now):
                self.ctr["passes"] += 1
                self._enter(self.resume, now)
                self.in_service = True
                a.flags |= A_SERVICE
            else:
                self.ctr["early"] += 1
                self._arm(a, self.bucket.next_token(now))
        elif self.state == QUARANTINED:
            self.ctr["probes"] += 1
            a.flags |= A_PROBE
        elif self.state == PROBING:
            if now >= self.probe_end:
                self.probe_end = 0
                self._enter(ARMED, now)
        else:
            self.ctr["stale"] += 1
        return a

    def on_probe(self, now, ok):
        a = Act()
        if self.state not in (QUARANTINED, LATCHED):
            return a
        if not ok:
            if self.state == QUARANTINED:
                self._quarantine(a, now, R_PROBE)
            return a
        if self.state == LATCHED:
            self.strikes = self.crashes = 0
            self.last_reason = R_NONE
            a.flags |= A_CLR
        self.bucket.reset(now)
        self.hold_count = self.unprod_run = 0
        self.probe_end = now + self.c["probe"]
        self._enter(PROBING, now)
        self._arm(a, self.probe_end)
        a.flags |= A_SOURCE_ON
        self._unmask(a)
        return a

    def on_sentinel(self, now):
        a = Act()
        self._clean(a, now)
        if self.state == ARMED and not self.in_service and self.kmask == 0:
            self.kmask = 1
            a.flags |= A_MASK
            self.ctr["sentinel"] += 1
            self.sentinel = True
            self._governed(a, now)
            if not a.flags & A_SERVICE:
                self.sentinel = False
        return a

    def on_reset(self, now):
        a = Act()
        if self.state == LATCHED:
            self.ctr["probes"] += 1
            a.flags |= A_PROBE
        return a


# ---------------------------------------------------------------------------
# scenarios (mirror tests/test_core.c)
# ---------------------------------------------------------------------------
results = []


def check(name, cond, detail=""):
    results.append((name, bool(cond), detail))


class Rig:
    def __init__(self):
        self.f = Fsm()
        self.t = 0
        self.masks = self.unmasks = 0
        a = self.f.start(cfg_defaults(), 0)
        assert a.flags & A_UNMASK

    def run(self, a, svc=PRODUCTIVE, probe_ok=True):
        while a.flags:
            nxt = Act()
            if a.flags & A_MASK:
                self.masks += 1
            if a.flags & A_UNMASK:
                self.unmasks += 1
            if a.flags & A_SERVICE:
                nxt = self.f.on_serviced(self.t, svc)
            if a.flags & A_PROBE:
                nxt = self.f.on_probe(self.t, probe_ok)
            a = nxt

    def storm_until(self, states, c=30 * US):
        while self.f.state not in states:
            self.run(self.f.on_irq(self.t))
            self.t += c
            if self.f.state == DEFERRED:
                self.t = self.f.deadline
                self.run(self.f.on_timer(self.t))
                self.t += c


def t1_bucket_bound():
    b = Bucket(250 * US, 4, 0)
    grants = [t for t in range(0, 100 * MS + 1, 10 * US) if b.take(t)]
    D = 10 * MS
    worst, j = 0, 0
    for i in range(len(grants)):
        while j < len(grants) and grants[j] <= grants[i] + D:
            j += 1
        worst = max(worst, j - i)
    bound = 4 + D // (250 * US) + 1
    check("T1 bucket window bound", worst <= bound,
          f"{len(grants)} grants/100ms, worst 10ms window={worst}, bound(+1)={bound}, proposal bound(+2)={bound+1}")
    # also: random arrival pattern
    import random
    rnd = random.Random(1234)
    b = Bucket(250 * US, 4, 0)
    t, g = 0, []
    while t < 1000 * MS:
        t += rnd.choice([1 * US, 5 * US, 50 * US, 300 * US, 2 * MS])
        if b.take(t):
            g.append(t)
    worst, j = 0, 0
    for i in range(len(g)):
        while j < len(g) and g[j] <= g[i] + D:
            j += 1
        worst = max(worst, j - i)
    check("T1 bucket bound, random arrivals 1 s", worst <= bound, f"worst={worst} bound={bound}")


def g2_bucket():
    b = Bucket(250 * US, 1, MS)
    ok = b.take(MS) and not b.take(MS + 249 * US) and b.next_token(MS + 249 * US) == MS + 250 * US \
        and b.take(MS + 250 * US) and not b.take(MS)
    check("G2 no early token / clock backwards", ok)


def t2_stuck():
    r = Rig()
    r.storm_until((QUARANTINED,))
    f = r.f
    check("T2 stuck source quarantined <= 10 ms (E1 target)",
          f.state == QUARANTINED and f.last_reason == R_DEFER and r.t <= 10 * MS and f.kmask == 1
          and f.u1_violations == 0,
          f"quarantined at {r.t/1e6:.3f} ms after onset (proposal host model: 2.02 ms); "
          f"passes={f.ctr['passes']} holds={f.ctr['holds']}")


def t2_stuck_coarse_tick():
    r = Rig()
    while r.f.state != QUARANTINED:
        r.run(r.f.on_irq(r.t))
        r.t += 30 * US
        if r.f.state == DEFERRED:
            r.t = (r.f.deadline // MS + 1) * MS   # timer fires on the next 1 ms tick
            r.run(r.f.on_timer(r.t))
            r.t += 30 * US
    check("T2 stuck source with 1 ms timer tick (S1 hardware condition)",
          r.f.last_reason == R_DEFER and r.t <= 10 * MS and r.f.u1_violations == 0,
          f"quarantined at {r.t/1e6:.3f} ms; passes={r.f.ctr['passes']} holds={r.f.ctr['holds']}")


def strikes_latch():
    r = Rig()
    backoffs = []
    for _ in range(5):
        r.storm_until((QUARANTINED, LATCHED))
        if r.f.state == LATCHED:
            break
        backoffs.append(r.f.deadline - r.f.last_transition)  # measured from quarantine entry
        r.t = r.f.deadline
        r.run(r.f.on_timer(r.t))
    f = r.f
    check("5 strikes -> LATCHED, backoff 100/200/400/800 ms",
          f.state == LATCHED and f.strikes == 5 and backoffs == [100 * MS, 200 * MS, 400 * MS, 800 * MS]
          and f.u1_violations == 0, f"backoffs(ms)={[b//MS for b in backoffs]} latched at t={r.t/1e6:.1f} ms")
    a = f.on_reset(r.t)
    a2 = f.on_probe(r.t, True)
    check("operator RESET from LATCHED -> PROBING, strikes cleared",
          a.flags & A_PROBE and f.state == PROBING and f.strikes == 0 and a2.flags & A_CLR)


def probe_and_clean():
    r = Rig()
    r.run(r.f.on_irq(r.t), HAL_ERROR)
    ok1 = r.f.state == QUARANTINED and r.f.last_reason == R_HAL
    r.t = r.f.deadline
    r.run(r.f.on_timer(r.t))
    ok2 = r.f.state == PROBING
    r.t = r.f.deadline
    r.f.on_timer(r.t)
    ok3 = r.f.state == ARMED and r.f.strikes == 1
    r.t += 60000 * MS
    a = r.f.on_sentinel(r.t)
    ok4 = r.f.strikes == 0 and a.flags & A_SAVE
    r.run(a, IDLE)
    check("HAL error -> QUARANTINED -> PROBING -> ARMED; 60 s clean clears strikes",
          ok1 and ok2 and ok3 and ok4 and r.f.u1_violations == 0)


def failed_probe():
    r = Rig()
    r.run(r.f.on_irq(r.t), HAL_ERROR)
    r.t = r.f.deadline
    r.run(r.f.on_timer(r.t), PRODUCTIVE, False)
    check("failed probe is a strike", r.f.state == QUARANTINED and r.f.strikes == 2
          and r.f.last_reason == R_PROBE)


def unproductive():
    r = Rig()
    for _ in range(16):
        if r.f.state != ARMED:
            break
        r.run(r.f.on_irq(r.t), IDLE)
        r.t += MS
    check("16 unproductive passes -> QUARANTINED(STUCK)",
          r.f.state == QUARANTINED and r.f.last_reason == R_STUCK)


def sentinel_u1():
    r = Rig()
    for _ in range(100):
        r.t += 50 * MS
        r.run(r.f.on_sentinel(r.t), IDLE)
    f = r.f
    check("I5 sentinel on quiet line: no false quarantine, U1 balanced",
          f.state == ARMED and f.ctr["sentinel"] == 100 and r.masks == 100 and r.unmasks == 100
          and f.kmask == 0 and f.u1_violations == 0, f"masks={r.masks} unmasks={r.unmasks}")


def n1_stale():
    r = Rig()
    for _ in range(5):
        r.run(r.f.on_irq(r.t))
    ok = r.f.state == DEFERRED
    dl = r.f.deadline
    a = r.f.on_timer(dl - 1)
    ok = ok and r.f.ctr["stale"] == 1 and a.flags & A_ARM and a.deadline == dl
    a = r.f.on_timer(dl)
    ok = ok and a.flags & A_SERVICE
    r.run(a)
    a = r.f.on_timer(dl + 5)
    ok = ok and a.flags == 0 and r.f.ctr["stale"] == 2
    check("N1 deadline matching: early/stale pulses counted and ignored", ok)


def legit_traffic():
    # 115200 baud, RX trigger 8 bytes -> one IRQ per ~0.69 ms; must never hold
    r = Rig()
    period = int(8 * 10 / 115200 * 1e9)
    for _ in range(14400):           # ~10 s
        r.run(r.f.on_irq(r.t))
        r.t += period
    f = r.f
    check("legitimate 115200-baud traffic: no holds, no quarantine",
          f.state == ARMED and f.ctr["holds"] == 0 and f.ctr["quarantines"] == 0,
          f"irqs={f.ctr['irqs']} period={period/1000:.0f} us")


def burst_traffic():
    # short burst at 10 kHz for 1 ms then quiet: absorbed by B, no quarantine
    r = Rig()
    for i in range(10):
        r.run(r.f.on_irq(r.t))
        r.t += 100 * US
        if r.f.state == DEFERRED:
            r.t = max(r.t, r.f.deadline)
            r.run(r.f.on_timer(r.t))
    check("short 10 kHz burst (1 ms) absorbed without quarantine",
          r.f.state == ARMED and r.f.ctr["quarantines"] == 0,
          f"holds={r.f.ctr['holds']}")


def budget():
    c = cfg_defaults()
    n = c["burst"] + (10 * MS) // c["tau"] + 2
    d = n * (30 * US + 10 * US)
    check("start-up budget check (B+T_s/tau+2)(c+c_o) <= C_s", d == 1840 * US and d <= 2 * MS,
          f"N={n} demand={d/1e6:.2f} ms")


def crc():
    crc = 0xFFFF
    for byte in b"123456789":
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    check("CRC-16/CCITT-FALSE check value 0x29B1", crc == 0x29B1, f"0x{crc:04X}")


def main():
    for fn in (t1_bucket_bound, g2_bucket, t2_stuck, t2_stuck_coarse_tick, strikes_latch, probe_and_clean, failed_probe,
               unproductive, sentinel_u1, n1_stale, legit_traffic, burst_traffic, budget, crc):
        fn()
    fails = 0
    for name, ok, detail in results:
        print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  [{detail}]" if detail else ""))
        fails += not ok
    print(f"{len(results) - fails} passed, {fails} failed  (Python model of the C policy; not the C code)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
