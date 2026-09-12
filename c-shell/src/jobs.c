/* Job table: tracks background and stopped process groups, reaps their
 * children from the SIGCHLD handler, and queues completion messages for
 * the main loop to print. */

#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include "jobs.h"

#define MAX_JOBS    256
#define MAX_NOTES   64
#define NOTE_LEN    320
#define MAX_ORPHANS 256

enum { PROC_DONE = -1, PROC_STOPPED = 0, PROC_RUNNING = 1 };

typedef struct {
    pid_t pid;
    char  cmd_name[256];
    int   state;            /* PROC_RUNNING / PROC_STOPPED / PROC_DONE */
    int   status;           /* raw waitpid() status once PROC_DONE      */
} Proc;

typedef struct {
    int   job_id;
    pid_t pgid;
    Proc  procs[JOBS_MAX_PROCS];
    int   num_procs;
    int   in_use;
    char  cmdline[512];     /* text of the command, for status messages */
} Job;

static Job jobs[MAX_JOBS];
static int next_job_id = 1;

/* Completion messages, filled by the handler and drained by the main loop. */
static char notes[MAX_NOTES][NOTE_LEN];
static volatile sig_atomic_t note_count = 0;

/* Pids of killed jobs: no longer listed, but still ours to reap. */
static pid_t orphans[MAX_ORPHANS];
static int   n_orphans = 0;

/* ---------- SIGCHLD masking around every table mutation from main ---------- */

static void block_sigchld(sigset_t *old) {
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, SIGCHLD);
    sigprocmask(SIG_BLOCK, &s, old);
}

static void restore_mask(const sigset_t *old) {
    sigprocmask(SIG_SETMASK, old, NULL);
}

/* ---------- string building that is safe inside a signal handler ---------- */

static size_t put_str(char *buf, size_t pos, const char *s) {
    while (*s && pos + 1 < NOTE_LEN) buf[pos++] = *s++;
    buf[pos] = '\0';
    return pos;
}

static size_t put_long(char *buf, size_t pos, long v) {
    char tmp[24];
    int n = 0;
    if (v < 0) { pos = put_str(buf, pos, "-"); v = -v; }
    do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v > 0);
    while (n > 0 && pos + 1 < NOTE_LEN) buf[pos++] = tmp[--n];
    buf[pos] = '\0';
    return pos;
}

/* Builds one completion line and leaves it for the main loop. */
static void queue_note(const char *name, pid_t pid, int abnormal) {
    if (note_count >= MAX_NOTES) return;
    char *b = notes[note_count];
    size_t p = 0;
    p = put_str(b, p, name);
    p = put_str(b, p, " with pid ");
    p = put_long(b, p, (long)pid);
    put_str(b, p, abnormal ? " exited abnormally\n" : " exited normally\n");
    note_count = note_count + 1;
}

/* ---------- lookups ---------- */

static Job *find_by_pgid(pid_t pgid) {
    for (int i = 0; i < MAX_JOBS; i++)
        if (jobs[i].in_use && jobs[i].pgid == pgid) return &jobs[i];
    return NULL;
}

static Job *find_by_number(int job_id) {
    for (int i = 0; i < MAX_JOBS; i++)
        if (jobs[i].in_use && jobs[i].job_id == job_id) return &jobs[i];
    return NULL;
}

static Job *find_free_slot(void) {
    for (int i = 0; i < MAX_JOBS; i++)
        if (!jobs[i].in_use) return &jobs[i];
    return NULL;
}

void jobs_init(void) {
    memset(jobs, 0, sizeof(jobs));
    next_job_id = 1;
    note_count = 0;
    n_orphans = 0;
}

/* ---------- creation ---------- */

/* Creates a job for a new background pipeline and announces it. */
int jobs_start_bg(pid_t first_pid, const char *cmd_name, const char *cmdline) {
    Job *j = find_free_slot();
    if (!j) return -1;

    memset(j, 0, sizeof(*j));
    j->in_use = 1;
    j->job_id = next_job_id++;     /* ids only ever increase within a session */
    j->pgid = first_pid;
    j->num_procs = 1;
    j->procs[0].pid = first_pid;
    strncpy(j->procs[0].cmd_name, cmd_name, 255);
    j->procs[0].state = PROC_RUNNING;
    strncpy(j->cmdline, cmdline ? cmdline : cmd_name, 511);

    /* The child waits on a pipe until this line is out, so the job number
     * always appears before any output the command produces. */
    printf("[%d] %d\n", j->job_id, (int)first_pid);
    fflush(stdout);
    return j->job_id;
}

