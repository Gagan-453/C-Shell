#ifndef SNOOP_TABLE_H
#define SNOOP_TABLE_H

/* Part F2 syscall-number lookup table (Q59: "you may choose the contents
 * of the lookup table ... it should contain a reasonable number of common
 * syscalls"). Numbers are architecture specific, so the table is selected
 * at compile time; anything missing prints as syscall_N (F2.7), which is
 * also what happens wholesale on an architecture with no table here. */

typedef struct {
    long nr;
    const char *name;
} SyscallEntry;

#if defined(__x86_64__)

static const SyscallEntry syscall_table[] = {
    {0,"read"},{1,"write"},{2,"open"},{3,"close"},{4,"stat"},{5,"fstat"},
    {6,"lstat"},{7,"poll"},{8,"lseek"},{9,"mmap"},{10,"mprotect"},
    {11,"munmap"},{12,"brk"},{13,"rt_sigaction"},{14,"rt_sigprocmask"},
    {15,"rt_sigreturn"},{16,"ioctl"},{17,"pread64"},{18,"pwrite64"},
    {19,"readv"},{20,"writev"},{21,"access"},{22,"pipe"},{23,"select"},
    {24,"sched_yield"},{25,"mremap"},{26,"msync"},{27,"mincore"},
    {28,"madvise"},{32,"dup"},{33,"dup2"},{34,"pause"},{35,"nanosleep"},
    {36,"getitimer"},{37,"alarm"},{38,"setitimer"},{39,"getpid"},
    {40,"sendfile"},{41,"socket"},{42,"connect"},{43,"accept"},
    {44,"sendto"},{45,"recvfrom"},{46,"sendmsg"},{47,"recvmsg"},
    {48,"shutdown"},{49,"bind"},{50,"listen"},{51,"getsockname"},
    {52,"getpeername"},{53,"socketpair"},{54,"setsockopt"},
    {55,"getsockopt"},{56,"clone"},{57,"fork"},{58,"vfork"},{59,"execve"},
    {60,"exit"},{61,"wait4"},{62,"kill"},{63,"uname"},{72,"fcntl"},
    {73,"flock"},{74,"fsync"},{75,"fdatasync"},{76,"truncate"},
    {77,"ftruncate"},{78,"getdents"},{79,"getcwd"},{80,"chdir"},
    {81,"fchdir"},{82,"rename"},{83,"mkdir"},{84,"rmdir"},{85,"creat"},
    {86,"link"},{87,"unlink"},{88,"symlink"},{89,"readlink"},{90,"chmod"},
    {91,"fchmod"},{92,"chown"},{95,"umask"},{96,"gettimeofday"},
    {97,"getrlimit"},{98,"getrusage"},{99,"sysinfo"},{100,"times"},
    {101,"ptrace"},{102,"getuid"},{104,"getgid"},{105,"setuid"},
    {106,"setgid"},{107,"geteuid"},{108,"getegid"},{109,"setpgid"},
    {110,"getppid"},{111,"getpgrp"},{112,"setsid"},{118,"getresuid"},
    {121,"getpgid"},{124,"getsid"},{127,"rt_sigpending"},
    {131,"sigaltstack"},{132,"utime"},{137,"statfs"},{138,"fstatfs"},
    {157,"prctl"},{158,"arch_prctl"},{160,"setrlimit"},{161,"chroot"},
    {186,"gettid"},{201,"time"},{219,"restart_syscall"},{202,"futex"},{217,"getdents64"},
    {218,"set_tid_address"},{228,"clock_gettime"},{229,"clock_getres"},
    {230,"clock_nanosleep"},{231,"exit_group"},{232,"epoll_wait"},
    {233,"epoll_ctl"},{257,"openat"},{258,"mkdirat"},{262,"newfstatat"},
    {263,"unlinkat"},{264,"renameat"},{267,"readlinkat"},
    {269,"faccessat"},{270,"pselect6"},{271,"ppoll"},
    {273,"set_robust_list"},{280,"utimensat"},{281,"epoll_pwait"},
    {284,"eventfd"},{290,"eventfd2"},{291,"epoll_create1"},{292,"dup3"},
    {293,"pipe2"},{302,"prlimit64"},{309,"getcpu"},{318,"getrandom"},
    {332,"statx"},{334,"rseq"},{435,"clone3"},{439,"faccessat2"},
};

#elif defined(__aarch64__)

static const SyscallEntry syscall_table[] = {
    {17,"getcwd"},{23,"dup"},{24,"dup3"},{25,"fcntl"},{29,"ioctl"},
    {34,"mkdirat"},{35,"unlinkat"},{37,"linkat"},{38,"renameat"},
    {44,"fstatfs"},{46,"ftruncate"},{48,"faccessat"},{49,"chdir"},
    {56,"openat"},{57,"close"},{59,"pipe2"},{61,"getdents64"},
    {62,"lseek"},{63,"read"},{64,"write"},{65,"readv"},{66,"writev"},
    {67,"pread64"},{68,"pwrite64"},{72,"pselect6"},{73,"ppoll"},
    {78,"readlinkat"},{79,"newfstatat"},{80,"fstat"},{93,"exit"},
    {94,"exit_group"},{96,"set_tid_address"},{98,"futex"},
    {99,"set_robust_list"},{101,"nanosleep"},{113,"clock_gettime"},
    {114,"clock_getres"},{115,"clock_nanosleep"},{124,"sched_yield"},
    {129,"kill"},{131,"tgkill"},{132,"sigaltstack"},{134,"rt_sigaction"},
    {135,"rt_sigprocmask"},{139,"rt_sigreturn"},{153,"times"},
    {154,"setpgid"},{155,"getpgid"},{157,"setsid"},{160,"uname"},
    {165,"getrusage"},{167,"prctl"},{169,"gettimeofday"},{172,"getpid"},
    {173,"getppid"},{174,"getuid"},{175,"geteuid"},{176,"getgid"},
    {177,"getegid"},{178,"gettid"},{179,"sysinfo"},{198,"socket"},
    {200,"bind"},{201,"listen"},{203,"connect"},{206,"sendto"},
    {207,"recvfrom"},{214,"brk"},{215,"munmap"},{216,"mremap"},
    {220,"clone"},{221,"execve"},{222,"mmap"},{226,"mprotect"},
    {233,"madvise"},{260,"wait4"},{261,"prlimit64"},{278,"getrandom"},
    {291,"statx"},{435,"clone3"},
};

#else

static const SyscallEntry syscall_table[] = { {0, NULL} };

#endif

#endif
