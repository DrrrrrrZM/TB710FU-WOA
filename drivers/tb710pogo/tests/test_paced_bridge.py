#!/usr/bin/env python3
"""v1.0.0.10 source contract + deterministic model of the 125Hz paced FIFO.

The kernel scheduler runs on the worker thread; this host check verifies the
actual C contract strings/ordering and models the same one-item-per-8ms-tick
FIFO rules to expose expected sequences/intervals before on-target diag.
"""
import pathlib
import sys

port = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".").resolve()
full_src = (port / "pogo.c").read_text(encoding="utf-8")
# Ignore the disabled 1010/1011 worker-poll scheduler when checking the
# current implementation; otherwise old strings could satisfy a contract.
_ds = full_src.index("#if 0 /* v1.0.0.10/1011")
_de = full_src.index("#endif /* old worker-poll driven scheduler */", _ds)
src = full_src[:_ds] + full_src[_de + len("#endif /* old worker-poll driven scheduler */"):]
diag_h = (port / "pogo_diag.h").read_text(encoding="utf-8")
diag_c = (port / "pogo_diag.c").read_text(encoding="utf-8")
touch_c = (port / "pogo_touch.c").read_text(encoding="utf-8")

def require(text, needle, label):
    if needle not in text:
        raise SystemExit(f"FAIL source contract {label}: missing {needle!r}")

start = src.index("static VOID PogoTouchEvent(")
end = src.index("static VOID PogoRepeatTick(", start)
touch = src[start:end]
require(touch, "item.Kind = POGO_PTP_KIND_RAW;", "raw canonical producer")
require(touch, "removal.Kind = POGO_PTP_KIND_REMOVAL;", "removal producer")
require(touch, "PogoTouchBuildFollowupReport(report, 0ULL, removal.Report);", "canonical removal built from release")
require(touch, "removal.Critical = 1u;", "removal critical")
require(touch, "if (removal.TipCount != 0) {", "v1.0.0.18 suppress only count0 removal")
if touch.index("if (removal.TipCount != 0) {") > touch.index("PogoPtpSchedEnqueue(E, &removal)"):
    raise SystemExit("FAIL v1.0.0.18 removal enqueue is not guarded by non-empty TipCount")
require(touch, "item.Critical = critical ? 1u : 0u;", "raw critical flag")
if "PogoPushReportTraced" in touch or "PogoVhfTrySubmit" in touch:
    raise SystemExit("FAIL producer still submits PTP directly outside paced FIFO")
if touch.index("PogoPtpSchedEnqueue(E, &item)") > touch.index("PogoPtpSchedEnqueue(E, &removal)"):
    raise SystemExit("FAIL removal enqueued before its release")
require(touch, "PogoTouchRawHasRelease", "explicit release detection")
require(touch, "PogoTouchActiveLost", "implicit release detection")
require(src, "#define POGO_PTP_FIFO_CAP       256u", "FIFO capacity")
active_start = src.index("static VOID PogoPtpSchedulerServiceTick(")
active_end = src.index("static VOID PogoPtpTickCallback(", active_start)
active = src[active_start:active_end]
require(active, "item = S->Items[S->Head];\n        PogoPtpSchedRemoveAtLocked(S, 0);",
        "strict FIFO: active scheduler pops only the head")
if "ULONG pick" in active or "S->Items[(S->Head + pick)" in active:
    raise SystemExit("FAIL source contract: critical-priority forward selection remains")
if "pendingMovement" in src:
    raise SystemExit("FAIL source contract: fresh movement coalescing/pending cap remains")
