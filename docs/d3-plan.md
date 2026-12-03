# D3 plan: what the system still has to do, and how (M4 + M5 + M6)

**Written by Nick, 2026-12-03. Due on Canvas: Wed 2026-12-09.** This replaces the step lists in
[`m4-plan.md`](m4-plan.md), which assumed a Nov 20 freeze; that file's contracts still hold unless
this one changes them. Sections marked **decide** need both of us before code is written.

## What we're graded on (Canvas TP-D3, 75 pts)

| Row | Pts | What it asks | What that means for us |
|---|---|---|---|
| M4 | 30 | Feature freeze; 48-hour soak begins; transcripts copied out | The supervisor, heartbeats and a verdict must exist, and the soak must be running on `darksky.local` |
| M5 | 15 | System, soak logs, evaluation report, process artifacts, complete transcripts | The tar: README, `DESIGN.md` + changelog, `EVALUATION.md`, raw soak logs, PROMPTLOG/REFLECTION/transcripts each |
| M6 | 30 | Live demo, fault injection, individual defenses | Staff unplug a sensor mid-demo. Graded: **graceful degradation, honest reporting through our own interface, and the log line proving the system noticed.** Then each of us alone: line-level questions, one PROMPTLOG episode, one cross-boundary question, one live code change |

## The deadline math

A 48-hour soak has to **start by Sunday Dec 6, morning** to end before Dec 9 with time to package
it. So **everything the soak runs on has to work on the Pi by Saturday Dec 5.** There is no time
for a second soak; that goes in `EVALUATION.md` as a limitation, honestly.

## Where we are (2026-12-03)

Working and tested (macOS, 980 checks; M3 parts also on the Pi): record format, storage + crash
recovery (D), `stored`, the three sensor programs, `dsq dump`, ephemeris, features, synthetic
scenes, `dsq analyze`. **Missing:** the supervisor (E), the classifier, anything that produces a
verdict while running, heartbeats, the soak. **Nothing since Oct 28 has been built on Linux.**

## Decide 1: cut the rings, read the verdict from storage

`DESIGN.md` has sensors → shared-memory rings → `fusiond` → `stored`. Building rings plus a hub that
drains them is the biggest remaining job, and nothing at 1.3 records/s needs it.

**Proposed:** keep the M3 path (sensors → `stored` over the socket, already proven on the Pi) and
add a small **`fusiond` that reads the store file instead of rings**: every 30 s it reads the new
records (read-only, safe while `stored` writes), runs features + ephemeris + classifier + state
machine, and logs and stores the verdict.

- Mechanism E still holds: separate supervised processes, IPC over `AF_UNIX` sockets and pipes, a
  supervisor that survives any child dying.
- What we give up, said plainly in the changelog: the rings' "samples queue while the hub restarts".
  Here there's nothing to queue: a dead `fusiond` loses no data, because the data is in the file.
  It only stops updating the verdict until it's restarted.

## The supervisor: `dskyd` (mechanism E)

**What it does,** in order:

1. **Start:** log `INFO dskyd start`. Make `~/dsm/data`, `~/dsm/run`. Start `stored`, wait until its
   socket exists (≤ 5 s, else exit 1). Then start `skyd`, `cloudd`, `envd`, then `fusiond`.
   Each child gets `<socket> <run>`, where run counts that child's starts (0, 1, 2…).
2. **In the child, between `fork` and `exec`:** `prctl(PR_SET_PDEATHSIG, SIGTERM)`, then check
   `getppid()` is still `dskyd` (if `dskyd` died during the fork, exit). This is what lets a
   restarted `dskyd` start a clean tree with no orphans.
3. **Loop:** wait for `SIGCHLD` (self-pipe or `signalfd`, plus a 1 s timeout for timers). On each
   exit, `waitpid(-1, WNOHANG)` until none are left, and decide:

   | Child exited with | Meaning | `dskyd` does | Log line |
   |---|---|---|---|
   | 3 (sensor programs only) | sensor absent | mark `DEAD`; try again every 60 s | `ERROR dskyd cloudd absent action=reprobe_60s` |
   | a signal, or 1, 2 | crashed | restart after backoff 1, 2, 4 … 60 s; 60 s of running resets it | `WARN dskyd cloudd died sig=9 run=4` |
   | 0 while not shutting down | stopped without being asked | treat as a crash | same |
   | 5 exits within 300 s | restart storm | mark `DEAD`, try again every 60 s | `ERROR dskyd cloudd storm state=DEAD` |

   `stored` dying is restarted the same way; the sensor programs already reconnect by themselves
   and count what they drop (proven at M3).
4. **Heartbeat:** within 60 s of start, then every hour. For each child: state, pid, run, RSS
   (`/proc/<pid>/statm`), CPU time (`/proc/<pid>/stat`), restarts. Plus free disk (`statvfs`)
   and the store file's size. One log line per child **and** one HEARTBEAT record each, sent to
   `stored` (payload in `record-and-ipc.md`: subject, RSS KiB, CPU ms, events).
