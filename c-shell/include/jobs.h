#ifndef JOBS_H
#define JOBS_H

#include <sys/types.h>

#define JOBS_MAX_PROCS 64

void jobs_init(void);

/* Called by the parent immediately after fork()ing the FIRST process of a
 * background pipeline, with SIGCHLD still blocked. Creates the job (pgid
 * == pid), prints "[job_number] pid" right there (D2.3), remembers the
 * pipeline's full original command line (for `resume %n fg`'s pre-wait
 * echo, E3.11), and returns the new job's id so later stages of the same
 * pipeline can attach to it.
 */
int jobs_start_bg(pid_t first_pid, const char *cmd_name, const char *cmdline);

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


int jobs_collect_bg_pids(pid_t *out, int max);

void jobs_print_activities(void);

int jobs_has_stopped_jobs(void);


void jobs_kill_all(void);


int jobs_add_stopped_fg(pid_t pgid, int num_procs, const pid_t *pids,
                         char names[][256], const char *cmdline);


int jobs_resume_bg(int job_number);


typedef struct {
    int job_id;
    pid_t pgid;
    int num_procs;
    pid_t pids[JOBS_MAX_PROCS];
    char names[JOBS_MAX_PROCS][256];
    char cmdline[512];
} JobSnapshot;

int jobs_take_for_fg(int job_number, JobSnapshot *out);

#endif
