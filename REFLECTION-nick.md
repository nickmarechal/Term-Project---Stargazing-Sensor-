# Reflection — Nick Marechal

## Where the agent was most reliable against real hardware

The agent was most reliable when its output was backed by concrete test suites or checked directly against an instrument or real data. For example, the measured TSL2591 gain ratios matched the datasheet within 1% (17.2x vs. 17.1x and 23.3x vs. 23.1x), `i2cget` confirmed the chip held the `0x20` register value written to it, and the on-device ephemeris stayed within 0.009° of NASA/JPL for the sun and 0.211° for the moon across 70 dates. Likewise, code built around strict checks and soak telemetry held up cleanly: zero Valgrind errors on the Pi, and across the 48-hour soak, zero CRC failures, zero sequence gaps, and flat RSS memory.

That reliability came from having an objective check outside the model's own wording. When a compiler, Valgrind, a register readback, or a reference ephemeris can say yes or no, the agent is strong at turning specs and test harnesses into working code.

## Where it was least reliable

The agent was least reliable when it spoke with confidence without an instrument or real check behind the claim. Two clear examples stand out:

- **Calling the `kill -9 cloudd` hit on my Mac a fake:** without checking what was running, it claimed it could only have been a fake process, even though `inject.sh` had matched a process by name and likely hit Apple's own `cloudd` daemon (which it later corrected itself on).
- **Silent failures in helper scripts:** a scheduled fault sent output to `/dev/null` instead of surfacing trouble, and a rehearsal waiter had a `pgrep -f` issue that could match itself.

The lesson I took from this is not to trust confident explanations by default when no instrument, log, or check backs them up. Process-killing and test-harness scripts need narrow scoping and visible errors rather than broad matches or swallowed output.

## One bug it introduced that I caught, and how

A bug the agent introduced was in `tools/install-service.sh`, which let `systemd` create `soak.log` owned by `root` (`StandardOutput=append:`). Because `soak.log` was `root:root`, `inject.sh`—running as my user—could not write to the log when the 4:29 pm fault ran on 2026-12-06, so that scheduled fault silently never happened.

I caught it that evening after running the fault command by hand and hitting `Permission denied` in my terminal. Checking `ls -l` showed `soak.log` owned by `root` and `root`, confirming why the automated fault had failed without saying anything. I fixed the running soak live with `sudo chown` without restarting it, and the script fix went in under commit `3555634`.
