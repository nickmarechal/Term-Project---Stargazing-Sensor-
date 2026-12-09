# Prompt Log — Nick Marechal

Prompts are quoted as I typed them, from my transcripts in `transcripts/nick/`. Times are Mountain
Time (the transcripts store UTC).

## Required coverage (spec §12)

- [x] **Revised plan:** Episodes 1, 2, 8
- [x] **Rejected output / pushed back:** Episode 10
- [x] **Tool-output debugging loop with real hardware evidence:** Episodes 3, 4, 7, 8
- [x] **Review of my partner's work:** Episode 9

---

## Episode 1: Revised Plan — Always-On Instead of Night-Only (2026-10-06)
- **What I asked:** "Ideally we would only turn it on at night. or in evening so it can determine it, it will only run when we turn it on and off" (10-06, 7:51 pm), then "it just needs to make sure all the sensors can work for a continous 48 hours with accuracy whenever its powred on" (8:30 pm).
- **Context:** We were deciding whether the device needed a real-time clock, which led to how it should run day to day.
- **What came back:** Night-only power would break the required 48-hour continuous soak, and it contradicts my own problem memo, which argues the device is useful because it is already watching the sky at 3 a.m. when nobody is awake to switch it on. Suggestion: run 24/7 and let the state machine decide when to speak.
- **Outcome:** The device runs 24/7. It reports `DAYLIGHT` / `TWILIGHT` until the sun is below −18°, and only then emits `GOOD` / `MARGINAL` / `POOR` / `UNKNOWN`. That is the design the 48-hour soak ran.
- **My judgment:** I agreed once it was pointed out that turning it off during the day would break the 48-hour soak and go against my own 3 a.m. argument in the memo. My idea of only judging at night wasn't wrong. It just belonged in the state machine, not in turning the power off.

## Episode 2: Revised Plan — Three Sensors Instead of Two (2026-09-23, `ea12720`)
- **What I asked:** The night before (09-22, 8:31 pm): "You know I can only build this with a raspberry pi and 2 sensor." On 09-23 at 6:31 pm I gave it a structured design-review prompt: "act as a senior embedded systems engineer, Linux systems architect, sensor-fusion engineer, and technical project lead" and review Dark Sky Monitor.
- **Context:** I thought the spec allowed only two sensors. It actually requires *at least* two physically distinct sensors that cooperate.
- **What came back:** A 20-section design review (`docs/design-review.md`). Its first change: add a third sensor (BME280: humidity, temperature, pressure). Water vapour radiates in the same infrared band the cloud sensor (MLX90614) looks through, so a humid *clear* sky can look like overcast to the IR sensor alone. Humidity is needed to correct for it.
- **Outcome:** The design and parts order became TSL2591 + MLX90614 + BME280 (`ea12720`). The same review recorded eight other changes, including mechanisms D + E and rejecting C and F.
- **My judgment:** Once I saw that the spec means at least two sensors, not exactly two, adding the BME280 made sense so humidity wouldn't fool the IR reading. I took the humidity claim on trust during design, which was fine as long as the hardware got proven later. The BME280 itself is proven (chip ID `0x60`, and it read the whole soak). The humidity correction was never fitted, because that needs real outdoor nights and the soak was indoors. The README lists that as a limitation.

## Episode 3: Hardware Evidence — "Alive" Has to Be Proven (2026-10-28, `b527bf2`)
- **What I asked:** "ok if i told u i got all the wires working and stuff can u update it?" (10-28, 11:29 am), right before the M2 deadline.
- **What came back:** No. The docs can only say the sensors are alive with evidence from the Pi, not on my word. It offered to walk me through the wiring instead.
- **Outcome:** I wired all three sensors that afternoon (with two wiring diagrams). Evidence recorded in `docs/hardware-log.md` §1–2 (`b527bf2`):
  - `i2cdetect` showed `0x29` (TSL2591), `0x5a` (MLX90614), `0x76` (BME280);
  - BME280 chip ID `0x60` = genuine (a `0x58` would have been a BMP280 with no humidity sensor, still returnable);
  - TSL2591 ID `0x50`; MLX ambient 18.79 °C, object 19.33 °C; light CH0 32 / CH1 9.
  - My own sanity checks: I compared the temperature to our house thermostat (62 °F) and asked about the margin of error, and I covered the light sensor and had it read again to see the count drop.
- **My judgment:** It cost me an afternoon right before a deadline, but waiting for `i2cdetect`, the chip IDs and real readings was the right call. "It works, trust me" isn't proof anyone can check. Comparing to our thermostat and covering the light sensor showed me the readings really reacted to the room.

