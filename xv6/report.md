# MLFQ Scheduler for xv6 — Report

Measurements taken on a single core (`CPUS=1`) under qemu, with four
priority queues using time slices of 1, 4, 8 and 16 ticks and a priority
boost every 48 ticks.

---

## 1. Implementation summary

**Build switch.** The Makefile turns `SCHEDULER=MLFQ` into `-DMLFQ` and
`SCHEDULER=FIFO` into `-DFIFO`; with the variable unset nothing is
defined and the kernel keeps xv6's original round-robin scheduler
untouched. `TRACE=1` additionally defines `MLFQ_TRACE`, which enables the
per-dispatch trace lines the plotting script consumes.

**`struct proc`.** Ten fields were added: `priority` (queue number),
`slice_ticks` (ticks charged to the current slice), `last_boost`,
`enqueue_seq` (position within a queue), and the accounting fields
`ctime`, `rtime`, `wtime`, `stime`, `etime`, `first_run`.

**Queues.** The four queues are not linked lists. A process's place in
its queue is a monotonically increasing ticket (`enqueue_seq`) taken with
an atomic fetch-and-add, so "append to the tail of queue *n*" is
`priority = n` plus a fresh ticket, and "run the head of the best
non-empty queue" is a scan for the smallest `(priority, enqueue_seq)`.
This representation cannot desynchronise from `p->state` the way an
explicit list can — there is no separate structure to keep in step with
`fork`, `wakeup`, `kill`, `exit` and the scheduler.

**`allocproc()`.** Every new process is stamped with `priority = 0` and a
fresh ticket, so it enters at the tail of the highest queue, along with
`ctime` and `first_run = -1`.

**Selection (`pick_proc`).** Replaces xv6's "first RUNNABLE in table
order" scan. Under MLFQ the key is `(priority, enqueue_seq)`; under FIFO
it is `(ctime, pid)`. The scan holds one `p->lock` at a time — holding
two would let two cores deadlock on each other — and the winner is
re-checked under its own lock before being returned, in case another core
claimed it mid-scan.

**Time slices (`mlfq_tick`).** xv6 calls `yield()` on every timer tick,
which *is* round robin; under MLFQ that call is replaced by
`mlfq_tick()`, which charges the tick to `slice_ticks` and yields only
when the slice is exhausted or a strictly better queue has become
runnable. On exhaustion the process drops one queue (queue 3 stays put
and cycles) and takes a new ticket. Preemption by a better queue keeps
both the priority and the unused part of the slice, since the process was
interrupted rather than charged.

**Voluntary yield.** A process gives up the CPU voluntarily only by
blocking, so the requeue is done where it wakes: in `wakeup()` (and in
`kill()`, which can also make a sleeper runnable) it keeps its priority,
takes a new ticket, and has `slice_ticks` reset to zero — a full slice
again.

**Priority boost.** `boost()` runs from the scheduler loop and from
`mlfq_tick`, so it fires on time even when a process is in the middle of
a 16-tick slice. It is guarded by a compare-and-swap on the last boost
tick, so with several cores exactly one performs each boost. Every
RUNNABLE, RUNNING or SLEEPING process is moved to queue 0 with a reset
slice; processes already in queue 0 keep their position and the rest line
up behind them.

**Accounting (`update_time`).** One sweep per global tick, called from
`clockintr` on CPU 0, charges each process for the tick according to its
state: `rtime` if running, `wtime` if runnable but not running, `stime`
if blocked. It runs *before* `wakeup(&ticks)`, otherwise every process
sleeping on `ticks` would be RUNNABLE at sampling time and its blocked
time would be miscounted as time spent waiting to run.

**`procdump()`.** Extended with queue, ticks used out of the current
queue's slice, ticks since the last boost, and cumulative run/wait:

```
6 run    schedulertest q=2 slice=1/8 boost=16 run=23 wait=57
```

**`waitx` syscall.** `wait()` plus the child's timing (`rtime`, `wtime`,
turnaround, response), read out of the zombie before `freeproc()` erases
it. `schedulertest` uses it to report per-child and average figures.

---

## 2. MLFQ analysis

Workload: `schedulertest 3 1 1` — three CPU-bound children that never
block, one I/O-bound child that works in short bursts and then sleeps,
and one "gaming" child that runs for three ticks (one short of queue 1's
four-tick slice) and then blocks briefly.

![MLFQ timeline](mlfq_timeline.png)

![Per-process queues](mlfq_facets.png)

