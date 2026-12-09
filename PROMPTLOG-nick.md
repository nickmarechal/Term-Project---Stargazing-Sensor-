# Prompt Log — Nick Marechal

> **STATUS: IN PROGRESS.** Individual deliverable. **6–10 annotated episodes** required by M5.
>
> **Read this before filling it in:** raw transcript dumps score nothing here. *The annotation is
> the deliverable.* Each episode needs the prompt, what came back, and — the graded part — **my
> own judgment**: accepted / rejected / pushed back, and why. The demo-day defense includes
> defending one episode from this file out loud, so every entry must be something I can explain
> without notes.
>
> Build this incrementally. Writing it the week of M5 is both obvious to a grader and much harder.

## Required coverage (spec §12)

At minimum this file must include:

- [ ] One **revised plan** — a plan I changed before any code was written, and why.
- [ ] One **rejected diff** — output I turned down, with the reason.
- [ ] One **tool-output debugging loop** with **real hardware evidence** (`dmesg`, a timing
      capture, `/proc/interrupts` — not a verbal description of a sensor problem).
- [ ] One **review of my partner's work** — what I questioned, what the answer was, what changed.

## Candidate episodes (raw material — delete this section before submitting)

Facts from the project record, collected so I can pick 6–10 and write them up. The prompt, the
summary and **my judgment** in each episode below are mine to write.

| # | Date / commits | What happened | Could cover |
|---|---|---|---|
| 1 | 10-06 | I proposed powering the Pi only at night. Changed to run 24/7 and only *emit* verdicts after dark, because night-only breaks the continuous 48-hour soak and contradicts my memo's 3 a.m. argument | **revised plan** |
| 2 | 09-23, `ea12720` | Design review: three sensors, not two. Humidity makes a clear sky look cloudy to the IR sensor | revised plan |
| 3 | 10-28, `b527bf2` | I asked whether the docs could say the sensors were "alive" on my word alone. Answer: no, evidence only. So I wired them, and `i2cdetect` plus the chip IDs became the proof | **hardware evidence** |
| 4 | 10-28, `e99152b` | Valgrind on the Pi found uninitialized padding in the I2C layer, which the Mac tests couldn't see | **hardware/tool debugging loop** |
| 5 | 12-03, `fcb58df` | `inject.sh kill9 cloudd` on my Mac killed Apple's own iCloud process (also named `cloudd`). The agent first claimed wrongly it had been a fake. Corrected; the script now acts only on `dskyd`'s own children | **rejected output** |
| 6 | 12-06, `81d3d10` | First build on the Pi: GCC caught two `format-truncation` errors the Mac's compiler missed | tool-output debugging loop |
| 7 | 12-06, `3bd2da7` | Rehearsal 1 FAILed. The log showed the system worked (UNKNOWN in 31 s); the test script was wrong, counting log lines from before the fault. Fixed the script only after reading the evidence | debugging loop |
| 8 | 12-06, `3555634` | The 4:29 pm fault silently never happened. The log, `ls -l` and the journal showed systemd had made `soak.log` root-owned. Fixed live with `chown` mid-soak, then in the script | **debugging loop with real evidence** |
| 9 | 12-08, `916a6e6` `3ec09b6` | Soak showed 35% zero light readings → automatic range. The plan changed twice before any code: "discard the reading after a change" → not needed (readings 5 s apart); "remember the setting in a variable" → read it back from the chip | **revised plan** + hardware evidence (`i2cget` → `0x20`, gain ratios 17.2x / 23.3x) |
| 10 | 12-08 | I pushed back on the agent's recommended 30-minute rehearsal of the new `skyd`: the soak's job was already done. Accepted and documented | **rejected / pushed back** |
| 11 | 12-08 | Deliberately broken test versions gave stale results, because `make` skipped a rebuild that landed in the same second | debugging loop |
| 12 | 10-28, `2deadc7` (true date of the talk: mine to fill in) | In-person review with Liam of the 11 decisions he proposed in my area of `DESIGN.md`. Needs: what I questioned, his answer, what changed | **review of partner's work** |

All four required kinds are covered: revised plan (#1 or #9), rejected output (#5 or #10), debugging
loop with hardware evidence (#4, #8 or #9), partner review (#12).

---

## Episode 1 — <short title>

**Milestone:** M_
**Date:**
**Commit(s) this corresponds to:**

### What I asked and why

<the prompt, and the situation that prompted it>

### What came back

<summary of the response — the substance, not a transcript paste>

### My judgment

<accepted / rejected / pushed back — and WHY. This is the graded part. What did I verify?
What did I not trust? What did I change before accepting it?>

---

## Episode 2 — <short title>

*(repeat the structure above)*
