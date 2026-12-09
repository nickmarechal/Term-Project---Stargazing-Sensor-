# Reflection — Nick Marechal

## Where the agent was most reliable against real hardware

The agent was most reliable when something real could check its work: a test, a tool, or an
instrument. The light sensor's gain steps, measured on the Pi, matched the datasheet within 1%
(17.2x vs 17.1x, and 23.3x vs 23.1x). Reading the sensor's setting back with `i2cget` showed the chip
held exactly the value the code wrote (`0x20`). The sun and moon positions it computed were within
0.009° (sun) and 0.211° (moon) of NASA/JPL across 70 dates. The code it wrote around tests also held
up on the Pi: 0 valgrind errors, and in the 48-hour soak, 0 CRC failures, 0 missing records, and flat
memory.

The pattern is simple: when a compiler, valgrind, a register readback or reference data could say
yes or no, the agent did well.

## Where it was least reliable

It was least reliable when it sounded sure but nothing had checked it. Two examples:

- **The iCloud mix-up.** When `inject.sh kill9 cloudd` killed a process on my Mac, the agent said it
  "could only have been a fake" without checking. It had actually killed Apple's own iCloud process,
  which is also named `cloudd`. The agent corrected itself later; I didn't catch it.
- **Scripts that failed silently.** A scheduled fault sent its output to `/dev/null`, so when it
  failed, nothing told us. A waiting command used `pgrep -f`, which matched itself, so it never
  finished.

What I took from this: don't trust a confident explanation unless a log, a tool or an instrument
backs it up. And scripts that kill processes or run tests need to target exactly the right thing and
show their errors, not hide them.

## One bug it introduced that I caught, and how

The agent's `tools/install-service.sh` let systemd create the soak log (`soak.log`) owned by root,
because of `StandardOutput=append:`. `inject.sh` runs as my user, so it couldn't write to that log.
That meant the fault scheduled for 4:29 pm on 2026-12-06 silently never happened.

I caught it that evening. I ran the fault command myself and got `Permission denied` in my terminal.
`ls -l` showed the log owned by `root root`, which explained why the scheduled fault had failed
without any message. I fixed it on the running soak with `sudo chown`, without restarting the soak,
and the script was fixed in commit `3555634` so it creates the log as my user first.
