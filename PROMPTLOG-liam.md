# Prompt Log — Liam Sagal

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

- [x] One **revised plan** — a plan I changed before any code was written, and why.
- [x] One **rejected diff** — output I turned down, with the reason.
- [ ] One **tool-output debugging loop** with **real hardware evidence** (`dmesg`, a timing
      capture, `/proc/interrupts` — not a verbal description of a sensor problem).
- [x] One **review of my partner's work** — what I questioned, what the answer was, what changed.

---

## Episode 1: Partner Review — Auditing Nick's Store Code Before M2 (2026-10-27, `584ac8b`)
- **What I asked:** "Do not edit or create any files yet; read, verify, and report back with a plan… Run make, make test, and make asan, and paste the actual output. Don't summarize it as "passed" without showing it… List questions I should ask Nick before tomorrow, and any contradictions between the docs and the code." (10-27, 5:59 pm)
- **Context:** M2 was due the next day. I had just pulled 14 of Nick's commits, including the first real code (CRC-32, the 48-byte record format and the store writer, `0418d14`).
- **What came back:** All 116 checks passed on topeka. It found three problems in the store code: `seq` resets to 0 on restart, so a gap stops proving lost data; a crash while writing a new file's header leaves a 1–23-byte file that `stored` would refuse forever; and a new file's directory entry is never `fsync`ed, so the file can vanish after a power cut. It also found that `make memcheck` right after `make asan` crashes valgrind.
- **Outcome:** These became decisions 18 and 19 in DESIGN.md, marked "proposed (Liam), Nick to confirm." Nick confirmed them (`2deadc7`) and added the `START` record (`1f74c77`). I later added the directory `fsync` (`8f93e45`). The torn-header fix (decision 18) was never implemented and is a known limitation.
- **My judgment:** I had it paste the real build output because I hadn't touched the repo since M1 and didn't want to design on top of code I hadn't seen work. The 1–23-byte file worried me most, since one badly timed crash would stop stored from ever starting again. Decision 18 never got implemented, so it's now a known limitation, which taught me a decision in DESIGN.md isn't the same as working code.

## Episode 2: Rejected Output — Checking Nick's "M3 Is Working" and Declining the Redaction Rule (2026-10-28, `b8a0fae`)
- **What I asked:** "I just pulled Nick's latest commits; he says M3 is working… Show me what Nick's commits added and the actual evidence in the repo… Use only evidence that's actually in the repo; don't mark anything met that isn't shown there." (10-28, 1:38 pm)
- **Context:** Nick had told me M3 was working, and I needed to update my M2 docs before submitting.
- **What came back:** Nick's three commits were real M2 work (sensor bring-up on `darksky.local`, his confirmations, his transcripts), but there was no M3 code in the repo yet. It proposed four things: a new progress-log entry, a "superseded" note on my old entry, no other edits, and a CLAUDE.md rule allowing passwords to be redacted from transcripts.
- **Outcome:** "Make edit 1… and the one-line "superseded 2026-10-28, see above" note… Don't add the redaction rule to CLAUDE.md yet; I'll check with Nick and the TA first." (1:47 pm). Committed as `b8a0fae`.
- **My judgment:** I held back the redaction rule because CLAUDE.md and the directions say transcripts are copied as-is, so changing that wasn't my call alone. I only accepted the progress-log entry because it recorded what was actually in the repo: M2 done, M3 not pushed yet.

## Episode 3: Revised Plan — Dropping the M3 Plan Before Any Code (2026-10-28)
- **What I asked:** First, the whole M3 pipeline from my side: "Goal: M3 code complete and pushed so Nick can pull it on darksky.local… Plan first… Wait for my approval before any code." (2:13 pm). Then: "Change of plan: Nick is taking on most of the M3 coding… Don't write or commit any code. Instead, save the useful findings… OUTSIDE the repo… so I can send it to him." (2:29 pm)
- **Context:** Nick decided to lead most of the M3 coding while I was waiting to approve a 17-commit plan.
- **What came back:** The first plan covered sensors, rings, `fusiond`, the supervisor and a thin `stored`. After Nick's split (`623b15c`), the second plan gave me the whole storage side (S1–S6) and confirmed it was a full subsystem I could own and defend.
- **Outcome:** No code from the first plan. The storage side shipped as `d6ddff7`, `8f93e45`, `a4ac200`, `1e601a2`.
- **My judgment:** Writing 17 commits would have overlapped with nicks work, which would have caused conflicts, so I stopped before any code and saved the findings for him. Owning a whole subsystem mattered because I am asked about my own code, and the storage side is something I can explain if I did the whole thing.

