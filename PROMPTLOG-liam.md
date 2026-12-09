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

## Episode 1 — Partner review: auditing Nick's store code before M2

**Milestone:** M2
**Date:** 2026-10-27, 17:59–18:06 MT (session `471fb252`, `transcripts/liam/2026-10-27-m2/`;
transcript timestamps are UTC)
**Commit(s)** this corresponds to: Nick's store code (0418d14); my DESIGN storage section (584ac8b); the directory fsync fix that came out of it (8f93e45).

### What I asked and why

M2 (the design document) was due the next day. I had just pulled 14 commits from Nick, including
the first real code (CRC-32, the 48-byte record format and the append-only store writer), and I
hadn't worked in the repo since M1. My prompt, shortened:

> "Do not edit or create any files yet; read, verify, and report back with a plan.
> 1. Read, in this order: CLAUDE.md, docs/progress-log.md … and the code and tests under src/
>    and tests/.
> 2. Run make, make test, and make asan, and paste the actual output. Don't summarize it as
>    "passed" without showing it.
> …
> 6. List questions I should ask Nick before tomorrow, and any contradictions between the docs
>    and the code."

### What came back

- Builds passed on topeka: 116 checks, 0 failed.
- Found a Makefile bug: make memcheck after make asan crashes valgrind and leaves a core dump.
- Found three problems in the store code: seq resets on restart, a 1–23-byte partial file makes stored crash-loop, and a new file's directory is never fsynced.
- These became decisions 18 and 19 in DESIGN.md, marked for Nick to confirm.

### My judgment

TODO (Liam)

---

## Episode 2 — Rejected diff: declining the transcript-redaction rule

**Milestone:** M2 → M3 (the commit is labeled M2)
**Date:** 2026-10-28, 13:38–13:47 MT (session `78cd6580`, `transcripts/liam/2026-10-28-m3/`)
**Commit(s) this corresponds to:** Nick's commits under review: `2deadc7`, `022d55d`, `b527bf2`.
Result: `b8a0fae` (M2: progress log update after Nick's bring-up).

### What I asked and why

Nick had told me M3 was working. My prompt:

> "I just pulled Nick's latest commits; he says M3 is working (both sensors flowing through the
> real pipeline into real storage, with at least one menu mechanism). Without editing anything
> yet:
> 1. Show me what Nick's commits added and the actual evidence in the repo (hardware-log output,
>    test results, logs). Run make, make test, make asan.
> 2. List every place where my M2 docs … now contradict his work …
> Then propose the edits and wait for my approval. Use only evidence that's actually in the repo;
> don't mark anything met that isn't shown there."

My reply to the proposed edits:

> "Make edit 1 (new progress-log entry for 2026-10-28) and the one-line "superseded 2026-10-28,
> see above" note at line 102. No other edits. Don't add the redaction rule to CLAUDE.md yet;
> I'll check with Nick and the TA first."

### What came back

- Nick's three commits were real M2 work (sensor bring-up, his confirmations, transcripts), but there was no M3 code in the repo yet.
- It proposed four things: a new progress-log entry, a "superseded" note on my old entry, no other edits, and a CLAUDE.md rule allowing passwords to be redacted from transcripts.
- I accepted the first two and declined the redaction rule.

### My judgment

TODO (Liam)

---

## Episode 3 — Revised plan: the M3 plan dropped before any code

**Milestone:** M3
**Date:** 2026-10-28, 14:13–14:43 MT (session `58a1c11a`, `transcripts/liam/2026-10-28-m3/`)
**Commit(s) this corresponds to:** none from the first plan; no code was written for it. The work
split that replaced it is Nick's `623b15c`. The storage-side commits that followed the second
plan: `d6ddff7`, `8f93e45`, `a4ac200`, `1e601a2`.

### What I asked and why

My first prompt asked for the whole M3 pipeline from my side, plan first:

