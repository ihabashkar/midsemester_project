#define _GNU_SOURCE
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// Provided by libc so posix_spawn() can pass the current environment
extern char **environ;

// Convert two timespec structs into elapsed milliseconds
static double elapsed_ms(struct timespec start, struct timespec end) {
    return (end.tv_sec - start.tv_sec) * 1000.0 +
           (end.tv_nsec - start.tv_nsec) / 1e6;
}

// Allocate 'mem_mb' in the parent and touch each page so resident pages exist
static unsigned char *allocate_and_touch(size_t mem_mb) {
    if (mem_mb == 0) return NULL;

    size_t total_bytes = mem_mb * 1024ULL * 1024ULL;
    unsigned char *buf = malloc(total_bytes);
    if (!buf) {
        perror("malloc");
        return NULL;
    }

    // Touch one byte per page (4096 bytes) so Linux faults in real pages
    for (size_t i = 0; i < total_bytes; i += 4096) {
        buf[i] = (unsigned char)(i & 0xFF);
    }
    return buf;
}

// 1. fork() + execvp()
static int run_fork_exec(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }

    int status;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return -1;
    }
    return 0;
}

// 2. vfork() + execvp()
// Child runs in parent's address space until execvp() or _exit(); keep child minimal
static int run_vfork_exec(char *const argv[]) {
    pid_t pid = vfork();
    if (pid < 0) {
        perror("vfork");
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }

    int status;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return -1;
    }
    return 0;
}

// 3. posix_spawn()
static int run_posix_spawn(char *const argv[]) {
    pid_t pid;
    int err = posix_spawn(&pid, argv[0], NULL, NULL, argv, environ);
    if (err != 0) {
        fprintf(stderr, "posix_spawn: %s\n", strerror(err));
        return -1;
    }

    int status;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <fork|vfork|posix_spawn> <parent_mem_mb> <trials>\n", argv[0]);
        return 1;
    }

    const char *method = argv[1];
    size_t mem_mb = (size_t)strtoull(argv[2], NULL, 10);
    int trials = atoi(argv[3]);

    // Allocate parent memory footprint before timing process creation trials
    unsigned char *mem_block = allocate_and_touch(mem_mb);
    if (mem_mb > 0 && mem_block == NULL) {
        return 1;
    }

    // Small external binary to execute after spawning
    char *child_argv[] = {"/bin/true", NULL};

    for (int t = 1; t <= trials; t++) {
        struct timespec start, end;
        int rc = -1;

        clock_gettime(CLOCK_MONOTONIC, &start);
        if (strcmp(method, "fork") == 0) {
            rc = run_fork_exec(child_argv);
        } else if (strcmp(method, "vfork") == 0) {
            rc = run_vfork_exec(child_argv);
        } else if (strcmp(method, "posix_spawn") == 0) {
            rc = run_posix_spawn(child_argv);
        } else {
            fprintf(stderr, "Unknown method: %s\n", method);
            free(mem_block);
            return 1;
        }
        clock_gettime(CLOCK_MONOTONIC, &end);

        if (rc != 0) {
            fprintf(stderr, "Trial %d failed for %s\n", t, method);
            free(mem_block);
            return 1;
        }

        // Output CSV row: method,parent_mem_mb,trial,elapsed_ms
        printf("%s,%zu,%d,%.4f\n", method, mem_mb, t, elapsed_ms(start, end));
    }

    free(mem_block);
    return 0;
}