5. **Stop** on SIGTERM: SIGTERM the sensors and `fusiond`, wait up to 5 s, SIGKILL any left, then
   stop `stored` the same way (so it syncs last), log `INFO dskyd stop`, exit 0. This is the soak's
   "orderly state at the end".

**Built: `src/super/dskyd.c` (Nick, 2026-12-03).** Differences from the steps above: if `stored`'s socket
isn't up in 5 s, `dskyd` logs `stored_slow` and starts the rest anyway instead of exiting (the sensors
reconnect on their own; exiting would only make systemd restart it in a loop). Heartbeats: one log line per
child (state, pid, run, RSS, CPU, crashes), one for `dskyd` (uptime, RSS, CPU, free disk, store size), and a
HEARTBEAT record per line. The systemd unit (`tools/dskyd.service.in` + `tools/install-service.sh`) and
`tools/inject.sh` are built too (see "The soak").

**Not in this version** (say so in `DESIGN.md`): hang detection (`kill -STOP`, the liveness pipe).
It needs a change in every sensor program and a timer per child. It's the first thing to add if
time remains.

**Logs:** every process already writes one line per event to stderr in the same format
(`log.h`). `dskyd` passes its stderr to the children, so one file holds the whole story in order:
`dskyd 2>> ~/dsm/log/soak.log`. That file is the raw soak evidence.

## The classifier: `classify()` (signature already in `verdict.h`)

