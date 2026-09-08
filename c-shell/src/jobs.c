#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include "jobs.h"

#define MAX_JOBS 1024

static Job jobs[MAX_JOBS];
static int next_job_id = 1;
static int num_jobs = 0;

void init_jobs(void) {
    num_jobs = 0;

}

void add_job(pid_t pid, const char *cmd_name){
    if (num_jobs < MAX_JOBS) {
        jobs[num_jobs].pid = pid;
        jobs[num_jobs].job_id = next_job_id++;
        strncpy(jobs[num_jobs].cmd_name, cmd_name, 255);
        jobs[num_jobs].cmd_name[255] = '\0';
        jobs[num_jobs].is_done = 0;

        printf("[%d] %d\n", jobs[num_jobs].job_id, pid);
        num_jobs++;
    }
}

void mark_job_done(pid_t pid, int status) {
    for (int i=0; i<num_jobs; i++) {
        if (jobs[i].pid == pid && !jobs[i].is_done) {
            jobs[i].is_done = 1;
            jobs[i].exit_status = status;
            return;
        }
    }
}

void check_background_jobs(void) {
    for (int i=0; i<num_jobs; i++) {
        if (jobs[i].is_done) {
            if (WIFEXITED(jobs[i].exit_status) && WEXITSTATUS(jobs[i].exit_status) == 0) {
                printf("%s with pid %d exited normally\n", jobs[i].cmd_name, jobs[i].pid);

            }
            else {
                printf("%s with pid %d exited abnormally\n", jobs[i].cmd_name, jobs[i].pid);
            }

            for (int j=i; j<num_jobs - 1; j++) {
                jobs[j] = jobs[j+1];
            }
            num_jobs--;
            i--;
        }
    }
}