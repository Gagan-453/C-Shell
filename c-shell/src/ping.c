#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include "ping.h"
#include "jobs.h"

/* A non-negative decimal integer and nothing else. E4.7: anything else --
 * letters, a leading '-', an empty string -- is a syntax error, so a
 * negative number never even reaches the target lookup. */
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

/* Syntax: ping <target> <signal_number>            -- E4 */
void execute_ping(TokenList *tlist) {
    if (tlist->count != 3) { fprintf(stderr, "ping: invalid syntax\n"); return; }

    const char *target = tlist->tokens[1].value;
    const char *signal_arg = tlist->tokens[2].value;

    /* E4.3: the signal number is validated BEFORE the target is looked up,
     * so a bad signal reports a syntax error even when the target is also
     * bogus (`ping 99999 abc` -> "ping: invalid syntax", not "no such
     * process found"). */
    long signal_number;
    if (parse_nonneg_int(signal_arg, &signal_number) != 0) {
        fprintf(stderr, "ping: invalid syntax\n");
        return;
    }

    int sig = (int)(signal_number % 64);   /* E4.2 */

    pid_t kill_target;                     /* what kill() is actually given */

    if (target[0] == '%') {
        /* Job number: the signal goes to the whole process group (E4.1),
         * which kill() expresses as a negative pid. */
        long job_number;
        if (parse_nonneg_int(target + 1, &job_number) != 0) {
            fprintf(stderr, "ping: no such process found\n");
            return;
        }
        pid_t pgid;
        if (jobs_lookup_pgid_by_number((int)job_number, &pgid) != 0) {
            fprintf(stderr, "ping: no such process found\n");   /* E4.4 */
            return;
        }
        kill_target = -pgid;
    } else {
        long pid_value;
        if (parse_nonneg_int(target, &pid_value) != 0) {
            fprintf(stderr, "ping: no such process found\n");
            return;
        }
        /* E4.8: only processes this shell spawned are valid targets, so a
         * live system pid we did not launch is still "no such process". */
        if (jobs_has_pid((pid_t)pid_value) != 0) {
            fprintf(stderr, "ping: no such process found\n");
            return;
        }
        kill_target = (pid_t)pid_value;
    }

    if (kill(kill_target, sig) != 0) {     /* Q61: actually send it with kill() */
        fprintf(stderr, "ping: no such process found\n");
        return;
    }

    /* E4.5 / E4.6: echo the signal number as the user typed it (pre-modulo)
     * and the target exactly as typed, "%2" included. */
    printf("Sent signal %ld to %s\n", signal_number, target);
    fflush(stdout);
}