## Episode 4: Debugging Loop — Valgrind Finds Uninitialised Bytes in the I2C Layer (2026-10-28, `e99152b`)
- **What I asked:** "commit and push it, then do the crash demo followed by valgrind on senor program, then the checkpint and transcript" (10-28, 4:47 pm).
- **Tool output:** The first valgrind run on the Pi reported `Syscall param ioctl(I2C_RDWR) points to uninitialised byte(s)` in `src/sensors/i2c.c`.
- **Diagnosis:** Designated initializers don't zero the compiler's padding bytes inside `struct i2c_msg` and `struct i2c_rdwr_ioctl_data`, so uninitialised bytes reached the kernel. The Mac tests could never see this: the I2C code only runs on Linux.
- **Outcome:** `memset` each struct to zero before filling it. Valgrind on the Pi then reported 0 errors (evidence in `docs/m3-checkpoint.md`, `e99152b`).
- **My judgment:** Padding is empty space the compiler puts between or after struct fields, and designated initializers don't always zero it. Sending those garbage bytes to the kernel is exactly the kind of valgrind finding that caps a component at 50%. Running valgrind on the real Pi caught something my Mac tests couldn't even reach.

## Episode 5: Agent Error, Self-Corrected — `inject.sh` Killed macOS's Own `cloudd` (2026-12-03, `fcb58df`)
- **What happened:** While testing fault injection on my Mac, `inject.sh kill9 cloudd` killed a process named `cloudd`. The agent told me it "could only have been a fake" without checking.
- **What came back later:** After my next prompt ("push it and work on make soakcheck", 12-03, 12:01 pm), the agent corrected itself before I noticed: it had almost certainly killed **Apple's iCloud daemon**, which is also named `cloudd`. macOS restarted it within a minute.
- **Root cause:** `inject.sh` found its target by name alone.
- **Outcome:** `inject.sh` now acts only on `dskyd` itself or `dskyd`'s own children (`fcb58df`); the log entry was corrected.
- **Honest note:** I did not catch this myself. The agent caught its own claim.
- **My judgment:** I didn't catch this myself because I was moving fast and trusted the explanation. It showed me how risky an unchecked claim is, and why a script that kills processes should only touch `dskyd`'s own children, never anything that just has the same name.

## Episode 6: Tool-Output Debugging Loop — GCC on the Pi Catches What Clang Missed (2026-12-06, `81d3d10`)
- **What I asked:** "once its warmed up, deploy the new code and build it, then check to see if its gathering correct data" (12-06, 12:46 am).
- **Tool output:** The first Linux build of `dskyd` and `supertest` failed with `-Werror=format-truncation`: `snprintf` could cut a program path or a test string short. Clang on macOS never warned.
- **Outcome:** `dskyd` now sizes the buffer for the longest name and refuses to start a program at a cut-off path; `supertest`'s buffers fit the worst case. On the Pi after the fix: `make test` 1290/0, `itest` 137/0, `supertest` 29/0, memcheck 0 errors (`81d3d10`).
- **My judgment:** Building on the Pi with GCC caught a real problem that Clang on my Mac missed. Refusing to start with a cut-off path is much safer than running it and failing in a confusing way later.

## Episode 7: Debugging Loop with Real Evidence — Rehearsal 1 FAIL and the Root-Owned `soak.log` (2026-12-06, `3bd2da7`, `3555634`)
Two separate problems, both solved by reading the log instead of guessing.
- **Problem A, the rehearsal.** I asked: "ok its plugged in, run the rehearsal, but first explain how the rehersal works" (12-06, 1:24 am), then went to bed.
  - Rehearsal 1 reported **FAIL** on one check ("`dsq status` shows cloud STALE").
  - The log showed the *system* worked: the IR sensor was paused at 01:44:53, the state went `UNKNOWN` at 01:45:24 (31 s), and after release it recovered to `POOR` at 01:48:54.
  - The *test script* was wrong: its UNKNOWN check counted lines already in the log, so it ran `dsq status` before `cloudd` had gone stale.
  - Fixed `tools/soakcheck.sh` to wait for a *new* line (`3bd2da7`). Rehearsal 2 (30 min, live sensors) passed every check.
- **Problem B, during the real soak.** The fault scheduled for 4:29 pm on 12-06 never happened, and nothing said so (its output went to `/dev/null`).
  - I ran the fault command by hand that evening ("ok i just ran the kill switch, check if it worked", 10:52 pm) and got `Permission denied` in my terminal.
  - `ls -l` showed `soak.log` owned by `root root`: systemd's `StandardOutput=append:` had created the file as root, so `inject.sh` (running as me) couldn't write its record of the fault, and under `set -eu` it stopped before acting.
  - I fixed it live with `sudo chown` without restarting the soak. Then the script was fixed so it creates the log as the user before installing the service (`3555634`).
- **My judgment:** In Rehearsal 1 the system went `UNKNOWN` in 31 seconds and recovered by itself, so the system was fine and the test script was what needed fixing. In the soak, running the fault by hand and seeing `Permission denied` is what tipped me off. Silent failures are the worst kind, because nothing tells you something broke until you go looking.

