# Reflection — Liam Sagal

## Where the agent was most reliable against real hardware

My part of the project was the storage side (`store_sync`, `stored`, `store_client`,
`store_scan` and `dsq dump`). I wrote and tested it on topeka, and it ran on real hardware
through Nick's runs on `darksky.local`. The agent was most reliable when something could check
its work. It wrote the tests first and showed them failing before the code existed (8 failing
checks for `store_sync`, 63 of 81 for `stored`), then passing after: 496 unit checks and 137
integration checks, clean under ASan and valgrind. When a behavior couldn't be seen in a test,
it checked another way: `strace` showed the suite's `fsync` calls going from 5 to 33 after
`store_close` started syncing.

The best evidence came from the Pi. In Nick's `kill -9` test of `stored`, `cloudd`'s sequence
jumped from 20 to 29, and `cloudd` had counted exactly 8 records as dropped. The loss the design
predicted showed up on real hardware, and it was counted the way the code said it would be.

## Where it was least reliable

It was least reliable when it wrote something down that nothing had checked. Two examples:

- **Design that never became code.** Decision 18 said a torn 1–23-byte segment header would be
  recreated on open. It went into DESIGN.md and Nick confirmed it, but it was never implemented;
  `store_open` still refuses that file. Nobody noticed until December, when the agent checked
  the code while I was writing my prompt log. A decision in a document is not working code.
- **Claims it couldn't test.** Some things in my area were never proven: `stored`'s exit after a
  failed `fsync` has no integration test, because you can't make `fsync` fail without faking it.
  To its credit, the agent said so instead of calling it covered.

What I took from this: check that a design decision actually exists in the code, and treat
anything that hasn't run on the Pi as unproven, no matter how confident the explanation sounds.

## One bug it introduced that I caught, and how

On 2026-10-27 the agent wrote "DS3231 ordered 2026-10-27" into four documents (DESIGN.md,
CLAUDE.md, the hardware log and the progress log) and pushed them. I hadn't ordered it. The
claim started with my own message, "I'm ordering the DS3231 tonight," which it recorded as
already done.

I caught it about an hour later, while reviewing what had gone into the docs. I told it to
change the claim to "to be ordered." It searched the repo, found all four places, fixed them, and
I had the correction committed on its own (`6a604be`) so it was visible instead of hidden in
another change. It was a documentation bug, not a code bug, but it was the kind that matters in
this course: the docs claimed something about the hardware that wasn't true.

## The Reach (optional, unscored — spec §14)

Not attempted.