## Episode 4: Agent Error Caught After Push — "DS3231 Ordered" (2026-10-27, `6a604be`)
- **What I asked:** In my answer to the decision list: "All recommendations accepted, except: … I'm ordering the DS3231 tonight." (6:42 pm). About an hour later: "Also, I havent ordered the new sensor yet. Change to "to be ordered"" (7:45 pm)
- **Context:** The design needed a real-time clock because the Pi has none and the device must work offline.
- **What came back:** It had written "ordered 2026-10-27" into four docs (DESIGN.md, CLAUDE.md, the hardware log, the progress log) and pushed them. When I corrected it, it found all four, changed them to "to be ordered," and made the fix its own commit.
- **Outcome:** Corrected in `6a604be`, separate from the README change so the correction is visible on its own.
- **Honest note:** The false claim started with my own wording; I said I was going to order it, and the agent recorded it as done.
- **My judgment:** This started with me saying "I'm ordering the DS3231 tonight," which the agent wrote into four docs as already done. I had the fix go in its own commit so the correction was visible. Now I say "planned" or "not done yet" clearly when something hasn't happened.

## Episode 5: Pushed Back — Shared-Memory Ring vs Unix Socket (2026-10-27, `4deb2f6`)
- **What I asked:** "3: before I decide, explain how a reader avoids a half-written slot if the producer is kill -9'd mid-write. Keep it short; I'll pick A or B after." (6:44 pm)
- **Context:** The agent recommended a shared-memory ring per sensor (A) over Unix-socket packets (B). I accepted its other recommendations but held this one back.
- **What came back:** The producer writes the whole 48-byte record first and only then advances `head`, so a killed writer never exposes a half-written slot; the CRC is a backup check. Sockets can't tear, but unread messages are lost if the reader dies and every sensor needs its own reconnect logic.
- **Outcome:** I chose A and asked for a "ring invariants" note in DESIGN.md (`4deb2f6`). Later, Nick's D3 plan (`20f49d6`) proposed cutting the rings because 1.3 records/s doesn't need them.
- **My judgment:** I didn't pick until I understood how a reader avoids a half-written slot. The writer finishing the record before moving head made the ring make sense. Nick later proposed cutting the rings because 1.3 records per second doesn't need them, and I think that's reasonable, even though we lose the "samples wait while the hub restarts" benefit.

## Episode 6: Why `stored` Exits Instead of Retrying a Failed `fsync` (2026-10-28, `d6ddff7`)
- **What I asked:** "Plan approved… Keep pausing after each commit with the explanation and the likely defense question. Start commit 1." (3:22 pm)
- **Context:** The no-retry rule came from Nick's `docs/m3-plan.md` (S1). I implemented it as part of my storage side.
- **What came back:** `store_sync()` marks the handle broken on a failed `fsync` and never retries; `stored` exits 2 and recovery runs on restart. The reason: on Linux a failed `fsync` can mark unwritten data as clean, so a retry can falsely report success ("fsyncgate"). Tests: 425 checks, 0 failed, under `make test`, `make asan` and valgrind. It said it couldn't test a real `fsync` failure.
- **Outcome:** Committed as `d6ddff7`; `stored`'s exit 2 is in `8f93e45`.
- **My judgment:** The no-retry rule was Nick's; my part was implementing it and understanding why. A failed fsync can leave Linux thinking unwritten data is saved, so a retry might falsely succeed. Exiting and letting recovery check the file is the honest option, and the agent was upfront that this path couldn't be tested directly.


## Episode 7: The `kill -9` Sequence Gap — No Acks, So Sensors Never Stall (2026-10-28, `1e601a2`)
- **What I asked:** "(b) Nick approved the directory fsync… Nick will add the kill -9 seq-gap note to his m3-checkpoint.md write-up himself." (3:22 pm), then asked for the note in the progress log (3:32 pm).
- **Context:** The agent raised this itself while planning my storage side.
- **What came back:** If `stored` is `kill -9`'d, records already in the socket buffer are lost and nothing counts them; a clean SIGTERM loses nothing. Preventing it would need acks and resending, which would let a slow `stored` stall the sensors.
- **Outcome:** Documented in `1e601a2`. Nick's real run on the Pi (`e99152b`) showed `cloudd seq gap: 20 -> 29`, matching the 8 records `cloudd` counted as dropped.
- **My judgment:** I accepted losing a few records on kill -9 because acks would make sensors wait on storage, which breaks our main design rule. A clean shutdown loses nothing, and the sequence gap makes a hard kill visible. Nick's Pi run showed a gap of 20 to 29 with 8 records counted as dropped, just like the design said.

## Episode 8: Debugging Loop with Real Hardware Evidence (TODO: starlight.local)
- **What I asked:**
- **Tool output:**
- **Diagnosis:**
- **Outcome:**
- **My judgment:** TODO (Liam)