**Built: `src/analysis/classify.c` (Nick, 2026-12-03, at Nick's call; Liam had it on paper).** One
change from the table below, found while writing the tests: **the clock check comes first.** With an
unsynced clock the sun's position is a guess, so checking the sun first could say DAYLIGHT at midnight.

Pure function: one snapshot in, one verdict out. The rules in order; the first group that fires
decides the state, and **every rule that fires sets its bit**, so a verdict can always be explained.

| # | Rule | State | Bit |
|---|---|---|---|
| 1 | sun above −0.83° | DAYLIGHT | `SUN_UP` |
| 2 | sun between −18° and −0.83° | TWILIGHT | `TWILIGHT` |
| 3 | clock not synced | UNKNOWN | `CLOCK_UNSYNC` |
| 4 | cloudd stale or never seen (**the IR is what stops a false GOOD**) | UNKNOWN | `SENSOR_MISSING` |
| 5 | cloudd completeness < 50 % | UNKNOWN | `LOW_DATA` |
| 6 | `d_t_corr` < 10 °C | POOR | `OVERCAST` |
| 7 | dew margin < 1 °C **and** `d_t` < 10 °C | POOR | `DEW` |
| 8 | `d_t_corr` 10–18 °C, or `d_t_sigma` > 1.5 °C | MARGINAL | `BROKEN_CLOUD` |
| 9 | `sky_sigma` > 0.2 mag | MARGINAL | `UNSTABLE_SKY` |
| 10 | moon above 0° and more than half lit | MARGINAL | `MOONLIGHT` |
| 11 | none of 6–10 | GOOD | — |
| 12 | skyd stale (brightness unknown) | GOOD becomes MARGINAL | `SENSOR_MISSING` |

**The thresholds (10 and 18 °C, 1.5 °C, 0.2 mag) are placeholders,** from general cloud-sensor
practice, not from our data. They are named constants in one place, and `EVALUATION.md` must say they
were not fitted. Real nights replace them.

### Decide 2: what an immature baseline does

`DESIGN.md` wants GOOD only when the sky is in the top band of the site's past nights. We have no
past nights. Read literally, **the device could never say GOOD in the soak or the demo.**
**Proposed:** without a baseline, GOOD is still allowed, with `BASELINE_IMMATURE` set and a lower
confidence, and the line says "darkness not rated yet". The baseline never blocks POOR.

### Confidence (a score with a published formula, not a probability)

`0.4 × completeness (lowest of the sensors the verdict used) + 0.2 × (1 if every sensor fresh) +
0.3 × distance from the nearest threshold (°C away / 5, at most 1) + 0.1 × baseline maturity
(nights / 14, at most 1)`. With no real labeled nights we can't make the reliability diagram; that
is a limitation, not something to fake.

### The state machine (in `fusiond`)

**Built: `src/analysis/statemachine.{c,h}` (Nick, 2026-12-03).** `classify()` runs every 30 s:
  - **toward better** (to MARGINAL or GOOD): only after 5 better verdicts in a row (2.5 min), and only
    as far as the **worst** of them (GOOD GOOD MARGINAL GOOD GOOD gives MARGINAL);
  - leaving **POOR or MARGINAL** for better also needs **10 min** in the current state. Leaving UNKNOWN
    doesn't: UNKNOWN means a sensor is missing, not an opinion about the sky, and a replugged sensor
    at the demo should recover in minutes, not ten;
  - **toward worse, and anything to POOR or UNKNOWN:** at once. A false GOOD sends someone outside for
    nothing; a late GOOD costs little. That asymmetry is the argument.
  - DAYLIGHT/TWILIGHT follow the sun at once; they are not opinions.
- Every change: `INFO fusiond state from=GOOD to=UNKNOWN rules=0x4 confidence=0.41` and a STATE
  record. Also a STATE record every 10 min without a change.
- The 10 features every 150 s as FEATURE records (`m4-plan.md`).

**Demo-day chain, end to end:** staff pull the MLX90614 → `cloudd` fails 3 reads, exits 3
(`ERROR cloudd absent`) → `dskyd` marks it DEAD (`ERROR dskyd cloudd absent`) → within 30 s
`fusiond` goes UNKNOWN (`INFO fusiond state ... to=UNKNOWN rules=SENSOR_MISSING`) → `dsq status`
says so → plug back in → re-probe within 60 s → samples → state recovers.

## `dsq status` (our own interface for "honest reporting")

**Built: `src/dsq/status.{c,h}` (Nick, 2026-12-03).** Prints the current state, since when, its rules in
words, confidence, each sensor's freshness and latest fault, and `dskyd`'s last heartbeat, read from the
store file. No socket to `fusiond` is needed: the STATE and HEARTBEAT records are already in the file.
**Changed from the first version of this plan:** "hub not reporting" means no `fusiond` record *of any
kind* for 5 minutes (not "newest STATE older than 2 minutes"): `fusiond` writes STATE only on a change or
every 10 min, so the old rule would cry wolf, while its FEATUREs come every 150 s. Then
`state: UNKNOWN (hub not reporting)`, what it last said, exit 2. Ages use the monotonic clock, so a wrong
wall clock can't fake freshness; `--replay` judges a file as of its last record.

## The soak

**How to run it** (on `darksky.local`, from the repo, after `make all`):

```sh
tools/install-service.sh                  # once; asks for sudo; installs, doesn't start
sudo systemctl enable --now dskyd         # starts the soak; write the time down
tools/inject.sh kill9 cloudd              # a fault: logged PROVOKED first, then done
tools/inject.sh unplug cloudd start       # then pull the MLX90614's wire; 10 min later:
tools/inject.sh unplug cloudd end         # then plug it back in
tools/inject.sh pause cloudd start         # a hang (SIGSTOP); ... pause cloudd end (SIGCONT)
tools/inject.sh note "anything worth saying in the log"
./build/dsq status ~/dsm/data/seg-000001.dsm
sudo systemctl stop dskyd                 # the orderly end at 48 h
```

**First, `make soakcheck` on the Pi** (1 hour, its own folders under `~/dsm/soakcheck`, never the real soak's):
it runs the system under `dskyd`, injects `kill -9` of `cloudd`, `stored` and `fusiond` and a 3-minute
`cloudd` pause, and reads the log for detect → degrade → recover, heartbeats, no storm, and an orderly stop.
PASS or FAIL with reasons. `MINUTES=30` for a shorter one.

Everything lands in `~/dsm/log/soak.log`, one file, in order. The unit uses `KillMode=mixed`, so `systemctl
stop` sends SIGTERM to `dskyd` alone and it stops `stored` last; `Restart=on-failure` brings `dskyd` back if it
dies.

- **Where:** `darksky.local` at a window, live sensors, through `dskyd` under a systemd unit with
  `Restart=on-failure`. Start it, write down the start time.
- **Faults, each one written into the log first** (`tools/inject.sh` appends `PROVOKED fault=…`):
  1. ~hour 6: `kill -9` of `cloudd` (can be scheduled with `at`);
  2. ~hour 20: **unplug the MLX90614 for 10 minutes** (needs a person);
  3. ~hour 30: `kill -9` of `stored`.
- **End at 48 h:** `systemctl stop`, which is the orderly SIGTERM. Copy `soak.log` and the store
  files out unedited.
- **Evidence we can then print** for the report: hourly RSS per process (leak check), `dsq gaps`
  (no seq gaps outside the faults), each fault's detect → degrade → recover lines.

## Who does what (decide 3)

| Part | Size | Proposed |
|---|---|---|
| `dskyd` + systemd unit + `inject.sh` | biggest | **Nick started it 2026-12-03 at his call** (restart policy built); was Liam's (mechanism E). Both should settle who defends E |
| `classify()` + its tests | medium, Mac-testable | **Nick** (built 2026-12-03) |
| `fusiond` (reads the store, state machine, writes STATE/FEATURE) | medium | **Nick** (built 2026-12-03; not yet on Linux) |
| `store_scan_from` (read only the new records) | small | Liam |
| `dsq status`, `dsq gaps`, `dsq heartbeats` | small | Nick |
| Linux build check, then `make deploy` + soak on the Pi | — | Nick (has the Pi) |
| README (clean Pi → running), `EVALUATION.md`, `DESIGN.md` changelog | medium | both |
| PROMPTLOG, REFLECTION, transcripts | — | **each of us, our own** |

Whoever writes a part answers for it alone on demo day, including a live change to it.

## Order

1. Both of us agree on decides 1–3 (today).
2. Code by Saturday Dec 5, tested on Mac/Linux, then on the Pi with a 1-hour practice run
   (`make soakcheck`).
3. Soak starts by Sunday Dec 6 morning; runs while we write `EVALUATION.md`, the README and the
   process files.
4. Soak ends Tuesday Dec 8 morning; package; submit Dec 9.