require(src, "v1.0.0.16 strict-FIFO bounded admission", "strict-FIFO admission comment")
require(src, "periodQpc = (E->Diag.QpcFreq != 0) ? E->Diag.QpcFreq / 125ULL : 80000ULL;", "8ms tick from QPC/125")
require(src, "if (!E->VhfStarted || !E->VhfReady || E->Vhf == NULL || E->ReportCount != 0)", "keyboard/consumer immediate priority")
require(src, "S->NextDueQpc = afterCall + periodQpc;", "first success anchors grid")
require(src, "S->NextDueQpc += periodQpc;", "later tick advances grid")
require(src, "S->NextScanUw = assignedScan + 80ULL;", "80 ticks per paced report")
require(src, "S->NextDueQpc = afterCall + periodQpc;\n            }", "overrun reanchors, no catch-up burst")
require(src, "item.Kind = POGO_PTP_KIND_REPEAT;", "idle active repeat snapshot")
require(src, "S->Running = FALSE;\n            S->NextScanUw = 0;", "stop empty repeats")
require(src, "S->LastTipCount != 0 || debouncedButtons != 0 ||", "active/debounced-held repeat condition")
require(src, "(S->LastReport[28] & 0x3u) != (debouncedButtons & 0x3u))", "committed button button-report condition")
require(src, "S->InFlightValid = TRUE;", "one in-flight paced report")
require(src, "PogoPtpSchedulerReset(E, FALSE);", "power/unplug resets FIFO without follow-up")
require(src, "E->PtpTickTimer = ExAllocateTimer(PogoPtpTickCallback, E,", "dedicated high-res PTP tick timer")
require(src, "ExSetTimer(Timer, -(LONGLONG)rel100ns, 0LL, &params);", "direct timer callback self-rearms 8ms grid")
require(src, "PogoPtpSchedulerServiceTick(E, planned, now);", "timer callback directly drives scheduler")
require(src, "PogoPtpRecordTick(E, tickId, PlannedDue, WakeQpc,", "per-tick diag record")
if "PogoPtpSchedulerPoll" in src or "PogoPtpSchedulerPoll(E" in src:
    raise SystemExit("FAIL: worker-poll scheduler still active in v1.0.0.12")
