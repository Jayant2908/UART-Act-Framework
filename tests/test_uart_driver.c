#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "uart_driver.h"

/*
 * Very small test framework.
 * Each ASSERT only prints pass/fail and updates the counters.
 * No external test library is used, so the tests can run on simple Linux setups.
 */
static int g_passed = 0;
static int g_failed = 0;

#define ASSERT_EQ(label, expected, actual)                          \
    do {                                                            \
        if ((expected) == (actual)) {                               \
            printf("  ✓ %-40s\n", label);                          \
            g_passed++;                                             \
        } else {                                                    \
            printf("  ✗ %-40s  expected=%d  got=%d\n",             \
                   label, (int)(expected), (int)(actual));          \
            g_failed++;                                             \
        }                                                           \
    } while (0)

#define ASSERT_NOT_NULL(label, ptr)                                 \
    do {                                                            \
        if ((ptr) != NULL) {                                        \
            printf("  ✓ %-40s\n", label);                          \
            g_passed++;                                             \
        } else {                                                    \
            printf("  ✗ %-40s  got NULL\n", label);                \
            g_failed++;                                             \
        }                                                           \
    } while (0)

/*
 * openpty() creates a master/slave pseudo-terminal pair.
 *
 * For these tests:
 *   slave side  -> opened by uart_open(), like a real /dev/ttyUSB0
 *   master side -> controlled directly by the test code
 *
 * So, when uart_send() writes to the slave, the test can read it
 * from the master. When the test writes to the master, uart_recv()
 * can receive it from the slave.
 */
typedef struct {
    int master_fd;
    int slave_fd;
    char slave_path[64];
} pty_pair_t;

/*
 * Create a pseudo UART pair and prepare the master side.
 * uart_open() will re-open the slave using slave_path.
 */
static int pty_open(pty_pair_t *p)
{
    struct winsize w = {0};
    int mfd = -1;
    int sfd = -1;

    if (openpty(&mfd, &sfd, p->slave_path, NULL, &w) < 0) {
        perror("openpty");
        return -1;
    }

    p->master_fd = mfd;
    p->slave_fd = sfd;

    /*
     * Put the master side in raw mode too.
     * This avoids line-buffering, echo, and newline conversion during tests.
     */
    struct termios t;

    if (tcgetattr(mfd, &t) == 0) {
        cfmakeraw(&t);
        (void)tcsetattr(mfd, TCSANOW, &t);
    }

    /*
     * The slave fd from openpty() is closed here.
     * The driver should open the slave path by itself, same as a real UART.
     */
    close(sfd);
    p->slave_fd = -1;

    return 0;
}

static void pty_close(pty_pair_t *p)
{
    if (p->master_fd >= 0) {
        close(p->master_fd);
        p->master_fd = -1;
    }
}

/*
 * Helper for injecting bytes into the fake UART.
 * The data written to master_fd becomes available to uart_recv()
 * on the slave side.
 */
static void write_to_master(int fd, const char *data)
{
    size_t len = strlen(data);
    size_t done = 0;

    while (done < len) {
        ssize_t n = write(fd, data + done, len - done);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }

            perror("write");
            return;
        }

        if (n == 0) {
            fprintf(stderr, "write returned 0 bytes\n");
            return;
        }

        done += (size_t)n;
    }
}

static void t01_open_valid(void)
{
    puts("\nT01 - uart_open() with valid config");

    pty_pair_t p;
    if (pty_open(&p)) return;

    uart_ctx_t *ctx = NULL;
    uart_err_t err = uart_open(p.slave_path, NULL, &ctx);

    /*
     * Passing NULL config should use the driver default:
     * 115200 baud, 8 data bits, no parity, 1 stop bit.
     */
    ASSERT_EQ("uart_open returns UART_OK", UART_OK, err);
    ASSERT_NOT_NULL("context handle non-NULL", ctx);

    uart_close(ctx);
    pty_close(&p);
}

static void t02_open_bad_device(void)
{
    puts("\nT02 - uart_open() on non-existent device");

    uart_ctx_t *ctx = NULL;
    uart_err_t err = uart_open("/dev/does_not_exist_xyz", NULL, &ctx);

    /*
     * Invalid device path should fail cleanly and should not allocate
     * a usable UART context.
     */
    ASSERT_EQ("returns UART_ERR_OPEN", UART_ERR_OPEN, err);
    ASSERT_EQ("ctx remains NULL", 1, ctx == NULL);
}

