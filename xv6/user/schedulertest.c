// Exercises the scheduler with children that use the CPU in different
// patterns, then reports each child's timing via waitx().
//
//   schedulertest [ncpu] [nio] [ngame]
//   schedulertest cal [units]      measure how many ticks one unit costs
//
// Defaults to 3 CPU-bound and 2 I/O-bound children. A "gaming" child
// blocks just before its slice runs out to hold on to its priority.
//
// CPU-bound children are given a fixed amount of *work* rather than a
// deadline, so that a scheduler which gives them less CPU shows up as a
// longer turnaround instead of an identical one.

#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

// One unit is roughly 1/175 of a tick under qemu on the machine this was
// written on; `schedulertest cal 2000` reprints the real figure, so scale
// CPU_WORK and IO_WORK if a run finishes too fast or too slowly.
#define UNIT      200000 // inner iterations in one unit of work
#define CPU_WORK  5000   // units a cpu-bound child must finish, ~29 ticks
#define IO_WORK   50     // units between two blocking calls, ~1/3 tick
#define IO_ROUNDS 10
#define GAME_TICKS  3  // one tick short of queue 1's 4-tick slice
#define GAME_ROUNDS 12

// A fixed amount of arithmetic. volatile keeps the compiler from
// throwing the loop away at -O, and the sum is returned so that the
// accumulator counts as read; callers are free to ignore it.
static int
work(int units)
{
  volatile int sink = 0;

  for (int u = 0; u < units; u++)
    for (int i = 0; i < UNIT; i++)
      sink += i;

  return sink;
}

// Spin until n ticks have passed. While a process is actually running,
// ticks of wall clock and ticks of CPU advance together, which is what
// lets the gamer stop just short of its slice.
static void
work_until(int n)
{
  int start = uptime();

  while (uptime() - start < n)
    work(1);
}

// Never blocks, so it is charged a full slice at every level and sinks
// to the bottom queue.
static void
cpu_bound(void)
{
  work(CPU_WORK);
  exit(0);
}

// Short bursts separated by blocking: the pattern the policy is meant to
// keep near the top of the queues.
static void
io_bound(void)
{
  for (int i = 0; i < IO_ROUNDS; i++) {
    work(IO_WORK);
    pause(2);
  }
  exit(0);
}

// Uses nearly a whole slice, then blocks briefly. Because blocking
// restores the full slice, this child is never charged one and so is
// never demoted, while still consuming almost all the CPU it can get.
static void
gamer(void)
{
  for (int i = 0; i < GAME_ROUNDS; i++) {
    work_until(GAME_TICKS);
    pause(1);
  }
  exit(0);
}

int
main(int argc, char *argv[])
{
  int ncpu = 3, nio = 2, ngame = 0;
  int total, i, pid;
  int sum_run = 0, sum_wait = 0, sum_tat = 0, sum_rsp = 0, done = 0;

  if (argc >= 2 && argv[1][0] == 'c') { // calibration, no children
    int units = (argc >= 3) ? atoi(argv[2]) : CPU_WORK;
    int t0 = uptime();

    work(units);
    printf("%d units took %d ticks\n", units, uptime() - t0);
    exit(0);
  }

  if (argc >= 2)
    ncpu = atoi(argv[1]);
  if (argc >= 3)
    nio = atoi(argv[2]);
  if (argc >= 4)
    ngame = atoi(argv[3]);
  total = ncpu + nio + ngame;

  printf("schedulertest: %d cpu-bound, %d io-bound, %d gaming\n", ncpu, nio,
         ngame);

  for (i = 0; i < total; i++) {
    pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      if (i < ncpu)
        cpu_bound();
      else if (i < ncpu + nio)
        io_bound();
      else
        gamer();
    }
  }

  printf("pid\trun\twait\ttat\tresp\n");
  for (i = 0; i < total; i++) {
    int st, run, wait, tat, rsp;

    if ((pid = waitx(&st, &run, &wait, &tat, &rsp)) < 0)
      break;
    printf("%d\t%d\t%d\t%d\t%d\n", pid, run, wait, tat, rsp);
    sum_run += run;
    sum_wait += wait;
    sum_tat += tat;
    sum_rsp += rsp;
    done++;
  }

  if (done > 0) {
    // one decimal place, since xv6's printf has no %f
    printf("avg of %d: turnaround %d.%d  waiting %d.%d  response %d.%d  cpu %d.%d\n",
           done, sum_tat / done, (sum_tat * 10 / done) % 10, sum_wait / done,
           (sum_wait * 10 / done) % 10, sum_rsp / done,
           (sum_rsp * 10 / done) % 10, sum_run / done,
           (sum_run * 10 / done) % 10);
  }
  exit(0);
}