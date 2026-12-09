# Prompt Log — Nick Marechal

Prompts are quoted as I typed them, from my transcripts in `transcripts/nick/`. Times are Mountain
Time (the transcripts store UTC).

## Required coverage (spec §12)

- [x] **Revised plan:** Episodes 1, 2, 8
- [x] **Rejected output / pushed back:** Episode 10
- [x] **Tool-output debugging loop with real hardware evidence:** Episodes 3, 4, 7, 8
- [ ] **Review of my partner's work:** Episode 9 (to finish)

---

## Episode 1: Revised Plan — Always-On Instead of Night-Only (2026-10-06)
* **What I asked:** "Ideally we would only turn it on at night. or in evening so it can determine it, it will only run when we turn it on and off" (10-06, 7:51 pm), then "it just needs to make sure all the sensors can work for a continous 48 hours with accuracy whenever its powred on" (8:30 pm).
* **Context:** We were deciding whether the device needed a real-time clock, which led to how it should run day to day.
* **What came back:** Night-only power would break the required 48-hour continuous soak, and it contradicts my own problem memo, which argues the device is useful because it is already watching the sky at 3 a.m. when nobody is awake to switch it on. Suggestion: run 24/7 and let the state machine decide when to speak.
* **Outcome:** The device runs 24/7. It reports `DAYLIGHT` / `TWILIGHT` until the sun is below −18°, and only then emits `GOOD` / `MARGINAL` / `POOR` / `UNKNOWN`. That is the design the 48-hour soak ran.
* **My judgment:** `[TODO, my words: did I agree right away or argue? Why was my instinct (only judge at night) still right, just in the wrong place?]`

## Episode 2: Revised Plan — Three Sensors Instead of Two (2026-09-23, `ea12720`)
* **What I asked:** The night before (09-22, 8:31 pm): "You know I can only build this with a raspberry pi and 2 sensor." On 09-23 at 6:31 pm I gave it a structured design-review prompt: "act as a senior embedded systems engineer, Linux systems architect, sensor-fusion engineer, and technical project lead" and review Dark Sky Monitor.
* **Context:** I thought the spec allowed only two sensors. It actually requires *at least* two physically distinct sensors that cooperate.
* **What came back:** A 20-section design review (`docs/design-review.md`). Its first change: add a third sensor (BME280: humidity, temperature, pressure). Water vapour radiates in the same infrared band the cloud sensor (MLX90614) looks through, so a humid *clear* sky can look like overcast to the IR sensor alone. Humidity is needed to correct for it.
* **Outcome:** The design and parts order became TSL2591 + MLX90614 + BME280 (`ea12720`). The same review recorded eight other changes, including mechanisms D + E and rejecting C and F.
* **My judgment:** `[TODO, my words: did I check the humidity claim, or take it on trust? What did I think when I found out the spec allows more than two?]`

## Episode 3: Hardware Evidence — "Alive" Has to Be Proven (2026-10-28, `b527bf2`)
* **What I asked:** "ok if i told u i got all the wires working and stuff can u update it?" (10-28, 11:29 am), right before the M2 deadline.
* **What came back:** No. The docs can only say the sensors are alive with evidence from the Pi, not on my word. It offered to walk me through the wiring instead.
* **Outcome:** I wired all three sensors that afternoon (with two wiring diagrams). Evidence recorded in `docs/hardware-log.md` §1–2 (`b527bf2`):
  * `i2cdetect` showed `0x29` (TSL2591), `0x5a` (MLX90614), `0x76` (BME280);
  * BME280 chip ID `0x60` = genuine (a `0x58` would have been a BMP280 with no humidity sensor, still returnable);
  * TSL2591 ID `0x50`; MLX ambient 18.79 °C, object 19.33 °C; light CH0 32 / CH1 9.
  * My own sanity checks: I compared the temperature to our house thermostat (62 °F) and asked about the margin of error, and I covered the light sensor and had it read again to see the count drop.
* **My judgment:** `[TODO, my words: why the evidence rule was right even though it cost me an afternoon; what the thermostat and cover tests told me.]`

