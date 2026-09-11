#ifndef JOBS_H
#define JOBS_H

#include <sys/types.h>

/* Job / process-group tracking (Part D2, Part E1, Part E2, Part E3, Part E4).
 *
 * Only BACKGROUND and STOPPED processes are registered here. A foreground
 * pipeline that is still running is waited for directly by execute.c's own
 * waitpid() loop, so keeping those pids out of this table means the SIGCHLD
 * handler (which only ever reaps pids it finds in this table) can never
 * race that direct wait -- the two never compete for the same child. The
 * instant a foreground pipeline stops (Ctrl-Z) or a job is handed to
 * `resume ... fg`, ownership of its pids crosses that same boundary in one
 * direction or the other (see jobs_add_stopped_fg / jobs_take_for_fg).
 *
 * Completion messages (D2.8 / D2.9) are NOT printed from the signal handler.
 * The handler only reaps and queues the text; the main loop prints the queue
 * right before it draws the next prompt (jobs_flush_notifications). This is
 * what makes D2.11 hold ("report after the foreground process terminates")
 * and keeps printf() out of signal context (it is not async-signal-safe).
 */

#define JOBS_MAX_PROCS 64

void jobs_init(void);

/* Called by the parent immediately after fork()ing the FIRST process of a
 * background pipeline, with SIGCHLD still blocked. Creates the job (pgid
 * == pid), prints "[job_number] pid" right there (D2.3), remembers the
 * pipeline's full command line, and returns the new job's id. */
int jobs_start_bg(pid_t first_pid, const char *cmd_name, const char *cmdline);

/* Called by the parent once per remaining stage of a background pipeline,
 * right after fork()ing that stage, still with SIGCHLD blocked. */
void jobs_add_bg_proc(pid_t pgid, pid_t pid, const char *cmd_name);

/* Body of the SIGCHLD handler (D2.6 / D2.7): waitpid(pid, WNOHANG |
 * WUNTRACED | WCONTINUED) on every tracked pid, updating Running / Stopped /
 * Done state and queueing completion messages. Async-signal-safe. */
void jobs_sigchld_reap(void);

/* Applies one waitpid() status for `pid` to the table. Used by the reaper
 * above, and by snoop (which consumes a traced job's exit status itself).
 * Must be called from the handler or with SIGCHLD blocked. */
void jobs_on_status_change(pid_t pid, int status);

/* Prints and clears every queued completion message. Called by the main
 * loop just before print_prompt(). */
void jobs_flush_notifications(void);

/* Non-zero if messages are queued. Call with SIGCHLD blocked. */
int jobs_notifications_pending(void);

/* Part E1: "activities" builtin. */
void jobs_print_activities(void);

/* Part E2.7: true if any tracked job has at least one Stopped process. */
int jobs_has_stopped_jobs(void);

/* Part E2.10: SIGHUP (then SIGCONT, so stopped jobs can act on it) to every
 * tracked job's process group. Does not wait for them. */
void jobs_kill_all(void);

/* Registers a foreground pipeline that was just stopped by Ctrl-Z (E2.5).
 * `job_id` > 0 re-uses an existing number (a job that came back through
 * `resume %n fg` and was stopped again keeps its number); 0 allocates a
 * fresh one. Returns the job id. */
int jobs_add_stopped_fg(int job_id, pid_t pgid, int num_procs, const pid_t *pids,
                        char names[][256], const char *cmdline);

/* E3.6: pids of a timed-out (SIGTERM'd) job. They are no longer jobs, but
 * they are still our children, so the SIGCHLD handler reaps them silently
 * instead of leaving zombies behind. */
void jobs_add_orphans(const pid_t *pids, int n);

/* Part E3.4 / E3.10: `resume %n bg`. Returns 0, or -1 if no such job. */
int jobs_resume_bg(int job_number);

/* Part E4 target resolution (only processes this shell spawned, E4.8). */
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

/* Part E3.3: `resume %n fg`. Removes the job from this table (it is now
 * owned by the caller's foreground wait loop) and fills *out. Does NOT send
 * SIGCONT -- the caller must first hand the job the terminal, then continue
 * it (otherwise the job may read the tty before it owns it and get SIGTTIN).
 * Returns 0, or -1 if no such job. */
int jobs_take_for_fg(int job_number, JobSnapshot *out);

#endif
