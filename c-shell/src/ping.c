/* The ping builtin: sends a signal to one of the shell's own processes,
 * or to the whole process group of one of its jobs. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include "ping.h"
#include "jobs.h"

/* Parses a plain non-negative integer. Rejecting a leading '-' here is
 * what keeps a negative number from ever reaching the signal arithmetic. */
static int parse_nonneg_int(const char *s, long *out) {
    if (s[0] == '\0') return -1;
    for (const char *p = s; *p; p++)
        if (!isdigit((unsigned char)*p)) return -1;

    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < 0) return -1;

    *out = v;
    return 0;
}

/* ping <pid|%job> <signal_number> */
void execute_ping(TokenList *tlist) {
    if (tlist->count != 3) { fprintf(stderr, "ping: invalid syntax\n"); return; }

    const char *target = tlist->tokens[1].value;
    const char *signal_arg = tlist->tokens[2].value;

    /* Checked before the target, so a bad signal is reported as a syntax
     * error even when the target is bogus too. */
    long signal_number;
    if (parse_nonneg_int(signal_arg, &signal_number) != 0) {
        fprintf(stderr, "ping: invalid syntax\n");
        return;
    }

    int sig = (int)(signal_number % 64);   /* wrap into the valid range */

    pid_t kill_target;                     /* what kill() is actually given */

    if (target[0] == '%') {
        /* A job number signals the whole group, which kill() expresses
         * as a negative pid. */
        long job_number;
        if (parse_nonneg_int(target + 1, &job_number) != 0) {
            fprintf(stderr, "ping: no such process found\n");
            return;
        }
        pid_t pgid;
        if (jobs_lookup_pgid_by_number((int)job_number, &pgid) != 0) {
            fprintf(stderr, "ping: no such process found\n");
            return;
        }
        kill_target = -pgid;
    } else {
        long pid_value;
        if (parse_nonneg_int(target, &pid_value) != 0) {
            fprintf(stderr, "ping: no such process found\n");
            return;
        }
        /* Only processes this shell started can be targeted, so a live
         * system pid it did not launch counts as no such process. */
        if (jobs_has_pid((pid_t)pid_value) != 0) {
            fprintf(stderr, "ping: no such process found\n");
            return;
        }
        kill_target = (pid_t)pid_value;
    }

    if (kill(kill_target, sig) != 0) {
        fprintf(stderr, "ping: no such process found\n");
        return;
    }

    /* Echoes what was typed, so the number shown is the one before it was
     * wrapped and the target keeps its "%" if it had one. */
    printf("Sent signal %ld to %s\n", signal_number, target);
    fflush(stdout);
}