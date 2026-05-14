#define _DEFAULT_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>
#include <sys/select.h>

/*
 * This flag is changed from the signal handler when Ctrl+C is pressed.
 * sig_atomic_t is used because it is safe to update inside a signal handler.
 */
static volatile sig_atomic_t g_running = 1;

static void handle_sig(int sig)
{
    (void)sig;
    g_running = 0;
}

/*
 * Open the pseudo-terminal and configure it in raw mode.
 *
 * The echo server is mainly used with socat-created virtual UART pairs.
 * Raw mode is important because we want exact byte-by-byte behavior, without
 * terminal echo, line buffering, or newline conversion.
 */
static int open_raw_pty(const char *path)
{
    int fd = open(path, O_RDWR | O_NOCTTY);

    if (fd < 0) {
        perror("open");
        return -1;
    }

    struct termios tty;

    if (tcgetattr(fd, &tty) < 0) {
        perror("tcgetattr");
        close(fd);
        return -1;
    }

    /*
     * cfmakeraw() disables canonical mode, echo, signal processing,
     * and special character translation. This makes the pty act more
     * like a UART data stream.
     */
    cfmakeraw(&tty);

    /*
     * Set the same baud rate as the demo default.
     * On pseudo-terminals the baud rate is not physically meaningful,
     * but setting it keeps the configuration consistent with real UART use.
     */
    if (cfsetispeed(&tty, B115200) < 0 || cfsetospeed(&tty, B115200) < 0) {
        perror("baud setup");
        close(fd);
        return -1;
    }

    /*
     * VMIN=1 means read() waits for at least one byte after select()
     * says the file descriptor is ready.
     */
    tty.c_cc[VMIN] = 1;
    tty.c_cc[VTIME] = 0;

    if (tcsetattr(fd, TCSANOW, &tty) < 0) {
        perror("tcsetattr");
        close(fd);
        return -1;
    }

    return fd;
}

/*
 * Print received bytes in a readable way.
 * Printable ASCII bytes are shown directly; others are shown as \xNN.
 */
static void print_bytes_as_text(const uint8_t *buf, ssize_t len)
{
    for (ssize_t i = 0; i < len; i++) {
        if (buf[i] >= 0x20 && buf[i] < 0x7f) {
            putchar(buf[i]);
        } else {
            printf("\\x%02x", buf[i]);
        }
    }

    putchar('\n');
}

/*
 * Echo the complete received buffer back to the same pseudo-terminal.
 * write() is called in a loop because it may write only part of the buffer.
 */
static int echo_back(int fd, const uint8_t *buf, ssize_t len)
{
    ssize_t written = 0;

    while (written < len) {
        ssize_t n = write(fd, buf + written, (size_t)(len - written));

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }

            perror("write");
            return -1;
        }

        if (n == 0) {
            fprintf(stderr, "write returned 0 bytes\n");
            return -1;
        }

        written += n;
    }

    return 0;
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <pty_device>\n", argv[0]);
        fprintf(stderr,
                "Example:\n"
                "  socat -d -d pty,raw,echo=0 pty,raw,echo=0\n"
                "  %s /dev/pts/5\n",
                argv[0]);
        return 1;
    }

    /*
     * Allow the server to stop cleanly when Ctrl+C or kill is used.
     * The signal handler only changes a flag; cleanup is done in main.
     */
    signal(SIGINT, handle_sig);
    signal(SIGTERM, handle_sig);

    int fd = open_raw_pty(argv[1]);

    if (fd < 0) {
        return 1;
    }

    printf("[echo-server] Listening on %s (press Ctrl+C to stop)\n", argv[1]);

    uint8_t buf[256];
    uint64_t total_rx = 0;
    uint64_t total_tx = 0;

    while (g_running) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);

        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;

        /*
         * Wait for data from the demo side.
         * A one-second timeout lets the loop check g_running regularly.
         */
        int ready = select(fd + 1, &fds, NULL, NULL, &tv);

        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }

            perror("select");
            break;
        }

        if (ready == 0) {
            continue;
        }

        ssize_t n = read(fd, buf, sizeof(buf));

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }

            perror("read");
            break;
        }

        if (n == 0) {
            break;
        }

        total_rx += (uint64_t)n;

        printf("[echo-server] RX %zd bytes -> ", n);
        print_bytes_as_text(buf, n);

        /*
         * The main purpose of this program:
         * whatever bytes come in are sent back unchanged.
         */
        if (echo_back(fd, buf, n) < 0) {
            break;
        }

        total_tx += (uint64_t)n;
    }

    printf("[echo-server] Totals: RX=%llu TX=%llu bytes\n",
           (unsigned long long)total_rx,
           (unsigned long long)total_tx);

    close(fd);
    return 0;
}