/* Adds a later stage of a background pipeline to its existing job. */
void jobs_add_bg_proc(pid_t pgid, pid_t pid, const char *cmd_name) {
    Job *j = find_by_pgid(pgid);
    if (!j || j->num_procs >= JOBS_MAX_PROCS) return;

    Proc *p = &j->procs[j->num_procs++];
    p->pid = pid;
    strncpy(p->cmd_name, cmd_name, 255);
    p->cmd_name[255] = '\0';
    p->state = PROC_RUNNING;
    p->status = 0;
}

/* Takes over a foreground pipeline that was just stopped. A job coming
 * back from the foreground keeps the number it already had. */
int jobs_add_stopped_fg(int job_id, pid_t pgid, int num_procs, const pid_t *pids,
                        char names[][256], const char *cmdline) {
    sigset_t old;
    block_sigchld(&old);

    Job *j = find_free_slot();
    if (!j) { restore_mask(&old); return -1; }
    if (num_procs > JOBS_MAX_PROCS) num_procs = JOBS_MAX_PROCS;

    memset(j, 0, sizeof(*j));
    j->job_id = (job_id > 0) ? job_id : next_job_id++;
    j->pgid = pgid;
    j->num_procs = num_procs;
    for (int i = 0; i < num_procs; i++) {
        j->procs[i].pid = pids[i];
        strncpy(j->procs[i].cmd_name, names[i], 255);
        j->procs[i].state = PROC_STOPPED;
    }
    strncpy(j->cmdline, cmdline ? cmdline : (num_procs ? names[0] : ""), 511);
    j->in_use = 1;               /* published last: handler never sees half a job */

    restore_mask(&old);
    return j->job_id;
}

/* Remembers pids that are no longer jobs so they do not become zombies. */
void jobs_add_orphans(const pid_t *pids, int n) {
    sigset_t old;
    block_sigchld(&old);
    for (int i = 0; i < n && n_orphans < MAX_ORPHANS; i++)
        if (pids[i] > 0) orphans[n_orphans++] = pids[i];
    restore_mask(&old);
}

/* ---------- state changes (handler context or SIGCHLD blocked) ---------- */

/* Folds one waitpid() status into a process, and reports the job once
 * every process in it has finished. */
static void apply_status(Job *j, Proc *p, int status) {
    if (WIFSTOPPED(status))   { p->state = PROC_STOPPED; return; }
    if (WIFCONTINUED(status)) { p->state = PROC_RUNNING; return; }
    if (!(WIFEXITED(status) || WIFSIGNALED(status))) return;

    p->state = PROC_DONE;
    p->status = status;

    for (int q = 0; q < j->num_procs; q++)
        if (j->procs[q].state != PROC_DONE) return;     /* job not finished yet */

    /* One message per job, naming the first command and using its status:
     * exited normally if it returned, abnormally if a signal killed it. */
    queue_note(j->procs[0].cmd_name, j->procs[0].pid, WIFSIGNALED(j->procs[0].status));
    j->in_use = 0;
}

/* Applies a status obtained elsewhere, so the job table stays current. */
void jobs_on_status_change(pid_t pid, int status) {
    for (int i = 0; i < MAX_JOBS; i++) {
        if (!jobs[i].in_use) continue;
        for (int p = 0; p < jobs[i].num_procs; p++) {
            if (jobs[i].procs[p].pid == pid && jobs[i].procs[p].state != PROC_DONE) {
                apply_status(&jobs[i], &jobs[i].procs[p], status);
                return;
            }
        }
    }
}

/* Collects every pending child event without blocking. WUNTRACED and
 * WCONTINUED keep stopped and continued jobs visible; each pid is drained
 * in a loop because several signals can arrive as one delivery. */
void jobs_sigchld_reap(void) {
    for (int i = 0; i < MAX_JOBS; i++) {
        for (int p = 0; jobs[i].in_use && p < jobs[i].num_procs; p++) {
            Proc *pr = &jobs[i].procs[p];
            while (jobs[i].in_use && pr->state != PROC_DONE) {
                int status;
                pid_t r = waitpid(pr->pid, &status, WNOHANG | WUNTRACED | WCONTINUED);
                if (r != pr->pid) {
                    if (r < 0) { pr->state = PROC_DONE; pr->status = 0; } /* ECHILD: gone */
                    break;
                }
                apply_status(&jobs[i], pr, status);
            }
        }
    }

    for (int i = 0; i < n_orphans; ) {
        int status;
        pid_t r = waitpid(orphans[i], &status, WNOHANG);
        if (r < 0 || (r == orphans[i] && (WIFEXITED(status) || WIFSIGNALED(status)))) {
            orphans[i] = orphans[--n_orphans];      /* reaped: drop it */
        } else {
            i++;
        }
    }
}

/* Prints and clears the queued completion messages. */
void jobs_flush_notifications(void) {
    sigset_t old;
    block_sigchld(&old);
    for (int i = 0; i < note_count; i++) fputs(notes[i], stdout);
    note_count = 0;
    fflush(stdout);
    restore_mask(&old);
}