## Episode 8: Revised Plan + Hardware Evidence — Automatic Range for the Light Sensor (2026-12-08, `916a6e6`, `3ec09b6`)
- **What I asked:** "whats the best way to handle the non sensitivity problem" (11:37 am), then pushed on the cause: "keep in mind the sensor was stores in my room in like a covered but open drawer kinda thing. could that be why it was reading 0 cuse my room is dark for a good portion of the day? or is it still safer to turn up the sensitiie" (11:43 am).
- **Evidence:** In the soak, 35% of light readings were 0 at the fixed 25x gain / 100 ms setting.
- **What came back:** The drawer explains *when* it read 0 (the zeros started right after sunset on 12-06 and stopped right after sunrise on 12-08). But a dark moonless sky (~0.001 lux) is 100–1,000 times below one count at that setting, so outdoors it would read 0 on exactly the nights the device exists to judge. The drawer didn't cause the bug, it exposed it early.
- **Plan revisions before any code:**
  1. "Throw away the reading after a gain change" → not needed: readings are 5 s apart and the longest measurement is 600 ms.
  2. "Remember the current setting in a variable" → read it back from the chip on every reading, so the record always matches what the chip really used.
- **Hardware evidence:**
  - `i2cget` showed the chip held the setting written (`0x20`).
  - Measured gain ratios 17.2x and 23.3x against the datasheet's 17.1x and 23.1x (within 1%).
  - Dark room: about 1,140 counts at 9876x, against about 3 with the old setting.
- **Testing:** 4,227 checks, 0 failed. I also checked the tests with 6 deliberately broken copies of the code (mutants), and all were caught. The first round gave stale results: `make` skipped a rebuild when the file was restored in the same second as the build. Every mutant was re-run after deleting `build/test_all` first.
- **My judgment:** Asking about the drawer made me check whether the zeros were just my dark room or a real problem for dark skies. It turned out to be a real problem. Reading the setting back from the chip means the record always matches what the chip actually used, instead of trusting a variable that could get out of sync. Deleting `build/test_all` between mutant runs was needed because `make` can skip a rebuild when a file changes in the same second.

## Episode 9: Review of Teammate's Work — Liam's Design Decisions (`2deadc7`, talk date: 2026-10-28)
- **Context:** On 10-27 Liam wrote `DESIGN.md` alone and proposed 11 decisions in my area. I confirmed them on 10-28 (`2deadc7`). Liam and I went through them together in person.
- **The decisions included:**
  - storage segments without a `MANIFEST` file;
  - the write / `fsync` cadence;
  - recreating a segment whose header is torn;
  - sequence numbers counted per (source, run), with a START record;
  - my ownership of features, ephemeris and `dsq`'s query commands.
- **What I questioned:** I asked Liam how segment recovery and ordering work without a `MANIFEST` file—specifically how a torn header is detected and recreated, and how `(source, run)` sequence numbers and `START` records stay consistent across restarts and `fsync` intervals.
- **Liam's answer:** Liam explained that segments are self-describing from the filesystem directory and their on-disk headers, so scanning the directory in segment order removes the need for a separate `MANIFEST` that could drift out of sync. If a crash leaves a header torn or incomplete, validation catches the bad header and recreates a clean segment. Each new process run writes a `START` record and counts sequence numbers per `(source, run)`, so a gap inside one run is provable data loss, while a restart starts a new run instead of looking like a gap.
- **What changed:** Nothing in the storage design needed changing after his explanation; we kept all 11 decisions and confirmed the boundary where Liam owns storage persistence (and wrote `dsq dump`) and I own features, ephemeris, and `dsq`'s query commands. Later we found decision 18 was never implemented: `store_open` detects a torn header but refuses the file instead of recreating it, so `stored` won't start on that segment. It's listed as a known limitation.
- **My judgment:** Going through the decisions with Liam in person helped me see how his storage choices affect how `dsq` and my code read records back. The design didn't need changes, but walking through torn headers and restarts made the line between his storage code and my query code much clearer.

## Episode 10: Rejected / Pushed Back — No Second Rehearsal of the New Light Code (2026-12-08)
- **What came back first:** After the automatic-range change (Episode 8), the agent recommended a 30-minute rehearsal of the new `skyd` on the Pi.
- **What I said:** "i dont need to do another soak. the soak if just proof it can work and is self functioning" (12:33 pm).
- **Outcome:** Accepted. The docs say plainly that the 48-hour soak ran on the *old* `skyd`, and that the new automatic range was tested by unit tests and live readings but not soaked (`README.md`, `DESIGN.md` changelog, `EVALUATION.md`).
- **My judgment:** Another 30-minute rehearsal wasn't worth it. The 48-hour soak already proved the system runs on its own, and the new auto-range code was checked with unit tests and live readings. Writing down plainly that the soak ran before auto-range is better than pretending it covered code added afterward.