Measured run, dispatches per queue alongside each child's timing:

| pid | role | q0 | q1 | q2 | q3 | CPU ticks | waited | turnaround |
|-----|------|---:|---:|---:|---:|----------:|-------:|-----------:|
| 4 | CPU-bound | 2 | 5 | 11 | 0 | 20 | 52 | 72 |
| 5 | CPU-bound | 2 | 5 | 2 | 1 | 19 | 70 | 89 |
| 6 | CPU-bound | 2 | 5 | 1 | 1 | 19 | 71 | 90 |
| 7 | I/O-bound | 21 | 0 | 0 | 0 | 0 | 3 | 23 |
| 8 | gaming | 2 | 18 | 0 | 0 | 32 | 29 | 73 |

Boosts fired at ticks 48, 96, 144, 192 and 241.

> **Write 3–5 sentences here in your own words.** Things the numbers above
> actually show, to draw on:
> - the three CPU-bound children never block, so they are charged a full
>   slice at every level and walk down to queues 2 and 3
> - the I/O-bound child blocks before using a slice, so all 21 of its
>   dispatches are from queue 0, and it finishes in 23 ticks despite
>   being created after two of the others
> - every boost puts all five back in queue 0 and the descent restarts,
>   which is what keeps the processes at the bottom from starving
> - the gaming child is discussed in section 4

---

## 3. Comparison: FIFO vs round robin vs MLFQ

Identical workload (`schedulertest`: three CPU-bound and two I/O-bound
children), single core, no tracing, averaged over the five children, in
ticks:

| Scheduler | Turnaround | Waiting | Response |
|-----------|-----------:|--------:|---------:|
| FIFO      | *(run it)* | *(run it)* | *(run it)* |
| Round robin | *(run it)* | *(run it)* | *(run it)* |
| MLFQ      | 41.0 | 21.0 | 1.8 |

To fill the first two rows:

```
make clean && make qemu CPUS=1                  # then: schedulertest
make clean && make qemu SCHEDULER=FIFO CPUS=1   # then: schedulertest
```

> **Write 5–8 sentences here in your own words**, once the table is
> complete. Points worth making, if your numbers support them:
> - under a non-preemptive policy a process's first dispatch is the end of
>   its wait, so FIFO's average response time should come out equal to its
>   average waiting time — the convoy effect in one number
> - round robin fixes response time because everything is dispatched
>   within a tick or so, but it treats every process alike and gives the
>   I/O-bound children no advantage
> - MLFQ should win on turnaround because short, blocking processes leave
>   the system instead of queueing behind long ones
> - the costs: a process-table scan per dispatch and a sweep per tick, and
>   behaviour that depends on tuning — slice lengths decide how much CPU a
>   process gets before demotion, and the boost interval bounds how long a
>   demoted process can starve
> - a boost interval that is too short collapses MLFQ towards round robin,
>   since nothing stays demoted long enough to matter

---

## 4. Gaming the scheduler

The rule that a process which yields voluntarily returns to *the tail of
the same queue* makes this policy exploitable, because the accounting is
per-slice and blocking resets it. A process that runs for one tick less
than its slice and then issues any blocking call — a one-tick sleep is
enough — is never charged a full slice, so it is never demoted, while
consuming nearly all the CPU available at its level.

The `gaming` child in `schedulertest` does exactly this, and the measured
run above shows it working: pid 8 never fell below queue 1, took **32**
ticks of CPU against the honest CPU-bound children's 20, 19 and 19, and
waited **29** ticks against their 52, 70 and 71. It is not being rewarded
for being interactive; it is being rewarded for knowing the slice length.

The standard fix (OSTEP's rule 4′) is to account for the *total* CPU a
process consumes at a level rather than consecutive ticks: do not reset
`slice_ticks` when a process wakes, and demote once the cumulative
allotment is spent. Under that rule the gamer's repeated three-tick
bursts accumulate and it is demoted exactly like an honest CPU-bound
process. This implementation deliberately follows the specified rule
instead, since the specification states that a voluntarily yielding
process returns to the same queue; the boost bounds the resulting damage
to 48 ticks but does not remove it.

Two details worth noting. Gaming is impossible in queue 0, where the
slice is a single tick and the accounting granularity equals the
preemption granularity — there is no sub-slice window to hide in. And the
exploit needs the process to know its slice length, which here is a
compile-time constant; randomising slice boundaries would make the attack
probabilistic rather than reliable.