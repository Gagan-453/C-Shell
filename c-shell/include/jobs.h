#ifndef JOBS_H
#define JOBS_H

#include <sys/types.h>

typedef struct {
    pid_t pid;
    int job_id;
    char cmd_name[256];
    int is_done;
    int exit_status;
} Job;

void init_jobs(void);
void add_job(pid_t pid, const char *cmd_name);
void mark_job_done(pid_t pid, int status);
void check_background_jobs(void);

#endif