static void t03_open_plain_file(void)
{
    puts("\nT03 - uart_open() on a plain file");

    uart_ctx_t *ctx = NULL;
    uart_err_t err = uart_open("/dev/null", NULL, &ctx);

    /*
     * /dev/null is not a serial terminal.
     * Depending on environment, open may fail early or isatty() may reject it.
     */
    ASSERT_EQ("returns NOT_TTY or OPEN",
              1,
              (err == UART_ERR_NOT_TTY || err == UART_ERR_OPEN));
}

static void t04_send_basic(void)
{
    puts("\nT04 - uart_send() basic write");

    pty_pair_t p;
    if (pty_open(&p)) return;

    uart_ctx_t *ctx = NULL;
    uart_open(p.slave_path, NULL, &ctx);

    /*
     * uart_send() writes to the slave side.
     * The same bytes should appear on the master side.
     */
    const char *msg = "HELLO\r\n";
    uart_err_t err = uart_send(ctx, (const uint8_t *)msg, strlen(msg));

    ASSERT_EQ("uart_send returns UART_OK", UART_OK, err);

    char rx[32] = {0};
    ssize_t n = read(p.master_fd, rx, sizeof(rx) - 1);

    ASSERT_EQ("master received 7 bytes", 7, (int)n);

    uart_close(ctx);
    pty_close(&p);
}

static void t05_recv_happy_path(void)
{
    puts("\nT05 - uart_recv() happy path");

    pty_pair_t p;
    if (pty_open(&p)) return;

    uart_ctx_t *ctx = NULL;
    uart_open(p.slave_path, NULL, &ctx);

    /*
     * Inject data from the master side.
     * uart_recv() should read the same data from the slave side.
     */
    const char *inject = "WORLD";
    write_to_master(p.master_fd, inject);

    /*
     * Small delay gives the pty driver time to move bytes.
     * This keeps the test stable on slower systems or CI.
     */
    usleep(5000);

    uint8_t buf[32] = {0};
    size_t got = 0;

    uart_err_t err = uart_recv(ctx, buf, sizeof(buf), 500, &got);

    ASSERT_EQ("uart_recv returns UART_OK", UART_OK, err);
    ASSERT_EQ("received 5 bytes", 5, (int)got);
    ASSERT_EQ("content matches", 0, memcmp(buf, inject, 5));

    uart_close(ctx);
    pty_close(&p);
}

static void t06_recv_timeout(void)
{
    puts("\nT06 - uart_recv() timeout");

    pty_pair_t p;
    if (pty_open(&p)) return;

    uart_ctx_t *ctx = NULL;
    uart_open(p.slave_path, NULL, &ctx);

    /*
     * No data is injected here.
     * uart_recv() should wait for the timeout and then return UART_ERR_TIMEOUT.
     */
    uint8_t buf[16];
    size_t got = 0;

    uart_err_t err = uart_recv(ctx, buf, sizeof(buf), 100, &got);

    ASSERT_EQ("returns UART_ERR_TIMEOUT", UART_ERR_TIMEOUT, err);
    ASSERT_EQ("received 0 bytes", 0, (int)got);

    uart_close(ctx);
    pty_close(&p);
}

static void t07_send_null_guard(void)
{
    puts("\nT07 - uart_send() NULL guards");

    /*
     * These checks verify that the API rejects invalid input
     * instead of crashing or dereferencing NULL pointers.
     */
    uart_err_t e1 = uart_send(NULL, (const uint8_t *)"x", 1);
    uart_err_t e2 = uart_send((uart_ctx_t *)0x1, NULL, 1);

    ASSERT_EQ("NULL ctx -> UART_ERR_PARAM", UART_ERR_PARAM, e1);
    ASSERT_EQ("NULL buf -> UART_ERR_PARAM", UART_ERR_PARAM, e2);
}

static void t08_recv_null_guard(void)
{
    puts("\nT08 - uart_recv() NULL guard");

    uint8_t buf[8];
    size_t got = 0;

    uart_err_t err = uart_recv(NULL, buf, sizeof(buf), 100, &got);

    ASSERT_EQ("NULL ctx -> UART_ERR_PARAM", UART_ERR_PARAM, err);
}