int jobs_notifications_pending(void) {
    return note_count > 0;
}

/* ---------- queries / commands ---------- */

/* Lists every live job, its group and its processes. */
void jobs_print_activities(void) {
    sigset_t old;
    block_sigchld(&old);

    /* Slots get re-used, so table order is not launch order; sorting by
     * the ever-increasing job id puts the oldest job first. */
    int idx[MAX_JOBS];
    int n = 0;
    for (int i = 0; i < MAX_JOBS; i++) {
        if (!jobs[i].in_use) continue;
        int k = n++;
        while (k > 0 && jobs[idx[k - 1]].job_id > jobs[i].job_id) { idx[k] = idx[k - 1]; k--; }
        idx[k] = i;
    }

    for (int k = 0; k < n; k++) {
        Job *j = &jobs[idx[k]];
        int any_alive = 0;
        for (int p = 0; p < j->num_procs; p++)
            if (j->procs[p].state != PROC_DONE) any_alive = 1;
        if (!any_alive) continue;

        printf("[%d] pgid %d\n", j->job_id, (int)j->pgid);
        for (int p = 0; p < j->num_procs; p++) {
            if (j->procs[p].state == PROC_DONE) continue;
            printf("  %d  %s  %s\n", (int)j->procs[p].pid, j->procs[p].cmd_name,
                   j->procs[p].state == PROC_STOPPED ? "Stopped" : "Running");
        }
    }
    fflush(stdout);
    restore_mask(&old);
}

int jobs_has_stopped_jobs(void) {
    sigset_t old;
    block_sigchld(&old);
    int found = 0;
    for (int i = 0; i < MAX_JOBS && !found; i++) {
        if (!jobs[i].in_use) continue;
        for (int p = 0; p < jobs[i].num_procs; p++)
            if (jobs[i].procs[p].state == PROC_STOPPED) { found = 1; break; }
    }
    restore_mask(&old);
    return found;
}

/* Hangs up every remaining job as the shell exits. */
void jobs_kill_all(void) {
    sigset_t old;
    block_sigchld(&old);
    for (int i = 0; i < MAX_JOBS; i++) {
        if (!jobs[i].in_use) continue;
        kill(-jobs[i].pgid, SIGHUP);    /* negative pid: the whole group */
        kill(-jobs[i].pgid, SIGCONT);   /* a stopped process acts on it only once resumed */
    }
    restore_mask(&old);
}

/* Returns 0 if this pid is one of the shell's own live processes. */
int jobs_has_pid(pid_t pid) {
    sigset_t old;
    block_sigchld(&old);
    int rc = -1;
    for (int i = 0; i < MAX_JOBS && rc != 0; i++) {
        if (!jobs[i].in_use) continue;
        for (int p = 0; p < jobs[i].num_procs; p++)
            if (jobs[i].procs[p].pid == pid && jobs[i].procs[p].state != PROC_DONE) { rc = 0; break; }
    }
    restore_mask(&old);
    return rc;
}

int jobs_lookup_pgid_by_number(int job_number, pid_t *out_pgid) {
    sigset_t old;
    block_sigchld(&old);
    Job *j = find_by_number(job_number);
    if (j) *out_pgid = j->pgid;
    restore_mask(&old);
    return j ? 0 : -1;
}

/* Continues a stopped job in the background and marks it running. */
int jobs_resume_bg(int job_number) {
    sigset_t old;
    block_sigchld(&old);
    Job *j = find_by_number(job_number);
    if (!j) { restore_mask(&old); return -1; }

    kill(-j->pgid, SIGCONT);
    for (int p = 0; p < j->num_procs; p++)
        if (j->procs[p].state != PROC_DONE) j->procs[p].state = PROC_RUNNING;

    printf("[%d] + Running    %s\n", j->job_id, j->cmdline);
    fflush(stdout);
    restore_mask(&old);
    return 0;
}

/* Copies a job out of the table and drops it, handing its processes to
 * the caller's foreground wait so the two never reap the same child. */
int jobs_take_for_fg(int job_number, JobSnapshot *out) {
    sigset_t old;
    block_sigchld(&old);
    Job *j = find_by_number(job_number);
    if (!j) { restore_mask(&old); return -1; }

    out->job_id = j->job_id;
    out->pgid = j->pgid;
    out->num_procs = 0;
    for (int p = 0; p < j->num_procs; p++) {
        if (j->procs[p].state == PROC_DONE) continue;
        out->pids[out->num_procs] = j->procs[p].pid;
        strncpy(out->names[out->num_procs], j->procs[p].cmd_name, 255);
        out->names[out->num_procs][255] = '\0';
        out->num_procs++;
    }
    strncpy(out->cmdline, j->cmdline, 511);
    out->cmdline[511] = '\0';

    j->in_use = 0;
    restore_mask(&old);
    return 0;
}
