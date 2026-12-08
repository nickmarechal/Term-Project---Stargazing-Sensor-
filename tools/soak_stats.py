#!/usr/bin/env python3
"""Numbers for EVALUATION.md from a raw store file: record integrity, sampling
intervals, seq gaps, and the hourly heartbeats (RSS, CPU) per process.

    tools/soak_stats.py <seg-*.dsm> [<out-dir for plots>]

Reads the binary file directly (src/common/record.h): a 24-byte header, then
48-byte records, little-endian. Never writes to it. Development tooling only:
nothing on the device runs this. Plots need matplotlib; without it, numbers only.
"""
import struct
import sys
import zlib
from collections import defaultdict

REC = struct.Struct("<QQHHHH4iII")   # t_mono_ns t_real_ns schema source kind flags v[4] seq crc
HEADER = 24
KIND = {1: "SAMPLE", 2: "FEATURE", 3: "STATE", 4: "HEARTBEAT", 5: "FAULT", 6: "START"}
SRC = {1: "skyd", 2: "cloudd", 3: "envd", 4: "fusiond", 5: "dskyd", 6: "stored"}
PERIOD_MS = {"skyd": 5000, "cloudd": 1000, "envd": 10000}
FLAG_VALID, FLAG_SYNTHETIC = 0x1, 0x2


def pct(xs, p):
    """Nearest-rank percentile of a sorted list."""
    if not xs:
        return float("nan")
    k = max(0, min(len(xs) - 1, int(round(p / 100.0 * len(xs) + 0.5)) - 1))
    return xs[k]


