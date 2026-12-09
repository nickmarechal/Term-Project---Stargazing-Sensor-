# Evaluation Report (M5)

> **STATUS: FINAL (2026-12-08).** Written from the 48-hour soak, the rehearsals, and the test and
> checkpoint evidence already in the repo. What we didn't measure is listed under **Limitations**. Every number here can be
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
- **Loaded CPU: not measured.** We never ran this with all four cores busy, so every timing number
  here is for an idle Pi only.

### Sample → durable

Method: `stored` calls `fsync()` every 60 s and logs a `sync` line each time. A sample is on the card
by the next `fsync`, so the worst-case time to durable is the longest gap between `sync` lines.

- 2,880 `fsync`s in 48 h; gaps p50 60.004 s, p99 60.037 s, max **60.049 s**. Target (#2): p99 ≤ 61 s,
  by design. Met. Anything not yet synced is at risk in a power cut: at most about 60 s of data.

### Event → detection

**These are single examples, not a distribution.** The planned series (`kill -9` of each child 20
times, idle and loaded) was not run. From the soak: `kill -9 cloudd` was detected in the same millisecond,
restarted after the designed 1.0 s backoff, and reconnected to storage 1 ms after that; a 10-minute hang of
`cloudd` turned the verdict UNKNOWN **7 s** after it began (`fusiond` checks every 30 s, so the
design bound is about 30 s plus 3 missed samples). Rehearsal 2 (30 min, live sensors) added one
`kill -9` each of `cloudd`, `stored` and `fusiond`: each was detected and restarted, and the sensors
reconnected.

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

Where each of the 13 rows of the failure-mode table in `DESIGN.md` stands:

**Tested on the Pi, live sensors:**
- **Child crash (`kill -9`):** in the soak (2026-12-06 22:52: `cloudd` restarted after the 1 s
  backoff with `dropped=0`, log below) and in rehearsal 2 (`cloudd`, `stored`, `fusiond`).
- **Slow leak:** 49 hourly heartbeats in the soak, RSS flat (one 4 KiB step in `dskyd`; see Resource
  footprint).
- **Saturated reading:** a flashlight on 2026-12-08 gave one reading marked not VALID; the automatic
  range recovered within 20 s.
- **`stored` crash recovery:** the M3 checkpoint, using `kill -9` of `stored` and a provoked torn
  tail, not a real power cut (`docs/m3-checkpoint.md`).

**Tested, but the system behaves differently from `DESIGN.md`:**
- **Hung sensor program (`kill -STOP`):** the design says `dskyd` kills a program that goes 20 s
  without a liveness byte. That was never built (`README.md`: no hang detection). In the soak's
  10-minute pause of `cloudd`, nothing was killed; instead the data went stale and the verdict went
  UNKNOWN after 7 s, and it recovered by itself when the pause ended (log below).

**Tested by our test programs, with fake child programs (labeled, not live sensors):**
- **Sensor absent:** `supertest` on the Pi runs `dskyd` with a fake child that exits like a sensor
  program with its chip unplugged. `dskyd` logs `absent`, doesn't restart it fast, doesn't call it a
  storm, and its heartbeat says `DEAD`. A real pulled jumper was not tried.
- **`dskyd` crash:** `supertest` kills `dskyd` and checks its children go down with it
  (`PR_SET_PDEATHSIG`), so a restarted `dskyd` starts a clean tree. Passed on the Pi (29/0).
- **Restart storm:** only the decision rule is tested (`tests/test_policy.c`), not a live run.
- **`dsq` with `fusiond` down:** `tests/test_status.c` checks exit code 2 and
  `state: UNKNOWN (hub not reporting)` (the design's wording was "hub down").

**Not tested:** I2C bus lost (all sensors), dew on the IR window, read-only or nearly full disk, and
booting offline with no clock.

Log excerpts from the soak's two injected faults:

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

- **E (separate processes + supervisor):** shown by single examples: the soak's `kill -9` and
  10-minute pause of `cloudd`, the three kills in rehearsal 2, and `supertest`. In every case only the
  faulted program was affected and the rest kept running. The planned 20× `kill -9` of every child,
  idle and loaded, was not run, so there is no restart-time distribution.
- **D (crash-consistent storage):** shown by the M3 checkpoint (`kill -9` of `stored` and a provoked
  torn tail: every record written before the crash survived, and recovery cut exactly the 20 junk
  bytes, nothing more) and by the soak's 2,880 `fsync`s at a
  fixed 60 s, with 0 CRC failures and 0 gaps. The 20-trial real power-cut series and the sweep of
  different `fsync` intervals were not run.

## Limitations

- **No accuracy against the real sky.** The soak was indoors; its night verdicts ("POOR, overcast":
  the IR sensor saw a warm ceiling) show the pipeline working, not that it judges a sky correctly.
  `DESIGN.md` #5 and #6 (≥ 40 cloud observations, ≥ 20 night verdicts) were not done.
- **The soak ran before automatic range.** The current `skyd` has unit tests and 19 minutes live
  behind it, not 48 hours.
- **The catch-up burst after a hang** (above) is unfixed.
- **No loaded-CPU run.** Every timing number is for an idle Pi.
- **No 20× `kill -9` series.** Restart and detection times are single examples, not distributions.
- **No power-cut series or `fsync` interval sweep.** Crash recovery is shown with `kill -9`, not by
  pulling the plug.
- **Failure-table rows not tested live:** I2C bus lost, dew on the IR window, read-only or nearly full
  disk, offline boot with no clock. Sensor absent, `dskyd` crash and restart storm were tested only with
  fake child programs or unit tests. Hang detection in `dskyd` was designed but never built.
- **The dark floor wasn't measured:** we don't know how dark a sky the light sensor can tell apart
  with the sensor sealed at maximum sensitivity.
- **No humidity correction** for the IR reading yet; it needs real outdoor nights to fit.
- **2 `envd` readings with BME280 reset values**, cause not found (see Domain metric).
- **Torn segment header isn't repaired** (`DESIGN.md` decision 18, never implemented): a segment file
  shorter than its 24-byte header is refused, not recreated, so `stored` won't start on it until the
  file is moved aside. Not tested on the device.
