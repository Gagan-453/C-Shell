#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "resume.h"
#include "jobs.h"
#include "execute.h"

/* "%<digits>", nothing else. */
static int parse_job_number(const char *s, int *out) {
    if (s[0] != '%') return -1;
    const char *digits = s + 1;
    if (digits[0] == '\0') return -1;
    for (const char *p = digits; *p; p++)
        if (!isdigit((unsigned char)*p)) return -1;
    *out = atoi(digits);
    return 0;
}

/* A plain positive integer, nothing else -- for --timeout <seconds>. */
static int parse_positive_int(const char *s, int *out) {
    if (s[0] == '\0') return -1;
    for (const char *p = s; *p; p++)
        if (!isdigit((unsigned char)*p)) return -1;
    long v = strtol(s, NULL, 10);
    if (v <= 0 || v > 100000000L) return -1;
    *out = (int)v;
    return 0;
}

/* Syntax: resume %job_number (fg [--timeout <seconds>] | bg)   -- E3 */
void execute_resume(TokenList *tlist) {
    if (tlist->count < 3) { fprintf(stderr, "resume: invalid syntax\n"); return; }   /* E3.9 */

    int job_number;
    if (parse_job_number(tlist->tokens[1].value, &job_number) != 0) {
        fprintf(stderr, "resume: invalid syntax\n");
        return;
    }

    const char *mode = tlist->tokens[2].value;

    if (strcmp(mode, "bg") == 0) {
        if (tlist->count != 3) { fprintf(stderr, "resume: invalid syntax\n"); return; }
        if (jobs_resume_bg(job_number) != 0) fprintf(stderr, "resume: no such job\n"); /* E3.8 */
        return;
    }

    if (strcmp(mode, "fg") != 0) { fprintf(stderr, "resume: invalid syntax\n"); return; }

    int timeout_secs = 0;
    if (tlist->count != 3) {
        if (tlist->count != 5 ||
            strcmp(tlist->tokens[3].value, "--timeout") != 0 ||
            parse_positive_int(tlist->tokens[4].value, &timeout_secs) != 0) {
            fprintf(stderr, "resume: invalid syntax\n");
            return;
        }
    }

    JobSnapshot js;
    if (jobs_take_for_fg(job_number, &js) != 0) {
        fprintf(stderr, "resume: no such job\n");                                   /* E3.8 */
        return;
    }

    printf("%s\n", js.cmdline);   /* E3.11: echo the job before waiting on it */
    fflush(stdout);

    /* terminal first, THEN SIGCONT (send_cont = 1), then wait (E3.2, E3.3) */
    execute_wait_foreground(js.job_id, js.pgid, js.num_procs, js.pids, js.names,
                            js.cmdline, timeout_secs, 1);
}
