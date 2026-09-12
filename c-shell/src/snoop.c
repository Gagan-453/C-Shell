/* The snoop builtin: traces a command's system calls with ptrace and
 * prints how often each one was made and how long it took.
 *
 * ptrace with PTRACE_SYSCALL, the NT_PRSTATUS register sets and <elf.h>
 * exist only on Linux, so elsewhere a stub is compiled instead and the
 * rest of the shell still builds. */
#if defined(__linux__)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/user.h>
#include <sys/uio.h>
#include <elf.h>
#include "snoop.h"
#include "snoop_table.h"
#include "external.h"
#include "jobs.h"

/* The trace goes to stderr so it stays out of a redirected stdout. */
#define SNOOP_OUT stderr

extern char **environ;

#define MAX_SYSCALL_STATS 1024
#define MAX_ARGS          256

/* The syscall number lives in a different register per architecture, and
 * PTRACE_GETREGS does not exist on aarch64, hence GETREGSET below. */
#if defined(__x86_64__)
typedef struct user_regs_struct snoop_regs_t;
#define SNOOP_SYSCALL_NR(r) ((long)(r).orig_rax)
#define SNOOP_HAVE_REGS 1
#elif defined(__aarch64__)
typedef struct user_pt_regs snoop_regs_t;
#define SNOOP_SYSCALL_NR(r) ((long)(r).regs[8])
#define SNOOP_HAVE_REGS 1
#else
typedef struct { long dummy; } snoop_regs_t;
#define SNOOP_SYSCALL_NR(r) (-1L)
#define SNOOP_HAVE_REGS 0
#endif

typedef struct {
    long   nr;
    long   calls;
    double total_time;   /* seconds spent inside this syscall */
    int    order;        /* first-occurrence index, breaks ties when sorting */
} SyscallStat;

static SyscallStat stats[MAX_SYSCALL_STATS];
static int stat_count;

static volatile sig_atomic_t snoop_interrupted;

/* Ctrl-C during a trace detaches from the tracee rather than ending it. */
static void snoop_sigint_handler(int sig) {
    (void)sig;
    snoop_interrupted = 1;
}

/* Looks a syscall number up in the table, or names it by number. */
static const char *syscall_name(long nr) {
    static char fallback[32];
    size_t n = sizeof(syscall_table) / sizeof(syscall_table[0]);
    for (size_t i = 0; i < n; i++) {
        if (syscall_table[i].name != NULL && syscall_table[i].nr == nr)
            return syscall_table[i].name;
    }
    snprintf(fallback, sizeof(fallback), "syscall_%ld", nr);
    return fallback;
}

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* Finds the counters for a syscall, creating them on first sight. */
static SyscallStat *stat_for(long nr) {
    for (int i = 0; i < stat_count; i++)
        if (stats[i].nr == nr) return &stats[i];

    if (stat_count >= MAX_SYSCALL_STATS) return NULL;

    SyscallStat *s = &stats[stat_count];
    s->nr = nr;
    s->calls = 0;
    s->total_time = 0.0;
    s->order = stat_count;
    stat_count++;
    return s;
}

/* Most-called first, with first-seen order breaking ties. */
static int compare_stats(const void *a, const void *b) {
    const SyscallStat *x = a, *y = b;
    if (x->calls != y->calls) return (y->calls > x->calls) - (y->calls < x->calls);
    return (x->order > y->order) - (x->order < y->order);
}

static void print_summary(void) {
    qsort(stats, (size_t)stat_count, sizeof(stats[0]), compare_stats);

    fprintf(SNOOP_OUT, "%-18s %-7s %s\n", "syscall", "calls", "time");
    for (int i = 0; i < stat_count; i++) {
        fprintf(SNOOP_OUT, "%-18s %-7ld %.3fs\n",
                syscall_name(stats[i].nr), stats[i].calls, stats[i].total_time);
    }
    fflush(SNOOP_OUT);
}

static int read_syscall_nr(pid_t pid, long *out) {
#if SNOOP_HAVE_REGS
    snoop_regs_t regs;
    struct iovec io;
    io.iov_base = &regs;
    io.iov_len = sizeof(regs);
    if (ptrace(PTRACE_GETREGSET, pid, (void *)(long)NT_PRSTATUS, &io) < 0) return -1;
    *out = SNOOP_SYSCALL_NR(regs);
    return 0;
#else
    (void)pid;
    *out = -1;
    return -1;
#endif
}

/* Steps an already-stopped tracee from one syscall stop to the next until
 * it exits or Ctrl-C detaches. Returns 1, and fills *final_status, only
 * when the tracee terminated, since that status is consumed here. */
static int trace_loop(pid_t pid, int *final_status) {
    int in_syscall = 0;       /* stops alternate: entry, exit, entry, ... */
    long pending_nr = -1;
    double entry_time = 0.0;
    int deliver = 0;          /* signal to pass on to the tracee, if any */

    while (1) {
        if (ptrace(PTRACE_SYSCALL, pid, 0, (void *)(long)deliver) < 0) break;
        deliver = 0;

        int status;
        pid_t w;
        do {
            w = waitpid(pid, &status, 0);
        } while (w < 0 && errno == EINTR && !snoop_interrupted);

        if (w < 0) {
            if (snoop_interrupted) ptrace(PTRACE_DETACH, pid, 0, 0);
            return 0;
        }

        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            *final_status = status;
            return 1;
        }
        if (!WIFSTOPPED(status)) return 0;

        int sig = WSTOPSIG(status);

        if (sig == (SIGTRAP | 0x80)) {
            if (!in_syscall) {
                /* Counted on entry and timed on exit, so that calls which
                 * never return, like exit_group, are still counted. */
                if (read_syscall_nr(pid, &pending_nr) == 0) {
                    SyscallStat *s = stat_for(pending_nr);
                    if (s) s->calls++;
                    entry_time = now_seconds();
                } else {
                    pending_nr = -1;
                }
                in_syscall = 1;
            } else {
                if (pending_nr >= 0) {
                    SyscallStat *s = stat_for(pending_nr);
                    if (s) s->total_time += now_seconds() - entry_time;
                }
                in_syscall = 0;
            }
        } else if (sig != SIGTRAP) {
            deliver = sig;
        }

        if (snoop_interrupted) {
            ptrace(PTRACE_DETACH, pid, 0, 0);
            return 0;
        }
    }
    return 0;
}

