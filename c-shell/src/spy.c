#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <limits.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "spy.h"

#define MAX_MEM_PATHS 512
#define MAX_FDS       1024

/* F1.5: the TYPE column. Sockets are deliberately reported so the caller
 * can drop them -- "exclude network types" means they must not appear in
 * the listing at all. */
static const char *type_name(mode_t m) {
    if (S_ISREG(m))  return "REG";
    if (S_ISDIR(m))  return "DIR";
    if (S_ISCHR(m))  return "CHR";
    if (S_ISBLK(m))  return "BLK";
    if (S_ISFIFO(m)) return "FIFO";
    if (S_ISLNK(m))  return "LNK";
    if (S_ISSOCK(m)) return "SOCK";
    return "unknown";
}

static void print_row(pid_t pid, const char *fd, const char *type, const char *path) {
    printf("%-6d %-6s %-6s %s\n", (int)pid, fd, type, path);
}

/* readlink() wrapper that always NUL-terminates. Returns 0 on success and
 * leaves errno alone for the caller to inspect on failure. */
static int read_link(const char *proc_path, char *buf, size_t bufsz) {
    ssize_t n = readlink(proc_path, buf, bufsz - 1);
    if (n < 0) return -1;
    buf[n] = '\0';
    return 0;
}

/* F1.4 "mem": every distinct file backing one of the process's memory
 * mappings, from /proc/<pid>/maps. Anonymous and pseudo mappings ([heap],
 * [stack], [vdso], ...) have no backing file and are skipped. */
static void print_mem_mappings(pid_t pid, const char *exe_path) {
    char maps_path[PATH_MAX];
    snprintf(maps_path, sizeof(maps_path), "/proc/%d/maps", (int)pid);

    FILE *f = fopen(maps_path, "r");
    if (!f) return;

    char *seen[MAX_MEM_PATHS];
    int nseen = 0;
    char line[PATH_MAX + 256];

    while (fgets(line, sizeof(line), f)) {
        /* address perms offset dev inode pathname -- the pathname is the
         * sixth field and may itself contain spaces, so scan past exactly
         * five fields rather than tokenising the whole line. */
        char *p = line;
        for (int field = 0; field < 5; field++) {
            while (*p == ' ' || *p == '\t') p++;
            while (*p && *p != ' ' && *p != '\t') p++;
        }
        while (*p == ' ' || *p == '\t') p++;

        size_t len = strlen(p);
        while (len > 0 && (p[len - 1] == '\n' || p[len - 1] == '\r')) p[--len] = '\0';

        if (p[0] != '/') continue;   /* anonymous, [heap], [stack], ... */
        if (exe_path && strcmp(p, exe_path) == 0) continue;  /* already shown as "txt" */

        int duplicate = 0;
        for (int i = 0; i < nseen; i++)
            if (strcmp(seen[i], p) == 0) { duplicate = 1; break; }
        if (duplicate) continue;     /* F1.4: unique mappings only */

        if (nseen < MAX_MEM_PATHS) {
            seen[nseen] = strdup(p);
            if (seen[nseen] == NULL) break;
            nseen++;
        }

        struct stat st;
        const char *type = (stat(p, &st) == 0) ? type_name(st.st_mode) : "REG";
        if (strcmp(type, "SOCK") == 0) continue;
        print_row(pid, "mem", type, p);
    }

    for (int i = 0; i < nseen; i++) free(seen[i]);
    fclose(f);
}

static int compare_fds(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

/* The numeric descriptors, in ascending order (readdir order is not). */
static void print_numeric_fds(pid_t pid) {
    char dir_path[PATH_MAX];
    snprintf(dir_path, sizeof(dir_path), "/proc/%d/fd", (int)pid);

    DIR *d = opendir(dir_path);
    if (!d) return;

    int fds[MAX_FDS];
    int nfds = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && nfds < MAX_FDS) {
        if (!isdigit((unsigned char)ent->d_name[0])) continue;
        fds[nfds++] = atoi(ent->d_name);
    }
    closedir(d);

    qsort(fds, (size_t)nfds, sizeof(int), compare_fds);

    for (int i = 0; i < nfds; i++) {
        char link_path[PATH_MAX];
        char target[PATH_MAX];
        snprintf(link_path, sizeof(link_path), "/proc/%d/fd/%d", (int)pid, fds[i]);
        if (read_link(link_path, target, sizeof(target)) != 0) continue;

        /* stat() through /proc/<pid>/fd/<n> describes the open file itself,
         * so it identifies sockets and pipes even though their readlink
         * targets ("socket:[12345]") are not real paths. */
        struct stat st;
        const char *type = "unknown";
        if (stat(link_path, &st) == 0) type = type_name(st.st_mode);

        if (strcmp(type, "SOCK") == 0) continue;   /* F1.5: no network types */

        char fd_label[16];
        snprintf(fd_label, sizeof(fd_label), "%d", fds[i]);
        print_row(pid, fd_label, type, target);
    }
}

/* Syntax: spy [pid]                                -- F1 */
void execute_spy(TokenList *tlist) {
    int word_count = 0;
    for (int i = 0; i < tlist->count; i++)
        if (tlist->tokens[i].type == TOKEN_WORD) word_count++;

    if (word_count > 2) { fprintf(stderr, "spy: invalid syntax\n"); return; }  /* F1.8 */

    pid_t pid;
    if (word_count == 1) {
        pid = getpid();            /* F1.1: no argument -> the shell itself */
    } else {
        const char *arg = tlist->tokens[1].value;
        if (arg[0] == '\0') { fprintf(stderr, "spy: invalid syntax\n"); return; }
        for (const char *p = arg; *p; p++)
            if (!isdigit((unsigned char)*p)) { fprintf(stderr, "spy: invalid syntax\n"); return; }
        pid = (pid_t)atoi(arg);
    }

    char proc_path[PATH_MAX];
    snprintf(proc_path, sizeof(proc_path), "/proc/%d", (int)pid);

    struct stat st;
    if (stat(proc_path, &st) != 0) {
        fprintf(stderr, "spy: no such process\n");        /* F1.7 */
        return;
    }

    /* The process exists, but it may belong to another user. The cwd link
     * is the cheapest probe: EACCES/EPERM here means every other link under
     * /proc/<pid> is unreadable too (Q60). */
    char cwd_target[PATH_MAX];
    snprintf(proc_path, sizeof(proc_path), "/proc/%d/cwd", (int)pid);
    if (read_link(proc_path, cwd_target, sizeof(cwd_target)) != 0) {
        if (errno == EACCES || errno == EPERM) {
            fprintf(stderr, "spy: permission denied\n");
            return;
        }
        fprintf(stderr, "spy: no such process\n");        /* it exited underneath us */
        return;
    }

    printf("%-6s %-6s %-6s %s\n", "PID", "FD", "TYPE", "PATH");

    print_row(pid, "cwd", "DIR", cwd_target);             /* F1.4 */

    char exe_target[PATH_MAX];
    int have_exe = 0;
    snprintf(proc_path, sizeof(proc_path), "/proc/%d/exe", (int)pid);
    if (read_link(proc_path, exe_target, sizeof(exe_target)) == 0) {
        print_row(pid, "txt", "REG", exe_target);
        have_exe = 1;
    }

    print_mem_mappings(pid, have_exe ? exe_target : NULL);
    print_numeric_fds(pid);

    fflush(stdout);
}