## Episode 4: Debugging Loop — Valgrind Finds Uninitialised Bytes in the I2C Layer (2026-10-28, `e99152b`)
* **What I asked:** "commit and push it, then do the crash demo followed by valgrind on senor program, then the checkpint and transcript" (10-28, 4:47 pm).
* **Tool output:** The first valgrind run on the Pi reported `Syscall param ioctl(I2C_RDWR) points to uninitialised byte(s)` in `src/sensors/i2c.c`.
* **Diagnosis:** Designated initializers don't zero the compiler's padding bytes inside `struct i2c_msg` and `struct i2c_rdwr_ioctl_data`, so uninitialised bytes reached the kernel. The Mac tests could never see this: the I2C code only runs on Linux.
* **Outcome:** `memset` each struct to zero before filling it. Valgrind on the Pi then reported 0 errors (evidence in `docs/m3-checkpoint.md`, `e99152b`).
* **My judgment:** `[TODO, my words: why this matters with ASan/valgrind findings capping a component at 50%; what padding is, in one sentence.]`

## Episode 5: Agent Error, Self-Corrected — `inject.sh` Killed macOS's Own `cloudd` (2026-12-03, `fcb58df`)
* **What happened:** While testing fault injection on my Mac, `inject.sh kill9 cloudd` killed a process named `cloudd`. The agent told me it "could only have been a fake" without checking.
* **What came back later:** After my next prompt ("push it and work on make soakcheck", 12-03, 12:01 pm), the agent corrected itself before I noticed: it had almost certainly killed **Apple's iCloud daemon**, which is also named `cloudd`. macOS restarted it within a minute.
* **Root cause:** `inject.sh` found its target by name alone.
* **Outcome:** `inject.sh` now acts only on `dskyd` itself or `dskyd`'s own children (`fcb58df`); the log entry was corrected.
* **Honest note:** I did not catch this myself. The agent caught its own claim.
* **My judgment:** `[TODO, my words: what this taught me about trusting confident claims nobody checked; whether I'd have caught it.]`

## Episode 6: Tool-Output Debugging Loop — GCC on the Pi Catches What Clang Missed (2026-12-06, `81d3d10`)
* **What I asked:** "once its warmed up, deploy the new code and build it, then check to see if its gathering correct data" (12-06, 12:46 am).
* **Tool output:** The first Linux build of `dskyd` and `supertest` failed with `-Werror=format-truncation`: `snprintf` could cut a program path or a test string short. Clang on macOS never warned.
* **Outcome:** `dskyd` now sizes the buffer for the longest name and refuses to start a program at a cut-off path; `supertest`'s buffers fit the worst case. On the Pi after the fix: `make test` 1290/0, `itest` 137/0, `supertest` 29/0, memcheck 0 errors (`81d3d10`).
* **My judgment:** `[TODO, my words: why building on the real target matters; why refusing to start is better than running a truncated path.]`

## Episode 7: Debugging Loop with Real Evidence — Rehearsal 1 FAIL and the Root-Owned `soak.log` (2026-12-06, `3bd2da7`, `3555634`)
Two separate problems, both solved by reading the log instead of guessing.
* **Problem A, the rehearsal.** I asked: "ok its plugged in, run the rehearsal, but first explain how the rehersal works" (12-06, 1:24 am), then went to bed.
  * Rehearsal 1 reported **FAIL** on one check ("`dsq status` shows cloud STALE").
  * The log showed the *system* worked: the IR sensor was paused at 01:44:53, the state went `UNKNOWN` at 01:45:24 (31 s), and after release it recovered to `POOR` at 01:48:54.
  * The *test script* was wrong: its UNKNOWN check counted lines already in the log, so it ran `dsq status` before `cloudd` had gone stale.
  * Fixed `tools/soakcheck.sh` to wait for a *new* line (`3bd2da7`). Rehearsal 2 (30 min, live sensors) passed every check.
