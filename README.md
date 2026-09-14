# C Shell (cshell)

Shell with additional commands than regular shell using C

## Assumptions

*   **Home Directory:** The directory from which `shell.out` is initially executed is permanently treated as the shell's `~` (home) for the duration of the session.
*   **Path Limits:** All file paths are assumed to fit within standard `PATH_MAX` limits (4096 bytes).
*   **Frecency Storage:** The `hop` command's directory tracking database is stored persistently at `~/.hop_db`.
*   **Background Processes:** Background execution (`&`) suppresses standard terminal output synchronization; process reaping is handled implicitly between command prompts.
*   **Input Length:** A single input line is capped at 1024 characters, as specified; anything longer is rejected rather than truncated and re-parsed.
*   **Linux-only Builtins:** `spy` and `snoop` assume a Linux `/proc` filesystem and `ptrace` availability, so they are not expected to work on macOS or WSL1.
*   **Signal Numbers:** `ping` wraps the given signal number modulo 64 and validates it before resolving the target process.
*   **xv6 Scheduler:** Queue time slices (1/4/8/16 ticks) and the 48-tick boost interval are compile-time constants in `kernel/param.h`, not tunable at runtime.
*   **xv6 Measurements:** All scheduler numbers in `xv6/report.md` were collected on a single core (`CPUS=1`); multi-core runs will differ because queue selection then races across CPUs.

## Build and Run Instructions

1.  Navigate to the project's root directory containing the source files and `Makefile`.
2.  Compile the project using the provided target:
    ```bash
    make
    ```
3.  Execute the compiled binary:
    ```bash
    ./shell.out
    ```
4.  To exit the shell gracefully, press `Ctrl+D` (EOF).

## AI Usage screenshots pdf
[Drive Link](https://drive.google.com/file/d/11j5E7UALGMT3f3TCI5rHX-zvFcYFkAwf/view?usp=share_link)