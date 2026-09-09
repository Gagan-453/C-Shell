#ifndef JOBS_H
#define JOBS_H

#include <sys/types.h>

/* Background job / process-group tracking (Part D2, Part E1).
 *
 * Only BACKGROUND pipelines are registered here. A foreground pipeline is
 * still waited for directly by execute.c's own wait()/waitpid() calls, so
 * keeping foreground pids out of this table means the SIGCHLD handler
 * (which only ever reaps pids it finds in this table) can never race that
 * direct wait — the two never compete for the same child.
 */

void jobs_init(void);

/* Called by the parent immediately after fork()ing the FIRST process of a
 * background pipeline, with SIGCHLD still blocked. Creates the job (pgid
 * == pid), prints "[job_number] pid" right there (D2.3), and returns the
 * new job's id so later stages of the same pipeline can attach to it.
 */
int jobs_start_bg(pid_t first_pid, const char *cmd_name);

/* Called by the parent once per remaining stage of a background pipeline,
 * right after fork()ing that stage, still with SIGCHLD blocked.
 */
void jobs_add_bg_proc(pid_t pgid, pid_t pid, const char *cmd_name);

/* Async-signal context: called from the SIGCHLD handler, once per pid that
 * waitpid(pid, &status, WNOHANG) just reaped. Prints the D2.8 / D2.9
 * completion line once every process in that job has exited, using the
 * first process's name and pid (D2.13 / E1.8).
 */
void jobs_on_status_change(pid_t pid, int status);

/* Fills `out` with every pid this module is still tracking (i.e. every pid
 * the SIGCHLD handler is allowed to waitpid() on) and returns how many.
 */
int jobs_collect_bg_pids(pid_t *out, int max);

/* Part E1: "activities" builtin. */
void jobs_print_activities(void);

#endif