* **Problem B, during the real soak.** The fault scheduled for 4:29 pm on 12-06 never happened, and nothing said so (its output went to `/dev/null`).
  * I ran the fault command by hand that evening ("ok i just ran the kill switch, check if it worked", 10:52 pm) and got `Permission denied` in my terminal.
  * `ls -l` showed `soak.log` owned by `root root`: systemd's `StandardOutput=append:` had created the file as root, so `inject.sh` (running as me) couldn't write its record of the fault, and under `set -eu` it stopped before acting.
  * I fixed it live with `sudo chown` without restarting the soak. Then the script was fixed so it creates the log as the user before installing the service (`3555634`).
* **My judgment:** `[TODO, my words: in A, why fix the test and not the system? In B, what tipped me off, and why a silent failure is the worst kind?]`

## Episode 8: Revised Plan + Hardware Evidence — Automatic Range for the Light Sensor (2026-12-08, `916a6e6`, `3ec09b6`)
* **What I asked:** "whats the best way to handle the non sensitivity problem" (11:37 am), then pushed on the cause: "keep in mind the sensor was stores in my room in like a covered but open drawer kinda thing. could that be why it was reading 0 cuse my room is dark for a good portion of the day? or is it still safer to turn up the sensitiie" (11:43 am).
* **Evidence:** In the soak, 35% of light readings were 0 at the fixed 25x gain / 100 ms setting.
* **What came back:** The drawer explains *when* it read 0 (the zeros started right after sunset on 12-06 and stopped right after sunrise on 12-08). But a dark moonless sky (~0.001 lux) is 100–1,000 times below one count at that setting, so outdoors it would read 0 on exactly the nights the device exists to judge. The drawer didn't cause the bug, it exposed it early.
* **Plan revisions before any code:**
  1. "Throw away the reading after a gain change" → not needed: readings are 5 s apart and the longest measurement is 600 ms.
  2. "Remember the current setting in a variable" → read it back from the chip on every reading, so the record always matches what the chip really used.
* **Hardware evidence:**
  * `i2cget` showed the chip held the setting written (`0x20`).
  * Measured gain ratios 17.2x and 23.3x against the datasheet's 17.1x and 23.1x (within 1%).
  * Dark room: about 1,140 counts at 9876x, against about 3 with the old setting.
* **Testing:** 4,227 checks, 0 failed. I also checked the tests with 6 deliberately broken copies of the code (mutants), and all were caught. The first round gave stale results: `make` skipped a rebuild when the file was restored in the same second as the build. Every mutant was re-run after deleting `build/test_all` first.
* **My judgment:** `[TODO, my words: why I questioned the drawer before accepting a fix; why reading back from the chip beats a variable.]`

## Episode 9: Review of Teammate's Work — Liam's Design Decisions (`2deadc7`, talk date: `[TODO]`)
* **Context:** On 10-27 Liam wrote `DESIGN.md` alone and proposed 11 decisions in my area. I confirmed them on 10-28 (`2deadc7`). Liam and I went through them together in person.
* **The decisions included:**
  * storage segments without a `MANIFEST` file;
  * the write / `fsync` cadence;
  * recreating a segment whose header is torn;
  * sequence numbers counted per (source, run), with a START record;
  * my ownership of features, ephemeris and `dsq`.
* **What I questioned:** `[TODO: which decisions I asked about, and what I asked]`
* **Liam's answer:** `[TODO]`
* **What changed:** `[TODO: what changed, or "nothing, and here's why I agreed"]`
* **My judgment:** `[TODO]`

## Episode 10: Rejected / Pushed Back — No Second Rehearsal of the New Light Code (2026-12-08)
* **What came back first:** After the automatic-range change (Episode 8), the agent recommended a 30-minute rehearsal of the new `skyd` on the Pi.
* **What I said:** "i dont need to do another soak. the soak if just proof it can work and is self functioning" (12:33 pm).
* **Outcome:** Accepted. The docs say plainly that the 48-hour soak ran on the *old* `skyd`, and that the new automatic range was tested by unit tests and live readings but not soaked (`README.md`, `DESIGN.md` changelog, `EVALUATION.md`).
* **My judgment:** `[TODO, my words: why the soak's job was already done; what the risk of skipping is, and why writing it down honestly covers it.]`
