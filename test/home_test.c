#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DEV_UIO0_CFG    "/dev/uio0"
#define DEV_UIO1_STATUS "/dev/uio1"

/* /dev/uio0 (write-only configuration register) */
#define UIO0_START_HOMING_BIT (1U << 0)
#define UIO0_ABORT_HOMING_BIT (1U << 1)

/* /dev/uio1 (read-only status register) */
#define UIO1_LIMIT_X_BIT      (1U << 0)
#define UIO1_LIMIT_Y_BIT      (1U << 1)
#define UIO1_LIMIT_Z_BIT      (1U << 2)
#define UIO1_HOMING_ACTIVE_BIT (1U << 3)
#define UIO1_HOMED_BIT        (1U << 4)
#define UIO1_HOME_FAULT_BIT   (1U << 5)

#define POLL_INTERVAL_MS      50U
#define HOMING_TIMEOUT_SEC    30U

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000ULL) + ((uint64_t)ts.tv_nsec / 1000000ULL);
}

static void sleep_ms(unsigned int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000U;
    ts.tv_nsec = (long)(ms % 1000U) * 1000000L;
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

static int write_u32_dev(const char *path, uint32_t value) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        fprintf(stderr, "Failed to open %s for writing: %s\n", path, strerror(errno));
        return -1;
    }

    size_t offset = 0;
    const uint8_t *buf = (const uint8_t *)&value;
    while (offset < sizeof(value)) {
        ssize_t n = write(fd, buf + offset, sizeof(value) - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "Failed to write to %s: %s\n", path, strerror(errno));
            close(fd);
            return -1;
        }
        offset += (size_t)n;
    }

    if (close(fd) != 0) {
        fprintf(stderr, "Failed to close %s: %s\n", path, strerror(errno));
        return -1;
    }
    return 0;
}

static int read_u32_fd(int fd, const char *path, uint32_t *out) {
    if (lseek(fd, 0, SEEK_SET) < 0) {
        fprintf(stderr, "Failed to seek %s: %s\n", path, strerror(errno));
        return -1;
    }

    size_t offset = 0;
    uint32_t value = 0;
    uint8_t *buf = (uint8_t *)&value;
    while (offset < sizeof(value)) {
        ssize_t n = read(fd, buf + offset, sizeof(value) - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "Failed to read from %s: %s\n", path, strerror(errno));
            return -1;
        }
        if (n == 0) {
            fprintf(stderr, "Unexpected EOF reading %s\n", path);
            return -1;
        }
        offset += (size_t)n;
    }

    *out = value;
    return 0;
}

static void print_status(uint32_t status) {
    bool lim_x = (status & UIO1_LIMIT_X_BIT) != 0;
    bool lim_y = (status & UIO1_LIMIT_Y_BIT) != 0;
    bool lim_z = (status & UIO1_LIMIT_Z_BIT) != 0;
    bool active = (status & UIO1_HOMING_ACTIVE_BIT) != 0;
    bool homed = (status & UIO1_HOMED_BIT) != 0;
    bool fault = (status & UIO1_HOME_FAULT_BIT) != 0;

    printf("=== /dev/uio1 Status: 0x%08X ===\n", status);
    printf("  Limit Switches : X=%d, Y=%d, Z=%d\n", lim_x ? 1 : 0, lim_y ? 1 : 0, lim_z ? 1 : 0);
    printf("  Homing Active  : %s\n", active ? "YES (1)" : "NO (0)");
    printf("  Homed          : %s\n", homed ? "YES (1)" : "NO (0)");
    printf("  Home Fault     : %s\n", fault ? "YES (1)" : "NO (0)");
}

int main(void) {
    int status_fd = open(DEV_UIO1_STATUS, O_RDONLY);
    if (status_fd < 0) {
        fprintf(stderr, "Failed to open %s: %s\n", DEV_UIO1_STATUS, strerror(errno));
        return EXIT_FAILURE;
    }

    uint32_t status = 0;
    if (read_u32_fd(status_fd, DEV_UIO1_STATUS, &status) != 0) {
        close(status_fd);
        return EXIT_FAILURE;
    }
    printf("Initial status before homing:\n");
    print_status(status);

    printf("Sending start homing command (bit 0 = 1) to %s...\n", DEV_UIO0_CFG);
    if (write_u32_dev(DEV_UIO0_CFG, UIO0_START_HOMING_BIT) != 0) {
        close(status_fd);
        return EXIT_FAILURE;
    }

    uint64_t start_ms = monotonic_ms();
    uint64_t deadline_ms = start_ms + ((uint64_t)HOMING_TIMEOUT_SEC * 1000ULL);
    bool timed_out = false;

    while (true) {
        if (read_u32_fd(status_fd, DEV_UIO1_STATUS, &status) != 0) {
            close(status_fd);
            return EXIT_FAILURE;
        }

        bool active = (status & UIO1_HOMING_ACTIVE_BIT) != 0;
        bool fault = (status & UIO1_HOME_FAULT_BIT) != 0;
        bool homed = (status & UIO1_HOMED_BIT) != 0;

        if (fault || (!active && homed)) {
            break;
        }

        if (monotonic_ms() >= deadline_ms) {
            timed_out = true;
            fprintf(stderr, "Homing timed out after %u seconds; sending abort...\n", HOMING_TIMEOUT_SEC);
            (void)write_u32_dev(DEV_UIO0_CFG, UIO0_ABORT_HOMING_BIT);
            sleep_ms(POLL_INTERVAL_MS);
            (void)read_u32_fd(status_fd, DEV_UIO1_STATUS, &status);
            break;
        }

        sleep_ms(POLL_INTERVAL_MS);
    }

    printf("\nFinal status before exit:\n");
    print_status(status);

    close(status_fd);

    if (timed_out || ((status & UIO1_HOME_FAULT_BIT) != 0)) {
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}