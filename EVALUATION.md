# Evaluation Report (M5)

> **STATUS: IN PROGRESS (2026-12-08).** Written from the 48-hour soak so far. Sections marked
> **PENDING** need the scripted fault run (idle and loaded CPU), still to do. Every number here can be
> re-measured: the raw files are in [`soak/2026-12-06/`](soak/2026-12-06/), and
> `python3 tools/soak_stats.py soak/2026-12-06/seg-000001.dsm docs/eval` prints them and redraws the plots.

**Where the numbers come from.** Everything is from `darksky.local` (Pi 4, 1 GB), the device of record,
on live sensors, unless it says otherwise. **The soak ran indoors** (in a drawer in Nick's room), from
2026-12-06 10:28:25 to 2026-12-08 10:29:16 MST, under systemd, on commit `81d3d10`. Nothing in it is
synthetic: `soak_stats.py` counts 0 records with the `SYNTHETIC` flag.

## Resource footprint

Method: `dskyd` logs a heartbeat for every process every hour (RSS from `/proc/<pid>/status`, CPU
time from `/proc/<pid>/stat`), and stores it as a `HEARTBEAT` record. CPU % below is the CPU time
used between two heartbeats divided by the hour between them. 48–49 heartbeats per process.

| Process | RSS (KiB), first → last | RSS min–max | Mean CPU, % of one core | Max hourly CPU |
|---|---|---|---|---|
| `stored` | 1,492 → 1,492 | 1,492–1,492 | 0.012 % | 0.013 % |
| `cloudd` | 1,476 → 1,476 | 1,476–1,476 | 0.009 % | 0.010 % |
| `dskyd` | 1,492 → 1,496 | 1,492–1,496 | 0.004 % | 0.004 % |
| `skyd` | 1,472 → 1,472 | 1,472–1,472 | 0.002 % | 0.002 % |
| `envd` | 1,480 → 1,480 | 1,480–1,480 | 0.002 % | 0.002 % |
| `fusiond` | 1,960 → 1,960 | 1,960–1,960 | 0.001 % | 0.002 % |
| **all six** | **about 9.2 MB** | | **0.030 %** | |

![RSS and CPU per process, every hour of the soak](docs/eval/soak-heartbeats.png)

- **No memory growth.** Five of six processes reported the same RSS in every heartbeat for 48 hours.
  `dskyd` grew by one page (4 KiB) once, at hour 13, and never again. Design target
  (`DESIGN.md` #4): RSS ≤ 8 MB each, growth ≤ 1 % after hour 1. Met: the largest process is 1.9 MB,
  and the one change is 0.27 %.
- **CPU is negligible:** 0.03 % of one core for the whole system; systemd reports 52.4 s of CPU in
  48 h for the service. Target: < 5 % of a core. `stored` is the largest, because it does the
  writes and the 60-second `fsync`.
- **Note on the last heartbeat:** at the orderly stop, `dskyd` logs one final round after the sensors
  and `fusiond` have exited, so those show `rss=-1` there. That's by design (`stored` is still up to
  record it); the table uses the hourly rounds.

## Latency / timing

### Sampling intervals, idle CPU (the soak)

Method: the time between consecutive samples of one program in one run, from each record's
`t_mono_ns` (`CLOCK_MONOTONIC`, which NTP can't step). Each sensor program sleeps to an **absolute**
deadline (`clock_nanosleep(TIMER_ABSTIME)`), so lateness doesn't accumulate. Shown: interval minus the
nominal period, in ms. 224,699 intervals.

| Program (period) | n | p50 | p90 | p99 | p99.9 | max | intervals off by > 100 ms |
|---|---|---|---|---|---|---|---|
| `skyd` (5 s) | 34,569 | 0.000 | 0.020 | 0.038 | 1.681 | 2.1 | 0 |
| `cloudd` (1 s) | 172,846 | −0.001 | 0.022 | 0.047 | 0.343 | 599,298 | 601, all from the two injected faults (22.2 ms worst otherwise) |
| `envd` (10 s) | 17,284 | 0.000 | 0.015 | 0.035 | 0.464 | 2.6 | 0 |

![Tail of the sampling interval distribution](docs/eval/soak-intervals.png)

- **99.9 % of intervals are within 1.7 ms of schedule.** Outside the injected faults the worst is
  2.6 ms for `skyd` and `envd` and 22.2 ms for `cloudd`. Design target (#9): p99 ≤ 50 ms. Met: p99 is
  under 0.05 ms, idle.
- **The 601 `cloudd` outliers all come from the two injected faults:** the 1.64 s gap across the
  `kill -9` restart (the designed 1 s backoff), the 10-minute pause (one interval of 599.3 s), and then
  **a burst we didn't design for.** When `cloudd` resumed, it found about 600 deadlines in the past and
  took **about 600 readings in 0.72 s** to catch up, all with the same values. It's correct in
  one way (every record has its true `t_mono`, so nothing is mislabeled), but those 600 records are
  not 600 seconds of sky. **Finding: after a hang, a sensor program should skip missed deadlines, not
  replay them.** A small change in `src/sensors/daemon.c`, not made.
- **Loaded CPU: PENDING.** The same measurement with all four cores busy.

### Sample → durable

Method: `stored` calls `fsync()` every 60 s and logs a `sync` line each time. A sample is on the card
by the next `fsync`, so the worst-case time to durable is the longest gap between `sync` lines.

- 2,880 `fsync`s in 48 h; gaps p50 60.004 s, p99 60.037 s, max **60.049 s**. Target (#2): p99 ≤ 61 s,
  by design. Met. Anything not yet synced is at risk in a power cut: at most about 60 s of data.

### Event → detection: PENDING

`kill -9` of each child 20 times, idle and loaded: kill → `dskyd` logs `died` → restarted → first
new sample. From the soak, one of each so far: `kill -9 cloudd` was detected in the same millisecond,
restarted after the designed 1.0 s backoff, and reconnected to storage 1 ms after that; a 10-minute hang of
`cloudd` turned the verdict UNKNOWN **7 s** after it began (`fusiond` checks every 30 s, so the
design bound is about 30 s plus 3 missed samples).

## Domain metric: sustained sample rate with drop accounting

**Why this one.** The product lives or dies by whether its verdicts match the real sky, but we have no
outdoor observation log (see Limitations), so we can't measure that honestly yet. What we *can*
measure is the thing every verdict depends on: **does every reading make it into storage, intact and
on time, for 48 hours?** The spec lists sustained sample rate with drop accounting as an accepted
domain metric.

Method: every record carries `seq`, a counter per (program, run) that starts at 0; a missing number is
a lost record. `soak_stats.py` re-checks every record's CRC-32 and counts gaps.

| Program, run | Records | Samples (VALID) | Expected samples | seq gaps |
|---|---|---|---|---|
| `cloudd` run 0 (until the `kill -9`) | 44,641 | 44,640 (44,640) | | 0 |
| `cloudd` run 1 (after) | 128,209 | 128,208 (128,208) | | 0 |
| `skyd` | 34,571 | 34,570 (34,570) | 34,570 (48 h ÷ 5 s) | 0 |
| `envd` | 17,286 | 17,285 (17,283) | 17,285 (48 h ÷ 10 s) | 0 |
| `fusiond` / `dskyd` / `stored` | 9,819 / 294 / 1 | | | 0 |
| **all** | **234,821** | | | **0** |

- **0 records failed CRC, 0 seq gaps, torn tail 0 bytes**, and every program logged `dropped=0` at
  its stop. `skyd` and `envd` delivered exactly 48 h ÷ their period.
- **`cloudd`:** 172,848 samples in a run of 172,850 s at 1 Hz. The 2 missing are the restart after the
  `kill -9`. The count hides something: the 10-minute pause lost about 600 readings in real time, and
  the catch-up burst replaced them with about 600 copies taken in 0.72 s (above).
- **2 `envd` samples (0.012 %) were not VALID** (2026-12-07 15:57:25 and 15:58:15): the BME280 returned
  its reset value, meaning that measurement never completed, and `bme280_fill` correctly refused it.
  Cause not established. A candidate is our 10 ms wait against the datasheet's 9.3 ms maximum
  measurement time, but nothing here proves it.
- **The brightness channel was blind in the dark:** 12,061 of 34,570 `skyd` samples (35 %) read
  `ch0=0`, which are VALID but carry no information. That's what led to automatic range, added after
  the soak (`DESIGN.md` changelog, 2026-12-08). Measured since: a dark room reads about 1,140 counts at
  9876x where the old setting read about 3; gain ratios 17.2x and 23.3x against the datasheet's 17.1x
  and 23.1x (`docs/hardware-log.md` §5).

**Also measured, supporting the verdict:** the sun and moon positions computed on the device, against
NASA/JPL Horizons at 70 dates (`make test`): worst error **0.009°** for the sun and **0.211°** for the
moon. Targets (#12): ≤ 0.1° and ≤ 0.5°. Met.

## Fault-injection results

**PENDING:** each row of the failure-mode table in `DESIGN.md`, with what we injected, what happened,
and the log line. From the soak, so far:

```
2026-12-06T22:52:26-0700 77325.26 inject[5957] WARN PROVOKED fault=kill9 target=cloudd pid=5149
2026-12-06T22:52:26-0700 77325.265 dskyd[5146] WARN died name=cloudd pid=5149 sig=9 run=0 restart_in_s=1
2026-12-06T22:52:27-0700 77326.267 dskyd[5146] INFO started name=cloudd pid=5971 run=1
2026-12-06T22:52:27-0700 77326.268 cloudd[5971] INFO store_connect path=/home/nickmarechal/dsm/run/stored.sock dropped=0

2026-12-06T22:58:18-0700 77677.45 inject[6040] WARN PROVOKED fault=pause target=cloudd pid=5971 phase=start
2026-12-06T22:58:25-0700 77684.623 fusiond[5151] INFO state from=POOR to=UNKNOWN rules=0x4 confidence=0.000
2026-12-06T23:08:18-0700 78277.56 inject[6096] WARN PROVOKED fault=pause target=cloudd pid=5971 phase=end
2026-12-06T23:08:55-0700 78314.623 fusiond[5151] INFO state from=UNKNOWN to=POOR rules=0x240 confidence=0.869
```

## Mechanism comparisons

**PENDING.** E: `kill -9` of every child, 20 times, idle and loaded. D: crash recovery after `kill -9`
of `stored` mid-write, and what we didn't do (the power-cut series and the `fsync` interval sweep).

## Limitations

**PENDING, in full.** Already certain:

- **No accuracy against the real sky.** The soak was indoors; its night verdicts ("POOR, overcast":
  the IR sensor saw a warm ceiling) show the pipeline working, not that it judges a sky correctly.
  `DESIGN.md` #5 and #6 (≥ 40 cloud observations, ≥ 20 night verdicts) were not done.
- **The soak ran before automatic range.** The current `skyd` has unit tests and 19 minutes live
  behind it, not 48 hours.
- **The catch-up burst after a hang** (above) is unfixed.
