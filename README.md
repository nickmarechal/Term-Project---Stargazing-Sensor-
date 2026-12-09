# Dark Sky Monitor

CS 370 (Operating Systems), Colorado State University, Fall 2026. Prof. Shrideep Pallickara.
**Team:** Nick Marechal, Liam Sagal.

An offline Raspberry Pi that watches one site's night sky and says whether tonight is worth setting a
telescope up for: **GOOD / MARGINAL / POOR / UNKNOWN**, with the reasons and a confidence score. It fuses
a brightness sensor (TSL2591), a sky infrared thermometer (MLX90614) and an air sensor (BME280), plus the
sun and moon's positions computed on the device. **Why two kinds of sensor:** at a dark site an overcast
sky is *darker* than a clear one, so a light meter alone would call the worst night of the month GOOD.
The IR sensor sees the cloud. Who it's for and why: [`PROBLEM.md`](PROBLEM.md).

> **Status, 2026-12-08 (M4).** Everything below builds and passes its tests on macOS and on the Pi
> (`darksky.local`). **The 48-hour soak is done** (2026-12-06 10:28 → 2026-12-08 10:29, indoors, live
> sensors): two injected faults detected and recovered, memory flat, 234,821 records, 0 bad. Raw log and
> data: [`soak/2026-12-06/`](soak/2026-12-06/). **After the soak**, the brightness sensor got automatic
> range (it read 0 in the dark at its old fixed setting); that one program hasn't had a soak, only unit
> tests and 19 minutes live. Where we are: [`docs/progress-log.md`](docs/progress-log.md).

## From a blank Pi to a running device

**Hardware:** a Raspberry Pi 4 (any RAM), a microSD card (16 GB is plenty), a USB-C supply that keeps
`vcgencmd get_throttled` at `0x0`, a TSL2591, a **3.3 V** MLX90614 (GY-906), a BME280, a breadboard and
jumper wires. Parts and why: [`docs/bill-of-materials.md`](docs/bill-of-materials.md).

**1. The OS.** Flash **Raspberry Pi OS Lite (64-bit)** with Raspberry Pi Imager. In Imager's settings:
a hostname (ours is `darksky`), a user, SSH on, your Wi-Fi, timezone `America/Denver`. Boot it, then
from another computer:

```sh
ssh <user>@<hostname>.local
sudo apt update && sudo apt full-upgrade -y
sudo apt install -y git build-essential i2c-tools valgrind rsync
sudo raspi-config nonint do_i2c 0          # turn the I2C bus on
sudo reboot
```

**2. Wiring.** With the Pi **unplugged**. All three sensors share one I2C bus at 3.3 V. **Never use pins
2 or 4 (5 V):** the Pi's pins are not 5 V tolerant.

| Pi pin | Goes to |
|---|---|
| 1 (3.3 V) | TSL2591 VIN, MLX90614 VIN, BME280 VCC, **and BME280 CSB** (selects I2C) |
| 6 (GND) | all three GND, **and BME280 SDO** (selects address `0x76`) |
| 3 (SDA) | all three SDA |
| 5 (SCL) | all three SCL |

Power on, then check that all three answer:

```sh
sudo i2cdetect -y 1        # expect 29 (TSL2591), 5a (MLX90614), 76 (BME280)
```

**3. Build and test.**

```sh
git clone https://github.com/nickmarechal/Term-Project---Stargazing-Sensor-.git term-project
cd term-project            # or: unpack the submitted tar and cd into it
make all                   # -Wall -Wextra -Werror; must print no warnings
make test                  # unit tests: "N checks, 0 failed"
./build/sensorcheck        # reads each sensor once: expect VALID three times
make soakcheck MINUTES=30  # optional: a 30-minute rehearsal with injected faults, PASS/FAIL
```

**4. Run it, and keep it running.**

```sh
tools/install-service.sh               # installs the systemd service (asks for sudo); doesn't start it
sudo systemctl enable --now dskyd      # start now and at every boot
```

The Pi has no battery-backed clock (no RTC), so it needs **network time once after each boot**. Until the
clock is synced, `dsq status` shows `UNKNOWN` with `why: clock not synced` rather than guessing where the
sun is. After that it works with the network unplugged.