static void t09_strerror(void)
{
    puts("\nT09 - uart_strerror() coverage");

    /*
     * Only checking that a readable string is returned for known
     * and unknown error codes.
     */
    ASSERT_NOT_NULL("UART_OK",           (void *)uart_strerror(UART_OK));
    ASSERT_NOT_NULL("UART_ERR_OPEN",     (void *)uart_strerror(UART_ERR_OPEN));
    ASSERT_NOT_NULL("UART_ERR_TIMEOUT",  (void *)uart_strerror(UART_ERR_TIMEOUT));
    ASSERT_NOT_NULL("UART_ERR_LOOPBACK", (void *)uart_strerror(UART_ERR_LOOPBACK));
    ASSERT_NOT_NULL("unknown code",      (void *)uart_strerror((uart_err_t)-99));
}

static void t10_flush(void)
{
    puts("\nT10 - uart_flush() both queues");

    pty_pair_t p;
    if (pty_open(&p)) return;

    uart_ctx_t *ctx = NULL;
    uart_open(p.slave_path, NULL, &ctx);

    /*
     * Flush both TX and RX queues.
     * On pseudo-terminals this mainly checks that the driver calls tcflush()
     * and handles the result correctly.
     */
    uart_err_t err = uart_flush(ctx, 1, 1);

    ASSERT_EQ("flush both returns UART_OK", UART_OK, err);

    uart_close(ctx);
    pty_close(&p);
}

static void t11_bad_baud(void)
{
    puts("\nT11 - unsupported baud rate");

    pty_pair_t p;
    if (pty_open(&p)) return;

    /*
     * 99999 is intentionally unsupported by the baud table.
     * uart_open() should reject it before applying termios settings.
     */
    uart_config_t cfg = {
        .baud_rate = 99999,
        .data_bits = UART_DATABITS_8,
        .parity    = UART_PARITY_NONE,
        .stop_bits = UART_STOPBITS_1,
        .flow      = UART_FLOW_NONE,
    };

    uart_ctx_t *ctx = NULL;
    uart_err_t err = uart_open(p.slave_path, &cfg, &ctx);

    ASSERT_EQ("returns UART_ERR_BAUD", UART_ERR_BAUD, err);

    pty_close(&p);
}

static void t12_round_trip(void)
{
    puts("\nT12 - full send/recv round-trip");

    pty_pair_t p;
    if (pty_open(&p)) return;

    uart_ctx_t *ctx = NULL;
    uart_open(p.slave_path, NULL, &ctx);

    const char *tx_data = "[ACT:v1.0] SEQ=0 CMD=PING CRC=AB\r\n";

    /*
     * First send through the driver.
     * The data should appear at the pty master side.
     */
    uart_send(ctx, (const uint8_t *)tx_data, strlen(tx_data));

    /*
     * Read the transmitted bytes from master_fd and immediately write them
     * back. This simulates a board or echo server responding with the same data.
     */
    char echo_buf[128] = {0};
    ssize_t en = read(p.master_fd, echo_buf, sizeof(echo_buf) - 1);

    if (en > 0) {
        size_t done = 0;

        while (done < (size_t)en) {
            ssize_t n = write(p.master_fd, echo_buf + done, (size_t)en - done);

            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }

                perror("write");
                break;
            }

            if (n == 0) {
                fprintf(stderr, "write returned 0 bytes\n");
                break;
            }

            done += (size_t)n;
        }
    }

    usleep(5000);

    /*
     * Now receive through the driver.
     * The final data should match exactly with tx_data.
     */
    uint8_t rx[128] = {0};
    size_t got = 0;

    uart_recv(ctx, rx, sizeof(rx), 500, &got);

    ASSERT_EQ("round-trip length matches", (int)strlen(tx_data), (int)got);
    ASSERT_EQ("round-trip content matches",
              0,
              memcmp(rx, tx_data, strlen(tx_data)));

    uart_close(ctx);
    pty_close(&p);
}

int main(void)
{
    printf("============================================\n");
    printf("  uart_driver Unit Tests\n");
    printf("============================================\n");

    /*
     * Test order goes from basic open/error handling to TX/RX behavior,
     * then flush, bad configuration, and final round-trip verification.
     */
    t01_open_valid();
    t02_open_bad_device();
    t03_open_plain_file();
    t04_send_basic();
    t05_recv_happy_path();
    t06_recv_timeout();
    t07_send_null_guard();
    t08_recv_null_guard();
    t09_strerror();
    t10_flush();
    t11_bad_baud();
    t12_round_trip();

    printf("\n============================================\n");
    printf("  Results: %d passed, %d failed  (total %d)\n",
           g_passed,
           g_failed,
           g_passed + g_failed);
    printf("============================================\n");

    return g_failed ? 1 : 0;
}