/* Starts a new command under tracing: the child marks itself traced and
 * execs, which stops it and hands control back here. */
static void snoop_command(TokenList *tlist, int first_word_index) {
    char *argv[MAX_ARGS];
    int argc = 0;
    for (int i = first_word_index; i < tlist->count && argc < MAX_ARGS - 1; i++)
        if (tlist->tokens[i].type == TOKEN_WORD) argv[argc++] = tlist->tokens[i].value;
    argv[argc] = NULL;

    if (argc == 0) { fprintf(stderr, "snoop: invalid syntax\n"); return; }

    /* Resolved before forking so a bad name is reported by the shell. */
    char *path = resolve_command_path(argv[0]);
    if (path == NULL) {
        fprintf(stderr, "snoop: command not found\n");
        return;
    }
    if (argv[0][0] == '%') argv[0]++;   /* a lookup hint, not part of argv */

    fflush(stdout);
    fflush(stderr);

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        free(path);
        return;
    }

    if (pid == 0) {
        /* The mask and ignored signals survive the exec, so the traced
         * program has to start from a clean slate. */
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, NULL);
        signal(SIGINT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        signal(SIGTTOU, SIG_DFL);
        signal(SIGTTIN, SIG_DFL);
        ptrace(PTRACE_TRACEME, 0, NULL, NULL);
        execve(path, argv, environ);
        _exit(127);
    }

    free(path);

    int status;
    if (waitpid(pid, &status, 0) < 0) return;

    if (WIFEXITED(status)) {
        if (WEXITSTATUS(status) == 127) fprintf(stderr, "snoop: command not found\n");
        return;
    }

    ptrace(PTRACE_SETOPTIONS, pid, 0, (void *)PTRACE_O_TRACESYSGOOD);
    int final_status;
    trace_loop(pid, &final_status);
    print_summary();
}

/* Attaches to a process that is already running. */
static void snoop_attach(const char *pid_arg) {
    for (const char *p = pid_arg; *p; p++)
        if (!isdigit((unsigned char)*p)) { fprintf(stderr, "snoop: invalid syntax\n"); return; }
    if (pid_arg[0] == '\0') { fprintf(stderr, "snoop: invalid syntax\n"); return; }

    pid_t pid = (pid_t)atoi(pid_arg);

    if (ptrace(PTRACE_ATTACH, pid, NULL, NULL) < 0) {
        if (errno == EPERM) fprintf(stderr, "snoop: permission denied\n");
        else                fprintf(stderr, "snoop: no such process\n");
        return;
    }

    int status;
    if (waitpid(pid, &status, 0) < 0) {
        fprintf(stderr, "snoop: no such process\n");
        return;
    }

    ptrace(PTRACE_SETOPTIONS, pid, 0, (void *)PTRACE_O_TRACESYSGOOD);
    int final_status;
    if (trace_loop(pid, &final_status)) {
        /* The wait above swallowed the exit status, so if the tracee was
         * one of our jobs the table has to be told about it here. */
        jobs_on_status_change(pid, final_status);
    }
    print_summary();
}

/* snoop command [args...] | snoop -p pid */
void execute_snoop(TokenList *tlist) {
    int word_count = 0;
    for (int i = 0; i < tlist->count; i++)
        if (tlist->tokens[i].type == TOKEN_WORD) word_count++;

    if (word_count < 2) { fprintf(stderr, "snoop: invalid syntax\n"); return; }

    stat_count = 0;
    snoop_interrupted = 0;

    struct sigaction sa, old_sa;
    sa.sa_handler = snoop_sigint_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, &old_sa);

    /* If the tracee is also one of our jobs, the SIGCHLD reaper would
     * steal the ptrace stops and leave the trace loop waiting forever. */
    sigset_t chld_block, old_mask;
    sigemptyset(&chld_block);
    sigaddset(&chld_block, SIGCHLD);
    sigprocmask(SIG_BLOCK, &chld_block, &old_mask);

    if (strcmp(tlist->tokens[1].value, "-p") == 0) {
        if (word_count != 3) fprintf(stderr, "snoop: invalid syntax\n");
        else                 snoop_attach(tlist->tokens[2].value);
    } else {
        snoop_command(tlist, 1);
    }

    sigprocmask(SIG_SETMASK, &old_mask, NULL);
    sigaction(SIGINT, &old_sa, NULL);
}

#else /* !__linux__ ------------------------------------------------------- */

#include <stdio.h>
#include "snoop.h"

void execute_snoop(TokenList *tlist) {
    (void)tlist;
    fprintf(stderr, "snoop: not supported on this platform (needs Linux ptrace)\n");
}

#endif /* __linux__ */
