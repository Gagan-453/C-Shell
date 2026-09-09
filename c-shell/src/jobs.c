#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include "jobs.h"

#define MAX_JOBS 256
#define MAX_PROCS_PER_JOB 64

typedef struct {
    pid_t pid;
    char cmd_name[256];
    int state;              /* 1 Running, -1 Done (Stopped/E2 not wired up yet) */
} Proc;

typedef struct {
    int job_id;
    pid_t pgid;
    Proc procs[MAX_PROCS_PER_JOB];
    int num_procs;
    int notified_done;
    int in_use;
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

static Job *find_free_slot(void) {
    for (int i = 0; i < MAX_JOBS; i++)
        if (!jobs[i].in_use) return &jobs[i];
    return NULL;
}

int jobs_start_bg(pid_t first_pid, const char *cmd_name) {
    Job *j = find_free_slot();
    if (!j) return -1;

    j->in_use = 1;
    j->job_id = next_job_id++;
    j->pgid = first_pid;
    j->num_procs = 1;
    j->notified_done = 0;
    j->procs[0].pid = first_pid;
    strncpy(j->procs[0].cmd_name, cmd_name, 255);
    j->procs[0].cmd_name[255] = '\0';
    j->procs[0].state = 1;

    
    printf("[%d] %d\n", j->job_id, first_pid);
    fflush(stdout);
    return j->job_id;
}

void jobs_add_bg_proc(pid_t pgid, pid_t pid, const char *cmd_name) {
    Job *j = find_by_pgid(pgid);
    if (!j || j->num_procs >= MAX_PROCS_PER_JOB) return;

    Proc *p = &j->procs[j->num_procs++];
    p->pid = pid;
    strncpy(p->cmd_name, cmd_name, 255);
    p->cmd_name[255] = '\0';
    p->state = 1;
}

void jobs_on_status_change(pid_t pid, int status) {
    if (!(WIFEXITED(status) || WIFSIGNALED(status))) return;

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
            if (jobs[i].procs[p].state != -1) out[n++] = jobs[i].procs[p].pid;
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
            printf("  %d %s %s\n", j->procs[p].pid, j->procs[p].cmd_name, "Running");
        }
    }
}
