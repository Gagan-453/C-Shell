# C Shell (cshell)

Shell with additional commands than regular shell using C

## Assumptions

*   **Home Directory:** The directory from which `shell.out` is initially executed is permanently treated as the shell's `~` (home) for the duration of the session.
*   **Path Limits:** All file paths are assumed to fit within standard `PATH_MAX` limits (4096 bytes).
*   **Frecency Storage:** The `hop` command's directory tracking database is stored persistently at `~/.hop_db`.
*   **Background Processes:** Background execution (`&`) suppresses standard terminal output synchronization; process reaping is handled implicitly between command prompts.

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