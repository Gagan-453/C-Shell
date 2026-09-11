#ifndef EXECUTE_H
#define EXECUTE_H

#include <sys/types.h>
#include "lexer.h"

void execute_command(TokenList *tlist);

void execute_wait_foreground(int job_id, pid_t pgid, int num_procs, pid_t *pids,
                             char names[][256], const char *cmdline,
                             int timeout_secs, int send_cont);

void execute_alarm_handler(int sig);

#endif
