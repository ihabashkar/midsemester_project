#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// Buffer size (4 KB) used for read/write, stdio, and initial file creation
#define BUF_SIZE 4096

// Convert two timespec structs into elapsed milliseconds
static double elapsed_ms(struct timespec start, struct timespec end) {
    return (end.tv_sec - start.tv_sec) * 1000.0 +
           (end.tv_nsec - start.tv_nsec) / 1e6;
}

// Create a temporary test file of 'size' bytes before timing begins
static int create_input_file(const char *path, size_t size) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        perror("open input");
        return -1;
    }

    char *buf = malloc(BUF_SIZE);
    if (!buf) {
        perror("malloc");
        close(fd);
        return -1;
    }
    memset(buf, 'A', BUF_SIZE);

    size_t written_total = 0;
    while (written_total < size) {
        size_t to_write = size - written_total;
        if (to_write > BUF_SIZE) to_write = BUF_SIZE;
        ssize_t n = write(fd, buf, to_write);
        if (n <= 0) {
            perror("write input");
            free(buf);
            close(fd);
            return -1;
        }
        written_total += (size_t)n;
    }

    free(buf);
    close(fd);
    return 0;
}

// 1. Unbuffered system calls: read() and write() directly via file descriptors
static int bench_readwrite(const char *src_path, const char *dst_path) {
    int in_fd = open(src_path, O_RDONLY);
    if (in_fd < 0) return -1;

    int out_fd = open(dst_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        close(in_fd);
        return -1;
    }

    char buf[BUF_SIZE];
    ssize_t r;
    // Read chunks from kernel into user-space buffer, then write chunks back to kernel
    while ((r = read(in_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(out_fd, buf + off, (size_t)(r - off));
            if (w <= 0) {
                close(in_fd);
                close(out_fd);
                return -1;
            }
            off += w;
        }
    }

    close(in_fd);
    close(out_fd);
    return (r < 0) ? -1 : 0;
}

// 2. Buffered C library I/O: fread() and fwrite() using FILE* streams
static int bench_stdio(const char *src_path, const char *dst_path) {
    FILE *in = fopen(src_path, "rb");
    if (!in) return -1;

    FILE *out = fopen(dst_path, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }

    char buf[BUF_SIZE];
    size_t r;
    // Standard I/O batches transfers through stream buffers to reduce syscall frequency
    while ((r = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, r, out) != r) {
            fclose(in);
            fclose(out);
            return -1;
        }
    }

    int err = ferror(in) || ferror(out);
    fclose(in);
    fclose(out);
    return err ? -1 : 0;
}

// 3. Memory-mapped I/O: mmap() source and destination files into address space
static int bench_mmap(const char *src_path, const char *dst_path) {
    int in_fd = open(src_path, O_RDONLY);
    if (in_fd < 0) return -1;

    // Determine source file size so mappings match the exact byte length
    struct stat st;
    if (fstat(in_fd, &st) < 0) {
        close(in_fd);
        return -1;
    }
    size_t size = (size_t)st.st_size;

    int out_fd = open(dst_path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        close(in_fd);
        return -1;
    }

    if (size == 0) {
        close(in_fd);
        close(out_fd);
        return 0;
    }

    // Expand destination file to 'size' before mapping it into memory
    if (ftruncate(out_fd, (off_t)size) < 0) {
        close(in_fd);
        close(out_fd);
        return -1;
    }

    void *src_map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, in_fd, 0);
    if (src_map == MAP_FAILED) {
        close(in_fd);
        close(out_fd);
        return -1;
    }

    void *dst_map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, out_fd, 0);
    if (dst_map == MAP_FAILED) {
        munmap(src_map, size);
        close(in_fd);
        close(out_fd);
        return -1;
    }

    // Copy bytes via memory mapping and flush changes to backing object
    memcpy(dst_map, src_map, size);
    msync(dst_map, size, MS_SYNC);

    // Clean up mappings and descriptors
    munmap(dst_map, size);
    munmap(src_map, size);
    close(in_fd);
    close(out_fd);
    return 0;
}

// 4. Zero-copy transfer: sendfile() moves bytes directly between file descriptors in-kernel
static int bench_sendfile(const char *src_path, const char *dst_path) {
    int in_fd = open(src_path, O_RDONLY);
    if (in_fd < 0) return -1;

    struct stat st;
    if (fstat(in_fd, &st) < 0) {
        close(in_fd);
        return -1;
    }

    int out_fd = open(dst_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        close(in_fd);
        return -1;
    }

    off_t offset = 0;
    size_t remaining = (size_t)st.st_size;
    // Loop until all bytes are transferred (sendfile may transfer partial counts)
    while (remaining > 0) {
        ssize_t sent = sendfile(out_fd, in_fd, &offset, remaining);
        if (sent <= 0) {
            if (sent < 0 && errno == EINTR) continue;
            close(in_fd);
            close(out_fd);
            return -1;
        }
        remaining -= (size_t)sent;
    }

    close(in_fd);
    close(out_fd);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <readwrite|stdio|mmap|sendfile> <size_mb> <trials>\n", argv[0]);
        return 1;
    }

    const char *method = argv[1];
    size_t size_mb = (size_t)strtoull(argv[2], NULL, 10);
    int trials = atoi(argv[3]);
    size_t total_bytes = size_mb * 1024ULL * 1024ULL;

    const char *src_path = "bench_input.bin";
    const char *dst_path = "bench_output.bin";

    // Build test file outside the timed trial loop
    if (create_input_file(src_path, total_bytes) != 0) {
        return 1;
    }

    // Run 'trials' repetitions and output CSV rows: method,size_mb,trial,elapsed_ms
    for (int t = 1; t <= trials; t++) {
        struct timespec start, end;
        int rc = -1;

        clock_gettime(CLOCK_MONOTONIC, &start);
        if (strcmp(method, "readwrite") == 0) {
            rc = bench_readwrite(src_path, dst_path);
        } else if (strcmp(method, "stdio") == 0) {
            rc = bench_stdio(src_path, dst_path);
        } else if (strcmp(method, "mmap") == 0) {
            rc = bench_mmap(src_path, dst_path);
        } else if (strcmp(method, "sendfile") == 0) {
            rc = bench_sendfile(src_path, dst_path);
        } else {
            fprintf(stderr, "Unknown method: %s\n", method);
            unlink(src_path);
            return 1;
        }
        clock_gettime(CLOCK_MONOTONIC, &end);

        if (rc != 0) {
            fprintf(stderr, "Benchmark failed for %s on trial %d\n", method, t);
            unlink(dst_path);
            unlink(src_path);
            return 1;
        }

        printf("%s,%zu,%d,%.4f\n", method, size_mb, t, elapsed_ms(start, end));
    }

    // Remove temporary files after benchmark completes
    unlink(dst_path);
    unlink(src_path);
    return 0;
}