def load(path):
    data = open(path, "rb").read()
    body = data[HEADER:]
    recs, bad = [], 0
    for off in range(0, len(body) - len(body) % REC.size, REC.size):
        raw = body[off:off + REC.size]
        f = REC.unpack(raw)
        if zlib.crc32(raw[:44]) & 0xFFFFFFFF != f[-1]:
            bad += 1
            continue
        recs.append(dict(t_mono=f[0], t_real=f[1], src=SRC.get(f[3], f"src{f[3]}"),
                         kind=KIND.get(f[4], f"kind{f[4]}"), flags=f[5], v=f[6:10], seq=f[10]))
    return recs, bad, len(body) % REC.size


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    recs, bad, tail = load(sys.argv[1])
    out = sys.argv[2] if len(sys.argv) > 2 else None
    print(f"records: {len(recs)} intact, {bad} failed CRC, torn tail {tail} bytes")
    synth = sum(1 for r in recs if r["flags"] & FLAG_SYNTHETIC)
    print(f"SYNTHETIC records: {synth}")
    t0 = recs[0]["t_mono"]
    span_h = (recs[-1]["t_mono"] - t0) / 3.6e12
    print(f"span: {span_h:.2f} h (t_mono)")

    # --- per source: runs (split at START), seq gaps, sample counts ---
    print("\nper source, per run: records, seq gaps (missing records)")
    runs = defaultdict(list)                  # (src, run#) -> records in order
    run_no = defaultdict(int)
    for r in recs:
        if r["kind"] == "START":
            run_no[r["src"]] = r["v"][0]
        runs[(r["src"], run_no[r["src"]])].append(r)
    for (src, run), rs in sorted(runs.items()):
        gaps = missing = 0
        for a, b in zip(rs, rs[1:]):
            if b["seq"] != a["seq"] + 1:
                gaps += 1
                missing += b["seq"] - a["seq"] - 1
        samples = sum(1 for r in rs if r["kind"] == "SAMPLE")
        valid = sum(1 for r in rs if r["kind"] == "SAMPLE" and r["flags"] & FLAG_VALID)
        print(f"  {src:8s} run {run}: {len(rs):7d} records, {samples:7d} samples "
              f"({valid} VALID), seq gaps {gaps}, missing {missing}")

    # --- sampling intervals: consecutive SAMPLEs of one run, t_mono ---
    print("\nsampling interval minus the nominal period, ms (consecutive samples, same run)")
    print(f"  {'source':8s} {'n':>7s} {'min':>8s} {'p50':>8s} {'p90':>8s} {'p99':>8s} "
          f"{'p99.9':>8s} {'max':>9s}  outliers > 100 ms")
    jitter = {}
    for src, period in PERIOD_MS.items():
        d = []
        for (s, run), rs in runs.items():
            if s != src:
                continue
            smp = [r for r in rs if r["kind"] == "SAMPLE"]
            for a, b in zip(smp, smp[1:]):
                d.append((b["t_mono"] - a["t_mono"]) / 1e6 - period)
        d.sort()
        jitter[src] = d
        big = [x for x in d if abs(x) > 100]
        print(f"  {src:8s} {len(d):7d} {d[0]:8.3f} {pct(d,50):8.3f} {pct(d,90):8.3f} "
              f"{pct(d,99):8.3f} {pct(d,99.9):8.3f} {d[-1]:9.1f}  {len(big)}"
              + (f" (largest: {', '.join(f'{x:.0f}' for x in big[-3:])})" if big else ""))

    # --- heartbeats: RSS and CPU per process over time ---
    hb = defaultdict(list)                    # subject -> [(hours, rss_kib, cpu_ms)]
    for r in recs:
        if r["kind"] == "HEARTBEAT":
            subj = SRC.get(r["v"][0], f"src{r['v'][0]}")
            if r["v"][1] >= 0:
                hb[subj].append(((r["t_mono"] - t0) / 3.6e12, r["v"][1], r["v"][2]))
    print("\nheartbeats: RSS KiB (first, min, max, last) and mean CPU % of one core")
    cpu_pct = {}
    for subj, pts in sorted(hb.items()):
        rss = [p[1] for p in pts]
        # CPU % between consecutive heartbeats of the same process (cpu_ms is
        # cumulative per run, so a drop means a restart: skip that pair).
        series = []
        for a, b in zip(pts, pts[1:]):
            dt_ms = (b[0] - a[0]) * 3.6e6
            if b[2] >= a[2] and dt_ms > 0:
                series.append((b[0], 100.0 * (b[2] - a[2]) / dt_ms))
        cpu_pct[subj] = series
        mean = sum(c for _, c in series) / len(series) if series else float("nan")
        peak = max((c for _, c in series), default=float("nan"))
        print(f"  {subj:8s} n={len(pts):3d}  RSS {rss[0]}, {min(rss)}, {max(rss)}, {rss[-1]}"
              f"   CPU mean {mean:.4f}%  max {peak:.4f}%")
    total = sum(sum(c for _, c in s) / len(s) for s in cpu_pct.values() if s)
    print(f"  all processes together: mean CPU {total:.3f}% of one core")

    if not out:
        return
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("\nno matplotlib: skipping plots")
        return
    fig, ax = plt.subplots(2, 1, figsize=(8, 6), sharex=True)
    for subj, pts in sorted(hb.items()):
        ax[0].plot([p[0] for p in pts], [p[1] for p in pts], marker=".", label=subj)
        s = cpu_pct.get(subj, [])
        ax[1].plot([p[0] for p in s], [p[1] for p in s], marker=".", label=subj)
    ax[0].set_ylabel("RSS (KiB)")
    ax[0].set_title("Hourly heartbeats over the 48-hour soak (darksky.local, live sensors)")
    ax[0].legend(ncol=3, fontsize=8)
    ax[1].set_ylabel("CPU, % of one core")
    ax[1].set_xlabel("hours since start")
    fig.tight_layout()
    fig.savefig(f"{out}/soak-heartbeats.png", dpi=120)

    # Tail plot: the fraction of intervals off by MORE than x, log-log. The
    # bulk sits near 0 ms, so a plain CDF hides the tail, which is the point.
    fig, ax = plt.subplots(figsize=(8, 3.5))
    for src, d in jitter.items():
        a = sorted(max(abs(x), 1e-3) for x in d)
        n = len(a)
        ax.step(a, [(n - i - 1) / n if i < n - 1 else 1 / n for i in range(n)],
                where="post", label=f"{src} (n={n})")
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.set_xlabel("|interval - nominal period| (ms)")
    ax.set_ylabel("fraction of intervals off by more")
    ax.set_title("Sampling interval tails, 48-hour soak (idle CPU; injected faults included)")
    ax.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(f"{out}/soak-intervals.png", dpi=120)
    print(f"\nplots: {out}/soak-heartbeats.png, {out}/soak-intervals.png")


if __name__ == "__main__":
    main()
