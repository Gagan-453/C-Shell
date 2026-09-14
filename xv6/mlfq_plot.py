#!/usr/bin/env python3
"""Plot the queue history of an MLFQ run in xv6.

Feed it the console output of a kernel built with `make SCHEDULER=MLFQ
TRACE=1`, which emits one line per scheduling event:

    [T] r <tick> <pid> <queue>     process dispatched
    [T] b <tick> <pid> <queue>     process moved by a priority boost

    ./mlfq_plot.py trace.txt --user yerradoddi.reddy

Writes mlfq_timeline.png (all processes on one pair of axes, the figure
the report asks for) and mlfq_facets.png (one lane per process, easier to
read when several processes sit in the same queue at the same time).
"""

import argparse
import re
from collections import OrderedDict

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

# Four hues that stay distinguishable for every pair, including for
# red-green and blue-yellow colour blindness. A fifth hue cannot be added
# without some pair becoming hard to separate, so extra processes reuse
# these colours and are told apart by marker shape and by their label.
COLORS = ["#2a78d6", "#eb6834", "#1baf7a", "#4a3aa7"]
MARKERS = ["o", "s", "^", "D", "v", "P", "X", "*"]

INK = "#0b0b0b"
MUTED = "#52514e"
GRID = "#d9d8d4"
SURFACE = "#fcfcfb"

LINE = re.compile(r"^\[T\]\s+([rb])\s+(\d+)\s+(\d+)\s+(\d+)")


def parse(path, keep_kernel):
    """Return {pid: [(tick, queue), ...]} plus the ticks boosts happened on."""
    runs, boosts = OrderedDict(), set()

    with open(path, errors="replace") as fh:
        for line in fh:
            m = LINE.match(line.strip())
            if not m:
                continue
            kind, tick, pid, queue = (
                m.group(1),
                int(m.group(2)),
                int(m.group(3)),
                int(m.group(4)),
            )
            if kind == "b":
                boosts.add(tick)
            # init and the shell are always around and just add noise
            if not keep_kernel and pid <= 2:
                continue
            runs.setdefault(pid, []).append((tick, queue))

    return runs, sorted(boosts)


def style(ax, xlabel, ylabel):
    ax.set_facecolor(SURFACE)
    ax.set_xlabel(xlabel, color=MUTED, fontsize=9)
    ax.set_ylabel(ylabel, color=MUTED, fontsize=9)
    ax.tick_params(colors=MUTED, labelsize=8)
    ax.grid(True, color=GRID, linewidth=0.6, alpha=0.7)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(GRID)


def watermark(fig, user):
    fig.text(
        0.5, 0.5, user, fontsize=44, color="#000000", alpha=0.07,
        ha="center", va="center", rotation=25, zorder=10,
    )


def timeline(runs, boosts, t0, tmax, user, out):
    fig, ax = plt.subplots(figsize=(11, 4.2), facecolor=SURFACE)

    for i, (pid, points) in enumerate(runs.items()):
        # Nudge each process off the queue line by a hair, so two
        # processes sharing a queue do not draw on top of each other.
        offset = (i - (len(runs) - 1) / 2) * 0.12
        xs = [t - t0 for t, _ in points]
        ys = [q + offset for _, q in points]
        color = COLORS[i % len(COLORS)]

        ax.step(xs, ys, where="post", color=color, linewidth=1.2, alpha=0.55)
        ax.scatter(
            xs, ys, s=26, color=color, marker=MARKERS[i % len(MARKERS)],
            label=f"pid {pid}", zorder=3, edgecolors=SURFACE, linewidths=0.5,
        )
        # Direct label, so identity never rests on colour alone.
        ax.annotate(
            f"pid {pid}", (xs[-1], ys[-1]), textcoords="offset points",
            xytext=(6, 0), fontsize=8, color=color, va="center",
        )

    for b in boosts:
        ax.axvline(b - t0, color=MUTED, linestyle="--", linewidth=0.8, alpha=0.45)
    if boosts:
        ax.axvline(
            boosts[0] - t0, color=MUTED, linestyle="--", linewidth=0.8,
            alpha=0.45, label="priority boost",
        )

    style(ax, "elapsed ticks", "queue")
    ax.set_yticks(range(4))
    ax.set_yticklabels(["0 (highest)", "1", "2", "3 (lowest)"])
    ax.invert_yaxis()  # best queue on top, the way the queues are drawn
    ax.set_xlim(-1, tmax - t0 + max(2, (tmax - t0) * 0.06))
    ax.set_title(
        "MLFQ queue occupancy over time", color=INK, fontsize=12,
        loc="left", pad=12,
    )
    ax.legend(
        frameon=False, fontsize=8, labelcolor=MUTED,
        ncol=len(runs) + 1, loc="upper center",
        bbox_to_anchor=(0.5, -0.16),
    )

    watermark(fig, user)
    fig.tight_layout()
    fig.savefig(out, dpi=160, facecolor=SURFACE)
    print(f"wrote {out}")


def facets(runs, boosts, t0, tmax, user, out):
    n = len(runs)
    fig, axes = plt.subplots(
        n, 1, figsize=(11, 1.5 * n + 0.8), sharex=True, facecolor=SURFACE
    )
    if n == 1:
        axes = [axes]

    for ax, (i, (pid, points)) in zip(axes, enumerate(runs.items())):
        xs = [t - t0 for t, _ in points]
        ys = [q for _, q in points]
        color = COLORS[i % len(COLORS)]

        ax.step(xs, ys, where="post", color=color, linewidth=1.4)
        ax.scatter(xs, ys, s=18, color=color, zorder=3)
        for b in boosts:
            ax.axvline(b - t0, color=MUTED, linestyle="--", linewidth=0.8, alpha=0.4)

        style(ax, "", f"pid {pid}")
        ax.set_yticks(range(4))
        ax.set_ylim(3.5, -0.5)

    axes[-1].set_xlabel("elapsed ticks", color=MUTED, fontsize=9)
    axes[-1].set_xlim(-1, tmax - t0 + max(2, (tmax - t0) * 0.03))
    axes[0].set_title(
        "Queue per process (0 = highest)", color=INK, fontsize=12,
        loc="left", pad=12,
    )

    watermark(fig, user)
    fig.tight_layout()
    fig.savefig(out, dpi=160, facecolor=SURFACE)
    print(f"wrote {out}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("trace", help="console output of a TRACE=1 MLFQ kernel")
    ap.add_argument("--user", default="yerradoddi.reddy", help="watermark text")
    ap.add_argument("--all", action="store_true", help="include init and sh")
    ap.add_argument("--out", default="mlfq", help="output filename prefix")
    args = ap.parse_args()

    runs, boosts = parse(args.trace, args.all)
    if not runs:
        raise SystemExit("no [T] lines found: was the kernel built with TRACE=1?")

    t0 = min(t for points in runs.values() for t, _ in points)
    # The trace keeps running until qemu is killed, so cut the axis at the
    # last dispatch: everything after it is the idle shell being boosted.
    tmax = max(t for points in runs.values() for t, _ in points)
    boosts = [b for b in boosts if t0 <= b <= tmax]

    timeline(runs, boosts, t0, tmax, args.user, f"{args.out}_timeline.png")
    facets(runs, boosts, t0, tmax, args.user, f"{args.out}_facets.png")


if __name__ == "__main__":
    main()