require(src, "ExAllocateTimer(PogoPollTimerCallback, E,\n                                   EX_TIMER_HIGH_RESOLUTION)", "high-resolution EX_TIMER allocation")
require(src, "ExSetTimer(E->PollTimer, -10LL * (LONGLONG)Microseconds, 0LL,", "high-resolution one-shot timer arm")
require(src, "PogoWorkerWaitUs(E, 250);", "worker uses timer wait, not KeDelay")
require(src, "POGO_PTP_MOVEMENT_MAX_AGE_US  16000ULL", "movement age bound")
require(src, "PogoDiagNoteSchedReady(&E->Diag, slot, seq, readyQpc);", "VHF ready QPC recorded")
require(src, "diag.SchedPlannedDueQpc = PlannedDue;", "planned due diag")
require(src, "diag.SchedTimerWakeQpc = WakeQpc;", "timer wake diag")
require(diag_h, "ULONG     SchedKind;", "diag SchedKind")
require(diag_h, "ULONG     SchedDepth;", "diag SchedDepth")
require(diag_h, "ULONG     SchedTickIndex;", "diag tick index")
require(diag_h, "ULONGLONG SchedEnqueuedQpc;", "diag enqueue QPC")
require(diag_h, "SchedDroppedCritical;", "diag critical drop counter")
require(diag_h, "SchedPlannedDueQpc;", "diag planned due field")
require(diag_h, "SchedTimerWakeQpc;", "diag timer wake field")
require(diag_h, "SchedVhfReadyQpc;", "diag ready field")
require(diag_h, "#define POGO_DIAG_KIND_TICK        3u", "diag tick record kind")
require(diag_h, "TickPlannedDueQpc;", "diag per-tick planned due")
require(diag_h, "TickReason;", "diag per-tick reason")
require(diag_h, "SchedExpiredMovement;", "diag expired movement")
require(diag_h, "POGO_DIAG_EDGE_REPEAT_SNAPSHOT", "repeat diag flag")
require(diag_c, "SUMMARY sched_125hz", "sched summary")
require(diag_c, "SUMMARY sched_timing", "actual submit timing summary")
require(diag_c, "SUMMARY sched_release_to_removal", "release-removal actual gap summary")
require(diag_c, "SUMMARY sched_wake_audit", "timer wake / ready diagnosis summary")
require(diag_c, "SUMMARY sched_ticks total_ticks=%u ticks_dispatched=%u", "per-tick summary")
require(diag_c, 'TICK seq=%u tick=%u planned_due_qpc=%I64u wake_qpc=%I64u', "TICK line")
require(touch_c, "Report[dst] = (raw & 0x01u) ? 0x03u : 0x01u;", "canonical Tip0 confidence=1 flags0x01")
require(touch_c, "are NOT retained here", "removal must not retain Tip0 blocks")
require(touch_c, "OutReport[27] = (UCHAR)activeCount;", "removal Contact Count counts active Tip1 only")
require(touch_c, "PogoTouchAssignUnusedContactIds(OutReport, activeCount);", "removal only active blocks present; unused tail gets free IDs")
require(src, "debouncedButtons = PogoButtonDebounceRawDriver(E, buttons, QpcRecv,", "raw bits feed pure debounce")
require(src, "debouncedButtons = PogoButtonDebounceTickDriver(E, WakeQpc,", "pacer tick commits pending debounce")
require(src, "POGO_DIAG_TICK_BUTTON_PENDING", "pending keeps pacer alive")
require(src, "item.Report[28] = (UCHAR)(debouncedButtons & 0x3u);", "only debounced buttons enter PTP")
require(src, "PogoButtonDebounceResetDriver(E);", "lifecycle reset clears debounce")
require(diag_c, "SUMMARY counted_release ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ", "canonical count summary")
require(diag_c, "SUMMARY button_debounce stable_us=30000", "button debounce edge audit summary")
require(diag_c, "SUMMARY confidence_release ReleaseCountPolicy=CANONICAL_COUNTED_TIP0_PACED_125HZ", "confidence release audit")
require(diag_c, "SUMMARY removal_layout RemovalLayout=ACTIVE_ONLY_NO_RETAINED_TIP0", "active-only empty removal audit")
require(diag_c, "SUMMARY strict_fifo_order OrderPolicy=STRICT_ENQUEUE_FIFO_HEAD_ONLY CriticalUse=ANTI_EVICTION_ONLY", "strict FIFO diagnostic summary")
require(diag_c, "FifoPolicy=STRICT_ENQUEUE_FIFO_HEAD_ONLY CriticalUse=ANTI_EVICTION_ONLY", "strict FIFO diagnostic header")
require(diag_c, "SUMMARY empty_followup_policy Policy=SKIP_COUNT0_REMOVAL_FULL_LIFT counted_tip0_release_is_final_on_full_lift=1", "empty-removal suppression audit")
require(diag_c, "EmptyFollowupPolicy=SKIP_COUNT0_REMOVAL_FULL_LIFT", "empty-removal suppression header")
require(src, "TOUCHDIAG v1.0.0.18 armed:", "v1.0.0.18 armed log")
require(src, "PtpGeometry=CM_EXP_M2_PMAX870x490_LOGICAL3211x1879_SCAN_PMAX65535", "descriptor physical geometry armed marker")
require(src, "EmptyFollowupPolicy=SKIP_COUNT0_REMOVAL_FULL_LIFT", "v1.0.0.18 armed policy marker")
print("PASS: v1.0.0.18 source contract: v1.0.0.17 geometry/1016 strict FIFO unchanged; only count0 followup removal suppressed")


