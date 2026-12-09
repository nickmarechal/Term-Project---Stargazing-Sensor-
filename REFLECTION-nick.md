# Reflection — Nick Marechal

> **STATUS: NOT YET WRITTEN.** Individual deliverable, ~1 page, due M5.
>
> The "Raw material" notes under each heading are facts from the project record, collected so I can
> write from them. They are not my answers. **Delete every "Raw material" block before submitting.**

## Where the agent was most reliable against real hardware

**TODO.**

> **Raw material (delete):** datasheet work that an instrument then checked. The measured TSL2591 gain
> ratios matched the datasheet within 1% (17.2x vs 17.1x, 23.3x vs 23.1x); the chip read back exactly
> the setting written (`i2cget` → `0x20`); the ephemeris was within 0.009° of NASA/JPL over 70 dates.
> Code written around tests: 0 valgrind errors on the Pi, and in the soak 0 CRC failures, 0 seq gaps,
> flat RSS.

## Where it was least reliable against real hardware

**TODO.** The spec warns specifically that the agent "will confidently reason about a sensor it
has never met, and it will be wrong in ways that only an instrument can catch."

> **Raw material (delete):** confident claims with no instrument behind them.
> - It called the `kill -9 cloudd` on my Mac a fake; it had really killed Apple's iCloud `cloudd` (`fcb58df`).
> - It predicted "UNKNOWN for 15 minutes"; the Pi correctly said DAYLIGHT.
> - Its shell scripts failed silently twice: the fault scheduled with output to `/dev/null`, and the
>   rehearsal waiter whose `pgrep -f` matched itself.
> - At M3 it chose a fixed 25x / 100 ms light setting that was never checked in the dark; the soak
>   showed 35% of light readings were 0.

## One bug it introduced that I caught, and how

**TODO.** Required. Be specific: what the bug was, how I noticed, what evidence confirmed it.

> **Raw material (delete):** best fit: `tools/install-service.sh` let systemd create `soak.log` as
> root (`StandardOutput=append:`), so `inject.sh` couldn't write to it and the 4:29 pm fault on
> 2026-12-06 silently never happened. Caught when I ran the command myself: `Permission denied` in my
> terminal, and `ls -l` showed `root root`. Fixed live with `chown` without restarting the soak, then
> in the script (`3555634`). Second choice: the fixed light setting above, caught by the soak data and
> fixed with automatic range (`916a6e6`, `3ec09b6`).

## The Reach (optional, unscored — spec §14)

If we deployed with the real user for a week: what they did with it, what surprised us, what we'd
change now that a stranger has depended on our code.

**TODO / not attempted.**
