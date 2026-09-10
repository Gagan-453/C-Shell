#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include "jobs.h"

#define MAX_JOBS 256

typedef struct {
    pid_t pid;
    char cmd_name[256];
    int state;              /* 1 Running, 0 Stopped, -1 Done (already reaped) */
} Proc;

typedef struct {
    int job_id;
    pid_t pgid;
    Proc procs[JOBS_MAX_PROCS];
    int num_procs;
    int notified_done;
    int in_use;
    char cmdline[512];      /* original command text, for `resume %n fg` (E3.11) */
} Job;

static Job jobs[MAX_JOBS];
static int next_job_id = 1;

void jobs_init(void) {
    memset(jobs, 0, sizeof(jobs));
    next_job_id = 1;
}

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

int jobs_start_bg(pid_t first_pid, const char *cmd_name, const char *cmdline) {
    Job *j = find_free_slot();
    if (!j) return -1;

    j->in_use = 1;
    j->job_id = next_job_id++;     /* D2.4: monotonic, never reused */
    j->pgid = first_pid;
    j->num_procs = 1;
    j->notified_done = 0;
    j->procs[0].pid = first_pid;
    strncpy(j->procs[0].cmd_name, cmd_name, 255);
    j->procs[0].cmd_name[255] = '\0';
    j->procs[0].state = 1;
    strncpy(j->cmdline, cmdline ? cmdline : cmd_name, 511);
    j->cmdline[511] = '\0';

    /* D2.3: printed before any output the command itself might produce. */
    printf("[%d] %d\n", j->job_id, first_pid);
    fflush(stdout);
    return j->job_id;
}

void jobs_add_bg_proc(pid_t pgid, pid_t pid, const char *cmd_name) {
    Job *j = find_by_pgid(pgid);
    if (!j || j->num_procs >= JOBS_MAX_PROCS) return;

    Proc *p = &j->procs[j->num_procs++];
    p->pid = pid;
    strncpy(p->cmd_name, cmd_name, 255);
    p->cmd_name[255] = '\0';
    p->state = 1;
}

void jobs_on_status_change(pid_t pid, int status) {
    if (!(WIFEXITED(status) || WIFSIGNALED(status))) return; /* stop/continue handled elsewhere */

    for (int i = 0; i < MAX_JOBS; i++) {
        if (!jobs[i].in_use) continue;
        Job *j = &jobs[i];

        for (int p = 0; p < j->num_procs; p++) {
            if (j->procs[p].pid != pid) continue;

            j->procs[p].state = -1;

            int all_done = 1;
            for (int q = 0; q < j->num_procs; q++)
                if (j->procs[q].state != -1) { all_done = 0; break; }

            if (all_done && !j->notified_done) {
                j->notified_done = 1;
                /* D2.13 / E1.8: report using the first command in the job. */
                printf("%s with pid %d exited %s\n",
                       j->procs[0].cmd_name, j->procs[0].pid,
                       WIFSIGNALED(status) ? "abnormally" : "normally");
                fflush(stdout);
                j->in_use = 0;
            }
            return;
        }
    }
}

int jobs_collect_bg_pids(pid_t *out, int max) {
    int n = 0;
    for (int i = 0; i < MAX_JOBS && n < max; i++) {
        if (!jobs[i].in_use) continue;
        for (int p = 0; p < jobs[i].num_procs && n < max; p++)
            if (jobs[i].procs[p].state == 1) out[n++] = jobs[i].procs[p].pid;
    }
    return n;
}

void jobs_print_activities(void) {
    for (int i = 0; i < MAX_JOBS; i++) {
        if (!jobs[i].in_use) continue;
        Job *j = &jobs[i];

        int any_alive = 0;
        for (int p = 0; p < j->num_procs; p++)
            if (j->procs[p].state != -1) any_alive = 1;
        if (!any_alive) continue;

        printf("[%d] pgid %d\n", j->job_id, j->pgid);
        for (int p = 0; p < j->num_procs; p++) {
            if (j->procs[p].state == -1) continue;
            printf("  %d %s %s\n", j->procs[p].pid, j->procs[p].cmd_name,
                   j->procs[p].state == 0 ? "Stopped" : "Running");
        }
    }
}

int jobs_has_stopped_jobs(void) {
    for (int i = 0; i < MAX_JOBS; i++) {
        if (!jobs[i].in_use) continue;
        for (int p = 0; p < jobs[i].num_procs; p++)
            if (jobs[i].procs[p].state == 0) return 1;
    }
    return 0;
}

void jobs_kill_all(void) {
    for (int i = 0; i < MAX_JOBS; i++)
        if (jobs[i].in_use) kill(-jobs[i].pgid, SIGHUP); /* negative pid -> whole group */
}

int jobs_add_stopped_fg(pid_t pgid, int num_procs, const pid_t *pids,
                         char names[][256], const char *cmdline) {
    Job *j = find_free_slot();
    if (!j) return -1;
    if (num_procs > JOBS_MAX_PROCS) num_procs = JOBS_MAX_PROCS;

    j->in_use = 1;
    j->job_id = next_job_id++;
    j->pgid = pgid;
    j->num_procs = num_procs;
    j->notified_done = 0;

    for (int i = 0; i < num_procs; i++) {
        j->procs[i].pid = pids[i];
        strncpy(j->procs[i].cmd_name, names[i], 255);
        j->procs[i].cmd_name[255] = '\0';
        j->procs[i].state = 0; /* Stopped */
    }
    strncpy(j->cmdline, cmdline ? cmdline : (num_procs ? names[0] : ""), 511);
    j->cmdline[511] = '\0';
    return j->job_id;
}

int jobs_resume_bg(int job_number) {
    Job *j = find_by_number(job_number);
    if (!j) return -1;

    kill(-j->pgid, SIGCONT);
    for (int p = 0; p < j->num_procs; p++)
        if (j->procs[p].state != -1) j->procs[p].state = 1;
    j->notified_done = 0;

    /* E3.10 */
    printf("[%d] + Running    %s\n", j->job_id, j->procs[0].cmd_name);
    fflush(stdout);
    return 0;
}

int jobs_take_for_fg(int job_number, JobSnapshot *out) {
    Job *j = find_by_number(job_number);
    if (!j) return -1;

    kill(-j->pgid, SIGCONT);

    out->job_id = j->job_id;
    out->pgid = j->pgid;
    out->num_procs = 0;
    for (int p = 0; p < j->num_procs; p++) {
        if (j->procs[p].state == -1) continue;
        out->pids[out->num_procs] = j->procs[p].pid;
        strncpy(out->names[out->num_procs], j->procs[p].cmd_name, 255);
        out->names[out->num_procs][255] = '\0';
        out->num_procs++;
    }
    strncpy(out->cmdline, j->cmdline, 511);
    out->cmdline[511] = '\0';

    j->in_use = 0; /* now owned by the caller's foreground wait loop */
    return 0;
}
