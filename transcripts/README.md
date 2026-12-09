# Transcripts

Raw Claude Code `.jsonl` session files, **per partner, per milestone.** These are a graded
deliverable (10 individual points each, spec §13) and committing them here is how they survive
the 30-day local purge.

## The rule

> "the raw `.jsonl` session files from `~/.claude/projects/`, copied in as-is. Not summarized.
> Not exported. Not retyped." — spec §10.4

Copy out at **every** milestone M1 through M5, covering work since the previous milestone.
This costs a minute and is the only way to guarantee the transcripts graded at M5 actually cover
the whole semester.

## Where they come from

Claude Code stores sessions per working directory:

```
~/.claude/projects/<path-with-dashes>/<session-id>.jsonl
```

For work done inside this repo the directory is:

```
~/.claude/projects/-Users-<you>-Desktop-CS-370-Term-Project-term-project/
```

To copy your sessions for a milestone:

```bash
mkdir -p transcripts/<your-name>/<date>-<milestone>
cp ~/.claude/projects/-Users-<you>-Desktop-CS-370-Term-Project-term-project/*.jsonl \
   transcripts/<your-name>/<date>-<milestone>/
```

## The 30-day purge

Local transcripts are deleted after 30 days by default, and this project spans more than 30 days.
Either copy out at every milestone (do this anyway) or raise the retention window:

```bash
# in ~/.claude/settings.json
{ "cleanupPeriodDays": 180 }
```

Losing Week-5 transcripts in Week 15 is a **foreseeable loss, and foreseeable losses are not
excused** (spec §10.4).

## Important: sessions are personal

Each partner works in **their own clone and their own Claude Code sessions**, and commits their
own transcripts. The five-level transcript scale is applied per partner, to that partner's own
sessions. Working in one shared login defeats this and costs **both** partners.

## What's here

- `nick/2026-09-23-m0-m1/` — Nick's sessions through M0/M1. These predate this repo existing, so
  they come from the parent `CS 370` project directory and cover **all** CS 370 work in that
  window (HW1 and term-project ideation together). Copied as-is, unedited, as required. Sessions
  from here on will be scoped to this repo's own project directory.
- `nick/2026-10-28-m2/` — Nick's term-project session through 2026-10-28 (the same session ID
  as in `m0-m1`, so this is a later, longer snapshot of it), plus its two subagent sessions
  (`subagent-*.jsonl`). Still from the parent `CS 370` project directory. **One edit from
  as-is:** a password Nick typed into chat on 2026-10-27 is replaced with `[REDACTED-PASSWORD]`
  (12 occurrences, a `sed` over the copy; every line is still valid JSON). Nothing else changed.
- `nick/2026-10-28-m3/` — the same session as `2026-10-28-m2`, later snapshot (through the M3
  crash demo and valgrind runs), plus all five of its subagent sessions. Same single edit as
  M2: the password Nick typed on 2026-10-27 replaced with `[REDACTED-PASSWORD]` (34
  occurrences, same `sed`; 0 invalid JSON lines after). Nothing else changed.
- `nick/2026-12-08-m4-m5/` — the same session again, final snapshot of 2026-12-09 before the M5 tar
  (8,938 lines; everything since M3: the M4 plan, ephemeris, features, scenes, `dsq analyze`, the D3
  plan, `fusiond`, the classifier, `dskyd`, the soak tooling, the first Linux build, the 48-hour soak,
  automatic range for the TSL2591, the evaluation, and the M5 write-up). Same single edit as M2/M3:
  the password typed on 2026-10-27 replaced with `[REDACTED-PASSWORD]`. The file has 52 markers, more
  than the redactions, because the later conversation itself mentions the marker text. Checked: 0
  copies of the password remain; the first 7,931 lines are byte-identical to the 2026-12-08 snapshot
  (`a7ac401`); 0 invalid JSON lines; no other secrets typed since M3. Its five
  subagent sessions are unchanged since M3 (byte-identical), so they are not copied again: see
  `nick/2026-10-28-m3/`. The other sessions in the same project directory are HW1, HW2 and the course
  notes, not this project, so they are not included.
- `liam/2026-09-23-m0-m1/` — Liam Sagal's sessions from this repo's own project directory
  (`~/.claude/projects/-s-parsons-g-under-C837127061-cs370-Term-Project/`). Copied as-is,
  unedited.
- `liam/2026-10-27-m2/` — Liam's sessions through the M2 design document, copied as-is.

Each partner uses their own named folder (`nick/`, `liam/`). The `partner/` placeholder from the
initial setup has been removed now that both are populated.