> "Goal: M3 code complete and pushed so Nick can pull it on darksky.local … Our mechanism for M3
> is E (my supervisor). … Architecture to build (my area unless noted): 1. Sensor backend
> interface … 3. Ring library … 6. dskyd supervisor … 7. stored (NICK's area) … Plan first:
> files, interfaces, the order of commits. Wait for my approval before any code."

After the plan came back:

> "Change of plan: Nick is taking on most of the M3 coding and revising the design doc. Don't
> write or commit any code. Instead, save the useful findings from your plan into a short file
> OUTSIDE the repo at ~/cs370/m3-notes-for-nick.md, so I can send it to him … Then stop and
> wait; I'll come back with my assigned part."

After Nick pushed the work split:

> After Nick pushed his work split, I asked it to find exactly what was assigned to me and whether it was a whole subsystem I could own and defend.

### What came back

- The first plan was 17 commits covering sensors, rings, fusiond, the supervisor, and a thin stored.
- I stopped it before any code when Nick took over most of the coding, and had it save its findings for Nick instead.
- After Nick's split, the second plan gave me the whole storage side (S1–S6), and it confirmed that was a full subsystem I could own.

### My judgment

TODO (Liam)

---

## Episode 4 — Agent error caught after push: "DS3231 ordered 2026-10-27"

**Milestone:** M2
**Date:** 2026-10-27, 18:42 and 19:45 MT (session `471fb252`, `transcripts/liam/2026-10-27-m2/`)
**Commit(s) this corresponds to:** the claim went in with `4a75922` (DESIGN.md) and `0126d3f`
(CLAUDE.md, hardware log, progress log), both pushed. Corrected in `6a604be`.

### What I asked and why

The false claim came from my own prompt. The agent's decision 23 (no-RTC mitigation) said
"(a) order a DS3231 today". In my answer to the decision list I wrote:

> "All recommendations accepted, except: … I'm ordering the DS3231 tonight."

I hadn't ordered it. About an hour later, in the same message where I approved the README fix, I
wrote:

> "Also, I havent ordered the new sensor yet. Change to "to be ordered""

### What came back

- It wrote "DS3231 ordered 2026-10-27" into four docs and pushed them.
- When I told it I hadn't ordered it, it found all four, changed them to "to be ordered," and made the fix its own commit (6a604be).
### My judgment

TODO (Liam)

---

## Episode 5 — Shared-memory ring vs Unix socket: how a reader avoids a torn slot

**Milestone:** M2
**Date:** 2026-10-27, 18:33–18:45 MT (session `471fb252`, `transcripts/liam/2026-10-27-m2/`)
**Commit(s) this corresponds to:** `4a75922` (architecture with the rings), `4deb2f6`
(mechanism E with the ring invariants), `32a55e8` (full invariants moved to
`docs/record-and-ipc.md`). Later: Nick's D3 plan `20f49d6` (2026-12-03) proposes cutting the
rings (`docs/d3-plan.md`, "Decide 1: cut the rings, read the verdict from storage").

### What I asked and why

The agent's decision 3 recommended (A) a shared-memory ring per sensor over (B) Unix-socket
packets. I accepted the other recommendations but held this one back:

> "3: before I decide, explain how a reader avoids a half-written slot if the producer is
> kill -9'd mid-write. Keep it short; I'll pick A or B after."

After the answer:

> "Option A, the shared-memory ring. … include a short "ring invariants" note:
> publish-after-write with release/acquire on head, CRC check on read, never overwrite unread
> (head - tail < N), duplicate-on-reader-restart handled by (source, run, seq), and the
> lock-free _Static_assert. Mark the lock-free property as "assumed, confirmed at build on the
> Pi"."

### What came back

- The producer writes the whole record first and only then advances head, so a killed writer never exposes a half-written slot. The CRC is a backup check.
- Option B (sockets) can't tear, but unread messages are lost if the reader dies, and every sensor needs its own reconnect logic.
- Later, Nick's D3 plan (20f49d6) proposes cutting the rings, since 1.3 records/s doesn't need them.

### My judgment

TODO (Liam)

---

## Episode 6 — Why `stored` exits instead of retrying a failed `fsync`

**Milestone:** M3
**Date:** 2026-10-28, 15:22–15:29 MT (session `8ce4217b`, `transcripts/liam/2026-10-28-m3/`)
**Commit(s) this corresponds to:** `d6ddff7` (`store_sync` and the counters). `stored`'s exit 2
is in `8f93e45`.

### What I asked and why

The rule itself was in Nick's `docs/m3-plan.md`, S1: "If `fsync` fails, mark the handle broken
and return IO (after a failed `fsync` we don't know what reached the card; `stored` exits and
recovery runs on restart)." When I approved my storage plan, I asked for a likely defense
question after each commit:

> "Plan approved. … Keep pausing after each commit with the explanation and the likely defense
> question. Start commit 1."

### What came back

- store_sync() marks the handle broken on a failed fsync and never retries; stored exits 2 and recovery runs on restart.
- Reason: on Linux a failed fsync can mark unwritten data clean, so a retry can falsely report success ("fsyncgate").
- It couldn't test a real fsync failure and said so.

### My judgment

TODO (Liam)

---

## Episode 7 — The kill -9 `seq` gap: no acks, so sensors never stall

**Milestone:** M3
**Date:** 2026-10-28, 14:43, 15:22 and 15:59 MT (sessions `58a1c11a` and `8ce4217b`,
`transcripts/liam/2026-10-28-m3/`)
**Commit(s) this corresponds to:** `8f93e45` (`store_client` never blocks; drops are counted),
`1e601a2` (the note in the progress log). Nick's `e99152b` (`docs/m3-checkpoint.md` §4) shows
`cloudd seq gap: 20 -> 29` after a `kill -9` of `stored` on `darksky.local`, with `cloudd`
reporting 8 dropped.

### What I asked and why

The agent raised this itself, in its plan for my storage side (Episode 3). I answered:

> "(b) Nick approved the directory fsync … Nick will add the kill -9 seq-gap note to his
> m3-checkpoint.md write-up himself."

Later, when I cut the remaining work to three commits:

> "3. "M3: progress log and build targets for the storage side" - progress-log entry: what's
> done, build/stored, build/dsq, STORE_CLIENT_SRC, how Nick runs it, and the kill -9 seq-gap note"

### What came back

- Records in the socket buffer are lost if stored is kill -9'd, and nothing counts them. A clean SIGTERM loses nothing.
- Preventing it would need acks and resending, which would let a slow stored stall the sensors.
- Nick's real run on the Pi showed a gap of 20 → 29 with cloudd counting 8 dropped.

### My judgment

TODO (Liam)

---

## Episode 8 — Hardware debugging loop (TODO: from a starlight.local or darksky.local session)

**Milestone:**
**Date:**
**Commit(s) this corresponds to:**

### What I asked and why

### What came back

### My judgment

TODO (Liam)