**5. Look at it.**

```sh
./build/dsq status ~/dsm/data/seg-000001.dsm       # the verdict now, its reasons, each sensor
./build/dsq analyze ~/dsm/data/seg-000001.dsm      # the night so far, one line per 10 minutes
./build/dsq dump ~/dsm/data/seg-000001.dsm -n 20   # the last 20 raw records
tail -f ~/dsm/log/soak.log                          # every program's log, in one file
```

**6. Stop it.** `sudo systemctl stop dskyd`: stops the sensor programs, then storage last, and exits 0.

## Break it on purpose

The system is built to notice and say so. Every one of these is written into the log **before** it
happens, marked `PROVOKED`:

```sh
tools/inject.sh kill9 cloudd           # kill the IR sensor's program: restarted within ~1 s, as run 1
tools/inject.sh kill9 stored           # kill storage: restarted; the sensors reconnect on their own
tools/inject.sh pause cloudd start     # freeze it (a hang)...
tools/inject.sh pause cloudd end       # ...and let it go
tools/inject.sh unplug cloudd start    # then pull the MLX90614's wire; replug, then: unplug cloudd end
```

**Unplugging the IR sensor**, what you should see: its program fails 3 reads and exits "sensor absent";
the supervisor logs `ERROR absent name=cloudd action=reprobe_60s` and tries again every 60 s; within about
30 s `fusiond` logs `INFO state from=GOOD to=UNKNOWN rules=0x4` (a sensor is missing); `dsq status` says
`UNKNOWN`, `why: a sensor is missing`, `cloud STALE … last fault: read failed (errno …)`, and the other
two sensors `ok`. Replug it: the supervisor's next 60 s re-probe brings it back, and the state recovers a
few minutes later (once there's a full minute of new data and then 5 good checks in a row). This chain is
shown by the tests on synthetic data; **on the real wire it has not been run yet.**
**Why UNKNOWN and not a guess:** without the IR, a dark overcast sky looks like a great night.

## How it works

Seven single-threaded processes, each restartable alone. Design and every decision: [`DESIGN.md`](DESIGN.md)
and [`docs/d3-plan.md`](docs/d3-plan.md).

```
 skyd (TSL2591, 5 s)  cloudd (MLX90614, 1 s)  envd (BME280, 10 s)     each sensor in its own process
         \                    |                    /
          +---- one sealed 48-byte record per message, AF_UNIX SOCK_SEQPACKET ----+
                                      |                                         |
                                   stored ---- the only writer ---> store file   fusiond: every 30 s reads
                                                (CRC per record,   <-----------  the new records, computes
                                                 crash recovery)                 features, sun/moon, verdict;
 dskyd: starts all of them, restarts any that die, hourly heartbeat              writes FEATURE/STATE back
 dsq: reads the store file, read-only (dump, analyze, status)
```

**The two OS mechanisms** (spec menu):
- **D, crash-consistent storage:** fixed-size CRC-sealed records, append-only; on start, recovery keeps
  every record up to the first damaged one and cuts the rest; `fsync` every 60 s. Shown at M3 with a
  `kill -9` and a provoked torn tail ([`docs/m3-checkpoint.md`](docs/m3-checkpoint.md)).
- **E, multi-process + IPC + supervisor:** `dskyd` restarts crashed children with 1 → 60 s backoff, treats
  "sensor absent" (exit 3) as DEAD with a 60 s re-probe, stops restart storms (5 in 300 s), and logs a
  heartbeat with each process's memory and CPU.

**The verdict** ([`src/analysis/classify.c`](src/analysis/classify.c)): veto rules in order: clock not
synced → UNKNOWN; sun up or twilight; IR missing or too little data → UNKNOWN; then every remaining rule
(overcast, dew, broken cloud, unstable brightness, moonlight, brightness sensor missing) is checked, the
worst result wins, and **every rule that fired is reported**. A state machine
([`statemachine.c`](src/analysis/statemachine.c)) makes bad news immediate and good news wait for 5 checks
in a row. **The thresholds are placeholders, not fitted to real nights yet** (see Limits).

## Tests

| Command | What it checks | Where |
|---|---|---|
| `make test` | every portable part: records, storage and recovery, conversions, ephemeris (vs NASA/JPL), features, classifier, state machine, `fusiond`'s hub, `dsq` | macOS and Linux |
| `make asan` | the same under AddressSanitizer + UBSan; any finding fails it | macOS and Linux |
| `make itest` | the real `stored` over its socket, incl. `kill -9` and recovery | Linux only |
| `make memcheck` | the tests and `itest` under valgrind | Linux only |
| `make supertest` | the real `dskyd` with fake children: start order, `kill -9` restart, absent sensor, backoff, orderly stop (and, on Linux, children leaving when `dskyd` dies) | macOS and Linux |
| `make soakcheck` | 1 hour on live sensors: injected faults, detect → degrade → recover, heartbeats, orderly stop | the Pi |
| `tools/valgrind-pipeline.sh` | every program under valgrind together on live sensors | the Pi |

Test data that isn't from the real sky (`build/mkscene` scenes, the fake children) is **marked
`SYNTHETIC`** in every record and in every report that shows it. It proves code paths, never accuracy.

## Limits (honest list)

- **No real-sky validation yet.** The classifier's thresholds (10 and 18 °C, 1.5 °C, 0.2 mag) are
  placeholders from general cloud-sensor practice. Every accuracy claim waits on real nights and an
  observation log.
- **Brightness is relative**, never an absolute sky quality reading: we have no reference meter. Its
  noise floor (the sensor sealed at 9876x / 600 ms) isn't measured yet, so we can't yet say how dark a
  sky it can tell apart.
- **The soak ran before automatic range.** The 48-hour run used `skyd` with a fixed 25x / 100 ms setting
  (`81d3d10`), which read 0 in the dark 35% of the time; the current `skyd` has unit tests and 19 minutes
  live on the device behind it, not 48 hours.
- **The soak was indoors**, so its night verdicts (POOR, "overcast": the IR sensor saw a warm ceiling)
  show the pipeline working, not sky accuracy.
- **No humidity correction yet** for the IR reading, and no site baseline: GOOD is shown with "darkness
  not rated yet".
- **A torn segment header isn't repaired:** if a crash leaves a segment file shorter than its
  24-byte header, `stored` refuses it instead of recreating it, and won't start until the file is
  moved aside (decision 18 in `DESIGN.md`, never implemented).
- **No hang detection in the supervisor;** a frozen program shows up as stale data and an UNKNOWN verdict
  instead.
- **No RTC:** offline after a reboot, the device says UNKNOWN until it gets network time.
- More, with numbers, in [`EVALUATION.md`](EVALUATION.md) and [`DESIGN.md`](DESIGN.md)'s changelog.

## The network boundary

The device makes **no network calls** (spec §3.3); only the operating system's own time sync uses the
network. Check it in a second:

```sh
grep -rnE 'AF_INET|PF_INET|getaddrinfo|gethostbyname|curl|https?://' src/    # prints nothing
```

## Repository map

```
src/common/      record format, CRC-32, logger                          (Nick)
src/store/       storage library + recovery (Nick); stored, client, scan (Liam)
src/sensors/     I2C, chip drivers, conversions, skyd/cloudd/envd        (Nick)
src/analysis/    ephemeris, features, classifier, state machine          (Nick)
src/fusiond/     the hub: reads the store, decides, writes verdicts      (Nick)
src/super/       dskyd, the supervisor, and its restart policy           (Nick; mechanism E, see d3-plan.md)
src/dsq/         dump (Liam); analyze, status (Nick)
tests/           unit tests, integration tests, synthetic scenes, fake children
tools/           soak and test tooling (inject, soakcheck, service install, JPL fetch)
docs/            design review, plans per milestone, hardware log, progress log, checkpoint evidence
transcripts/     raw Claude Code sessions, per partner, per milestone
CLAUDE.md        team rules; PROBLEM.md the memo; DESIGN.md the design; EVALUATION.md the evaluation
```

Development on a Mac works for everything portable (`make test`, `make asan`, `make supertest`); the
sensor programs, `stored` and `fusiond` need Linux. `make deploy PI=<user>@<host>` copies the tree to a
Pi.