class Model:
    """Bit-level-free model of the C FIFO/tick decisions and actual pacing."""
    def __init__(self, freq_hz=10_000_000):
        self.freq = freq_hz
        self.period = freq_hz // 125            # QPC ticks = 8ms
        self.queue = []                          # (kind, tipcount, critical, link)
        self.out = []                            # dict actual submit QPC/scan
        self.now = 0
        self.running = False
        self.inflight = False
        self.due = 0
        self.next_scan = 0
        self.last_scan = 0
        self.stream = 0
        self.next_tick = 0
        self.last_report = None
        self.last_tips = 0
        self.last_buttons = 0
        self.dropped_move = 0
        self.dropped_critical = 0
        self.link = 0

    def enqueue(self, kind, tipcount, critical, buttons=0, link=0, enq=None):
        if enq is None:
            enq = self.now
        rep = {"kind": kind, "tips": tipcount, "buttons": buttons, "link": link, "enq": enq}
        self.expired_move = getattr(self, "expired_move", 0)
        # Expire movement older than 16ms (160000 ticks at 10MHz).
        keep = []
        for x in self.queue:
            if not x[2] and self.now - x[6] > 160000:
                self.dropped_move += 1
                self.expired_move += 1
            else:
                keep.append(x)
        self.queue = keep
        moves = [i for i, x in enumerate(self.queue) if not x[2]]
        # v1.0.0.16: never coalesce fresh movement just to keep a pending cap.
        # Only the hard 256 cap may evict the oldest non-critical movement.
        if len(self.queue) >= 256:
            moves = [i for i, x in enumerate(self.queue) if not x[2]]
            if moves:
                self.queue.pop(moves[0])
                self.dropped_move += 1
            elif not critical:
                self.dropped_move += 1
                return
            else:
                self.dropped_critical += 1
                return
        self.queue.append((kind, tipcount, critical, buttons, link, rep, enq))

    def poll(self, now):
        self.now = now
        if self.inflight:
            return
        if self.running and now < self.due:
            return
        keep = []
        for x in self.queue:
            if not x[2] and now - x[6] > 160000:
                self.dropped_move += 1
                self.expired_move += 1
            else:
                keep.append(x)
        self.queue = keep
        if self.queue:
            depth = len(self.queue)
            # v1.0.0.16 strict FIFO: head only, Critical never selects.
            kind, tips, critical, buttons, link, rep, enq = self.queue.pop(0)
        elif self.running and self.last_report is not None and (self.last_tips or self.last_buttons):
            kind, tips, link = 3, self.last_tips, 0
            buttons = self.last_buttons
            rep = dict(self.last_report)
            depth = 0
        else:
            if self.running:
                self.running = False
                self.next_scan = 0
            return
        if not self.running:
            self.running = True
            self.stream += 1
            self.next_tick = 0
            first = True
        else:
            first = False
        tick = self.next_tick
        self.last_buttons = buttons
        if first:
            self.last_scan = (self.last_scan + 1) if (now * 10000 // self.freq) <= self.last_scan else (now * 10000 // self.freq)
        else:
            self.last_scan = max(self.next_scan, self.last_scan + 1)
        scan = self.last_scan
        self.next_scan = scan + 80
        # VHF call modeled synchronous success at `now`; C QpcSubmit after call is similar offset
        self.out.append({"t": now, "scan": scan, "kind": kind, "tips": tips,
                         "buttons": buttons, "link": link, "stream": self.stream,
                         "tick": tick, "depth": depth})
        self.inflight = False
        self.last_report = rep
        self.last_tips = tips
        if first:
            self.due = now + self.period
            self.next_tick = 1
        else:
            self.due += self.period
            self.next_tick = tick + 1
            if self.due <= now:
                self.due = now + self.period

    def advance(self, until, arrivals):
        # Poll every 250 us (same worker polling order of magnitude).
        for t in arrivals:
            if t[0] < self.now:
                raise AssertionError("arrival order")
        ai = 0
        while self.now <= until:
            while ai < len(arrivals) and arrivals[ai][0] <= self.now:
                _, kind, tips, critical, buttons, link = arrivals[ai]
                self.enqueue(kind, tips, critical, buttons, link)
                ai += 1
            self.poll(self.now)
            self.now += 2500  # 250 us in 10MHz ticks
        return ai


# 1) v1.0.0.18 single tap: counted Tip0 release is final; no count0 removal.
m = Model()
m.enqueue(1, 1, True); m.enqueue(1, 0, True)
m.advance(200000, [])
got = [(x["kind"], x["scan"], x["t"]) for x in m.out]
assert got == [(1, m.out[0]["scan"], 0), (1, m.out[0]["scan"] + 80, 80000)], got
assert [x["tips"] for x in m.out] == [1, 0]
assert len(m.out) == 2, "must stop after single counted Tip0 release; no count0 removal"
assert m.out[1]["t"] - m.out[0]["t"] == 80000
assert m.out[1]["scan"] - m.out[0]["scan"] == 80
assert all(x["kind"] == 1 for x in m.out)
print("PASS model: single tap ticks: raw count1/tip1 -> counted release tip0 final; count0 removal suppressed; 8ms gap; stops")

# 2) Two-finger sequential: both down (count2), A up canonical count2 [B active,A tip0],
#    non-empty removal count1 [B] remains; B release count1 [B tip0] is final
#    (its empty removal is suppressed). One report/tick.
m = Model()
m.enqueue(1, 2, True)                   # both down count2
m.enqueue(1, 1, True)                   # A up: count2, only B tip1
m.enqueue(2, 1, True, link=1)           # remove A -> count1 B
m.enqueue(1, 0, True)                   # B up: count1 B tip0
m.advance(500000, [])
assert [x["tips"] for x in m.out] == [2, 1, 1, 0]
assert [x["kind"] for x in m.out] == [1, 1, 2, 1]
assert all(m.out[i]["t"] - m.out[i-1]["t"] == 80000 for i in range(1, 4))
assert [x["depth"] for x in m.out] == [4, 3, 2, 1]  # before-pop FIFO depth at each tick
assert len({(x["stream"], x["tick"]) for x in m.out}) == len(m.out)  # max one per tick
assert len(m.out) == 4 and m.out[-1]["kind"] == 1 and m.out[-1]["tips"] == 0
print("PASS model: sequential two-finger: counts2 -> release(count2,1 active) -> non-empty removal(count1) -> final counted release(count1,tip0); empty removal suppressed; 8ms ticks; stops")

# 3) Repeat only while active; button-held repeat; overflow evicts only movement.
m = Model()
m.enqueue(1, 1, True)                    # active press at tick0
m.advance(500000, [])                    # queue empty: repeats active each tick
assert len(m.out) == 7 and [x["kind"] for x in m.out] == [1] + [3] * 6
assert all(x["tips"] == 1 for x in m.out)
assert all(m.out[i]["t"] - m.out[i-1]["t"] == 80000 for i in range(1, len(m.out)))
assert all(m.out[i]["scan"] - m.out[i-1]["scan"] == 80 for i in range(1, len(m.out)))
print("PASS model: idle ticks with remaining active contact repeat last snapshot (7 reports/48ms, 8ms gaps, fresh scan +80 each)")

m2 = Model()
for i in range(300):
    # 256 capacity: fill with movement noncritical then one critical button edge
    m2.enqueue(1, 1, False)
m2.enqueue(1, 1, True, buttons=1)
assert len(m2.queue) == 256 and m2.dropped_move == 45 and m2.dropped_critical == 0
assert len([x for x in m2.queue if not x[2]]) == 255
assert any(x[2] and x[3] == 1 for x in m2.queue), "button edge must remain despite movement capacity eviction"
print("PASS model: strict FIFO admission keeps fresh movement (300 -> 256, only hard-capacity drops=45), critical button edge retained; critical_dropped=0")

# 4) Regression for observed release-overtakes-older-active bug under v1.0.0.18:
#    earlier normal raw is non-critical, later full-lift release is critical and
#    enqueues no count0 removal.  The old picker sent later release first then
#    re-armed LastTipCount from the older active sample. Head-only FIFO sends
#    older active first, then final counted release, then stops.
m_order = Model()
m_order.enqueue(1, 1, False)               # older normal raw active (noncritical)
m_order.enqueue(1, 0, True)                # later raw release (critical)
m_order.advance(400000, [])
assert [(x["kind"], x["tips"]) for x in m_order.out] == [(1, 1), (1, 0)], m_order.out
assert [x["t"] for x in m_order.out] == [0, 80000]
assert len(m_order.out) == 2, "after the in-order final counted release, LastTipCount=0 -> stop"
print("PASS model regression: later critical full-lift release cannot overtake older normal active raw; output active -> final counted release -> stop")

# 5) Head-only FIFO draining an older critical backlog: movement behind it expires.
m3 = Model()
for _ in range(10):
    m3.enqueue(2, 0, True)       # removal critical backlog
m3.enqueue(1, 1, False)          # movement snapshot at t=0
m3.advance(1000000, [])          # 100ms: older items drain in order; trailing movement expires
assert len(m3.out) >= 10 and all(x["kind"] == 2 for x in m3.out[:10])
assert m3.expired_move >= 1 and all(x["kind"] != 1 for x in m3.out)
assert m3.dropped_critical == 0
print("PASS model: strict head-only drain of older critical backlog + movement expiry after 16ms behind it; no stale movement emitted")

print("PASS: v1.0.0.18 on v1.0.0.17: count0 followup removal suppressed, non-empty active-only removal kept; strict-FIFO head-only; button-debounce + deterministic models")
