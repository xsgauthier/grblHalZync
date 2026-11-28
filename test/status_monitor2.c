#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define DEV_UIO1_STATUS        "/dev/uio1"
#define UIO_MAP_SIZE           4096U

/* /dev/uio1 (read-only status register) */
#define UIO1_LIMIT_X_BIT       (1U << 0)
#define UIO1_LIMIT_Y_BIT       (1U << 1)
#define UIO1_LIMIT_Z_BIT       (1U << 2)
#define UIO1_HOMING_ACTIVE_BIT (1U << 3)
#define UIO1_HOMED_BIT         (1U << 4)
#define UIO1_HOME_FAULT_BIT    (1U << 5)

#define POLL_INTERVAL_MS       100U

static volatile sig_atomic_t keep_running = 1;

static void handle_sigint(int sig) {
    (void)sig;
    keep_running = 0;
}

static void sleep_ms(unsigned int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000U;
    ts.tv_nsec = (long)(ms % 1000U) * 1000000L;
    while (keep_running && nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

static void print_status_line(uint32_t status) {
    int lim_x = (status & UIO1_LIMIT_X_BIT) ? 1 : 0;
    int lim_y = (status & UIO1_LIMIT_Y_BIT) ? 1 : 0;
    int lim_z = (status & UIO1_LIMIT_Z_BIT) ? 1 : 0;
    int active = (status & UIO1_HOMING_ACTIVE_BIT) ? 1 : 0;
    int homed = (status & UIO1_HOMED_BIT) ? 1 : 0;
    int fault = (status & UIO1_HOME_FAULT_BIT) ? 1 : 0;

    printf("RAW=0x%08X | LIM[X=%d Y=%d Z=%d] | ACTIVE=%d | HOMED=%d | FAULT=%d\n",
           status, lim_x, lim_y, lim_z, active, homed, fault);
    fflush(stdout);
}

int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) != 0) {
        fprintf(stderr, "Failed to install SIGINT handler: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }

    int fd = open(DEV_UIO1_STATUS, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "Failed to open %s: %s\n", DEV_UIO1_STATUS, strerror(errno));
        return EXIT_FAILURE;
    }

    void *map_base = mmap(NULL, UIO_MAP_SIZE, PROT_READ, MAP_SHARED, fd, 0);
    if (map_base == MAP_FAILED) {
        fprintf(stderr, "Failed to mmap %s: %s\n", DEV_UIO1_STATUS, strerror(errno));
        close(fd);
        return EXIT_FAILURE;
    }

    volatile uint32_t *status_reg = (volatile uint32_t *)map_base;

    printf("Monitoring %s status register via mmap. Press Ctrl+C to stop.\n", DEV_UIO1_STATUS);

    while (keep_running) {
        uint32_t status = *status_reg;
        if (!keep_running) {
            break;
        }

        print_status_line(status);
        sleep_ms(POLL_INTERVAL_MS);
    }

    printf("\nStopped by user (Ctrl+C).\n");
    if (munmap(map_base, UIO_MAP_SIZE) != 0) {
        fprintf(stderr, "Failed to munmap %s: %s\n", DEV_UIO1_STATUS, strerror(errno));
        close(fd);
        return EXIT_FAILURE;
    }
    close(fd);
    return EXIT_SUCCESS;
}