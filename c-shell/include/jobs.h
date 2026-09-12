/* Interface to the job table.
 *
 * Only background and stopped processes live here. A running foreground
 * pipeline is waited for directly by execute.c, and the SIGCHLD handler
 * only ever reaps pids found in this table, so the two can never compete
 * for the same child; jobs_add_stopped_fg() and jobs_take_for_fg() are
 * where ownership crosses that line.
 *
 * Completion messages are queued rather than printed by the handler,
 * because printf() is not safe in signal context. */

#ifndef JOBS_H
#define JOBS_H

#include <sys/types.h>

#define JOBS_MAX_PROCS 64

void jobs_init(void);

/* Creates a job for a background pipeline and prints its number and pid.
 * Call right after forking the first stage, with SIGCHLD blocked. */
int jobs_start_bg(pid_t first_pid, const char *cmd_name, const char *cmdline);

/* Adds one more stage to that job, under the same conditions. */
void jobs_add_bg_proc(pid_t pgid, pid_t pid, const char *cmd_name);

/* Body of the SIGCHLD handler: reaps tracked pids and updates their state. */
void jobs_sigchld_reap(void);

/* Applies a status obtained elsewhere, e.g. by snoop tracing a job.
 * Call from the handler or with SIGCHLD blocked. */
void jobs_on_status_change(pid_t pid, int status);

/* Prints and clears the queued completion messages. */
void jobs_flush_notifications(void);

/* Non-zero if messages are queued. Call with SIGCHLD blocked. */
int jobs_notifications_pending(void);

/* Lists the live jobs and their processes. */
void jobs_print_activities(void);

/* True if any tracked job has a stopped process. */
int jobs_has_stopped_jobs(void);

/* Hangs up every job, without waiting for them. */
void jobs_kill_all(void);

/* Takes over a foreground pipeline that was just stopped. Pass the job's
 * existing number to keep it, or 0 to allocate a fresh one. */
int jobs_add_stopped_fg(int job_id, pid_t pgid, int num_procs, const pid_t *pids,
                        char names[][256], const char *cmdline);

/* Keeps reaping pids that are no longer jobs, so they leave no zombies. */
void jobs_add_orphans(const pid_t *pids, int n);

/* Continues a stopped job in the background. Returns -1 if there is none. */
int jobs_resume_bg(int job_number);

/* Target lookups, limited to processes this shell started. */
int jobs_has_pid(pid_t pid);
int jobs_lookup_pgid_by_number(int job_number, pid_t *out_pgid);

/* Snapshot of a job handed over to the foreground wait loop. */
typedef struct {
    int job_id;
    pid_t pgid;
    int num_procs;
    pid_t pids[JOBS_MAX_PROCS];
    char names[JOBS_MAX_PROCS][256];
    char cmdline[512];
} JobSnapshot;

/* Removes a job from the table and fills *out with it. Deliberately does
 * not continue the job: the caller has to give it the terminal first, or
 * it may be stopped again the moment it reads. Returns -1 if no such job. */
int jobs_take_for_fg(int job_number, JobSnapshot *out);

#endif
