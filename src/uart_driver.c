#include "uart_driver.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

/*
 * The actual UART context is kept private in this .c file.
 * Users only see uart_ctx_t as an opaque handle from uart_driver.h.
 */
struct uart_ctx {
    int fd;                     /* Open UART file descriptor */
    struct termios saved_tty;   /* Original terminal settings, restored on close */
    uart_config_t cfg;          /* Copy of active UART configuration */
};

/*
 * termios does not accept normal integer baud values directly.
 * This helper converts values like 115200 into constants like B115200.
 */
static speed_t baud_to_termios(uint32_t baud)
{
    static const struct {
        uint32_t rate;
        speed_t speed;
    } table[] = {
        {      50, B50      }, {      75, B75      }, {     110, B110     },
        {     134, B134     }, {     150, B150     }, {     200, B200     },
        {     300, B300     }, {     600, B600     }, {    1200, B1200    },
        {    1800, B1800    }, {    2400, B2400    }, {    4800, B4800    },
        {    9600, B9600    }, {   19200, B19200   }, {   38400, B38400   },
        {   57600, B57600   }, {  115200, B115200  }, {  230400, B230400  },
        {  460800, B460800  }, {  500000, B500000  }, {  576000, B576000  },
        {  921600, B921600  }, { 1000000, B1000000 }, { 1152000, B1152000 },
        { 1500000, B1500000 }, { 2000000, B2000000 }, { 2500000, B2500000 },
        { 3000000, B3000000 }, { 3500000, B3500000 }, { 4000000, B4000000 },
    };

    size_t count = sizeof(table) / sizeof(table[0]);

    for (size_t i = 0; i < count; i++) {
        if (table[i].rate == baud) {
            return table[i].speed;
        }
    }

    return B0;  /* B0 is used here to mark unsupported baud rate */
}

/*
 * Build the termios configuration from our uart_config_t structure.
 * The caller passes a termios struct that already contains the saved settings.
 */
static uart_err_t build_termios(const uart_config_t *cfg, struct termios *tty)
{
    speed_t speed = baud_to_termios(cfg->baud_rate);

    if (speed == B0) {
        fprintf(stderr, "[uart] unsupported baud rate: %u\n", cfg->baud_rate);
        return UART_ERR_BAUD;
    }

    /*
     * Raw mode disables line editing, echo, newline conversion, and signal
     * handling. This is needed because UART data may be binary or firmware logs.
     */
    cfmakeraw(tty);

    if (cfsetispeed(tty, speed) < 0 || cfsetospeed(tty, speed) < 0) {
        perror("[uart] baud setup");
        return UART_ERR_BAUD;
    }

    /* Configure number of data bits. */
    tty->c_cflag &= ~CSIZE;

    switch (cfg->data_bits) {
        case UART_DATABITS_5:
            tty->c_cflag |= CS5;
            break;
        case UART_DATABITS_6:
            tty->c_cflag |= CS6;
            break;
        case UART_DATABITS_7:
            tty->c_cflag |= CS7;
            break;
        case UART_DATABITS_8:
            tty->c_cflag |= CS8;
            break;
        default:
            return UART_ERR_PARAM;
    }

    /* Configure parity mode. */
    tty->c_cflag &= ~(PARENB | PARODD);
    tty->c_iflag &= ~INPCK;

    switch (cfg->parity) {
        case UART_PARITY_NONE:
            break;

        case UART_PARITY_ODD:
            tty->c_cflag |= (PARENB | PARODD);
            tty->c_iflag |= INPCK;
            break;

        case UART_PARITY_EVEN:
            tty->c_cflag |= PARENB;
            tty->c_iflag |= INPCK;
            break;

        default:
            return UART_ERR_PARAM;
    }

    /* Configure stop bits. */
    if (cfg->stop_bits == UART_STOPBITS_2) {
        tty->c_cflag |= CSTOPB;
    } else if (cfg->stop_bits == UART_STOPBITS_1) {
        tty->c_cflag &= ~CSTOPB;
    } else {
        return UART_ERR_PARAM;
    }

    /* Configure hardware/software flow control. */
    tty->c_cflag &= ~CRTSCTS;
    tty->c_iflag &= ~(IXON | IXOFF | IXANY);

    switch (cfg->flow) {
        case UART_FLOW_NONE:
            break;

        case UART_FLOW_HARDWARE:
            tty->c_cflag |= CRTSCTS;
            break;

        case UART_FLOW_SOFTWARE:
            tty->c_iflag |= (IXON | IXOFF);
            break;

        default:
            return UART_ERR_PARAM;
    }

    /*
     * CREAD enables the receiver.
     * CLOCAL ignores modem-control lines, which is normally wanted for USB-UART.
     */
    tty->c_cflag |= (CREAD | CLOCAL);

    /*
     * VMIN=0 and VTIME=0 make read() return immediately with available bytes.
     * We use select() in uart_recv() to handle timeout cleanly.
     */
    tty->c_cc[VMIN] = 0;
    tty->c_cc[VTIME] = 0;

    return UART_OK;
}

uart_err_t uart_open(const char *device, const uart_config_t *cfg,
                     uart_ctx_t **out_ctx)
{
    if (!device || !out_ctx) {
        return UART_ERR_PARAM;
    }

    /* Default setting: 115200 8N1, no flow control. */
    uart_config_t defaults = {
        .baud_rate = 115200,
        .data_bits = UART_DATABITS_8,
        .parity    = UART_PARITY_NONE,
        .stop_bits = UART_STOPBITS_1,
        .flow      = UART_FLOW_NONE,
    };

    if (!cfg) {
        cfg = &defaults;
    }

    uart_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        perror("[uart] calloc");
        return UART_ERR_OPEN;
    }

    ctx->cfg = *cfg;

    /*
     * O_RDWR     : open for both transmit and receive.
     * O_NOCTTY   : do not make UART the controlling terminal.
     * O_NONBLOCK : avoid blocking during open; cleared after configuration.
     */
    ctx->fd = open(device, O_RDWR | O_NOCTTY | O_NONBLOCK);

    if (ctx->fd < 0) {
        if (errno == EACCES || errno == EPERM) {
            fprintf(stderr,
                    "[uart] permission denied on %s\n"
                    "       try: sudo usermod -aG dialout $USER\n",
                    device);
            free(ctx);
            return UART_ERR_PERM;
        }

        fprintf(stderr, "[uart] open(%s): %s\n", device, strerror(errno));
        free(ctx);
        return UART_ERR_OPEN;
    }

    /* Make sure the opened path is really a terminal/serial device. */
    if (!isatty(ctx->fd)) {
        fprintf(stderr, "[uart] %s is not a TTY device\n", device);
        close(ctx->fd);
        free(ctx);
        return UART_ERR_NOT_TTY;
    }

    /* Save old settings so the port can be restored in uart_close(). */
    if (tcgetattr(ctx->fd, &ctx->saved_tty) < 0) {
        perror("[uart] tcgetattr");
        close(ctx->fd);
        free(ctx);
        return UART_ERR_CONFIG;
    }

    struct termios tty = ctx->saved_tty;
    uart_err_t err = build_termios(cfg, &tty);

    if (err != UART_OK) {
        close(ctx->fd);
        free(ctx);
        return err;
    }

    /* Apply the new UART configuration immediately. */
    if (tcsetattr(ctx->fd, TCSANOW, &tty) < 0) {
        perror("[uart] tcsetattr");
        close(ctx->fd);
        free(ctx);
        return UART_ERR_CONFIG;
    }

    /*
     * After open/config, use blocking file descriptor behavior.
     * Timeout is still controlled by select(), not by blocking forever.
     */
    int flags = fcntl(ctx->fd, F_GETFL, 0);

    if (flags < 0 || fcntl(ctx->fd, F_SETFL, flags & ~O_NONBLOCK) < 0) {
        perror("[uart] fcntl");
        close(ctx->fd);
        free(ctx);
        return UART_ERR_CONFIG;
    }

    /* Clear old bytes that may be left from a previous session. */
    (void)tcflush(ctx->fd, TCIOFLUSH);

    *out_ctx = ctx;
    return UART_OK;
}

uart_err_t uart_send(uart_ctx_t *ctx, const uint8_t *buf, size_t len)
{
    if (!ctx || !buf || len == 0) {
        return UART_ERR_PARAM;
    }

    size_t total = 0;

    /*
     * write() may write fewer bytes than requested.
     * Keep writing until the full buffer is transmitted.
     */
    while (total < len) {
        ssize_t n = write(ctx->fd, buf + total, len - total);

        if (n < 0) {
            if (errno == EINTR) {
                continue;   /* Retry if interrupted by signal */
            }

            fprintf(stderr, "[uart] write: %s\n", strerror(errno));
            return UART_ERR_WRITE;
        }

        if (n == 0) {
            fprintf(stderr, "[uart] write returned 0 bytes\n");
            return UART_ERR_WRITE;
        }

        total += (size_t)n;
    }

    /*
     * Wait until all queued bytes are actually transmitted.
     * This helps command/response firmware tests stay ordered.
     */
    if (tcdrain(ctx->fd) < 0) {
        perror("[uart] tcdrain");
        return UART_ERR_FLUSH;
    }

    return UART_OK;
}

uart_err_t uart_recv(uart_ctx_t *ctx, uint8_t *buf, size_t max_len,
                     uint32_t timeout_ms, size_t *received)
{
    if (!ctx || !buf || max_len == 0) {
        return UART_ERR_PARAM;
    }

    if (received) {
        *received = 0;
    }

    fd_set read_fds;
    FD_ZERO(&read_fds);
    FD_SET(ctx->fd, &read_fds);

    /* Convert timeout from milliseconds to timeval for select(). */
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    /*
     * select() waits until data is available or timeout expires.
     * This avoids blocking forever when the board does not reply.
     */
    int ready = select(ctx->fd + 1, &read_fds, NULL, NULL, &tv);

    if (ready < 0) {
        if (errno == EINTR) {
            return UART_ERR_TIMEOUT;
        }

        perror("[uart] select");
        return UART_ERR_READ;
    }

    if (ready == 0) {
        return UART_ERR_TIMEOUT;
    }

    ssize_t n = read(ctx->fd, buf, max_len);

    if (n < 0) {
        fprintf(stderr, "[uart] read: %s\n", strerror(errno));
        return UART_ERR_READ;
    }

    if (received) {
        *received = (size_t)n;
    }

    return UART_OK;
}

uart_err_t uart_loopback_test(uart_ctx_t *ctx, const char *test_str,
                              uint32_t timeout_ms)
{
    if (!ctx || !test_str) {
        return UART_ERR_PARAM;
    }

    size_t len = strlen(test_str);
    uint8_t *rx_buf = malloc(len + 1);

    if (!rx_buf) {
        return UART_ERR_PARAM;
    }

    /*
     * Remove stale bytes before the test.
     * Otherwise old RX data may be mistaken as loopback response.
     */
    (void)tcflush(ctx->fd, TCIOFLUSH);

    uart_err_t err = uart_send(ctx, (const uint8_t *)test_str, len);

    if (err != UART_OK) {
        free(rx_buf);
        return err;
    }

    size_t total = 0;

    /*
     * Read until we get the same number of bytes that we sent,
     * or until timeout/error stops the receive loop.
     */
    while (total < len) {
        size_t got = 0;

        err = uart_recv(ctx, rx_buf + total, len - total, timeout_ms, &got);

        if (err == UART_ERR_TIMEOUT && total == 0) {
            break;
        }

        if (err != UART_OK && err != UART_ERR_TIMEOUT) {
            break;
        }

        total += got;

        if (got == 0) {
            break;
        }
    }

    /* Loopback passes only if byte count and content both match. */
    if (total != len || memcmp(test_str, rx_buf, len) != 0) {
        fprintf(stderr,
                "[uart] loopback failed: sent %zu bytes, received %zu bytes\n",
                len, total);

        if (total > 0) {
            rx_buf[total] = '\0';
            fprintf(stderr, "TX: \"%s\"\nRX: \"%s\"\n", test_str, rx_buf);
        }

        free(rx_buf);
        return UART_ERR_LOOPBACK;
    }

    printf("[uart] loopback passed: %zu bytes matched\n", len);

    free(rx_buf);
    return UART_OK;
}

uart_err_t uart_flush(uart_ctx_t *ctx, int flush_tx, int flush_rx)
{
    if (!ctx) {
        return UART_ERR_PARAM;
    }

    int queue;

    /*
     * Choose which UART queue to flush.
     * TX = outgoing data, RX = incoming data.
     */
    if (flush_tx && flush_rx) {
        queue = TCIOFLUSH;
    } else if (flush_tx) {
        queue = TCOFLUSH;
    } else if (flush_rx) {
        queue = TCIFLUSH;
    } else {
        return UART_OK;
    }

    if (tcflush(ctx->fd, queue) < 0) {
        perror("[uart] tcflush");
        return UART_ERR_FLUSH;
    }

    return UART_OK;
}

void uart_close(uart_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }

    /*
     * Drain pending TX bytes, restore original terminal settings,
     * then close the file descriptor.
     */
    (void)tcdrain(ctx->fd);
    (void)tcsetattr(ctx->fd, TCSANOW, &ctx->saved_tty);

    close(ctx->fd);
    free(ctx);
}

const char *uart_strerror(uart_err_t err)
{
    switch (err) {
        case UART_OK:
            return "Success";
        case UART_ERR_OPEN:
            return "Failed to open device";
        case UART_ERR_NOT_TTY:
            return "Not a TTY device";
        case UART_ERR_PERM:
            return "Permission denied";
        case UART_ERR_CONFIG:
            return "termios configuration failed";
        case UART_ERR_BAUD:
            return "Unsupported baud rate";
        case UART_ERR_WRITE:
            return "Write failure";
        case UART_ERR_READ:
            return "Read failure";
        case UART_ERR_TIMEOUT:
            return "Receive timeout";
        case UART_ERR_PARAM:
            return "Invalid parameter";
        case UART_ERR_FLUSH:
            return "Flush failure";
        case UART_ERR_LOOPBACK:
            return "Loopback self-test mismatch";
        default:
            return "Unknown error";
    }
}

static const char *parity_to_str(uart_parity_t parity)
{
    switch (parity) {
        case UART_PARITY_NONE:
            return "None";
        case UART_PARITY_ODD:
            return "Odd";
        case UART_PARITY_EVEN:
            return "Even";
        default:
            return "Invalid";
    }
}

static const char *flow_to_str(uart_flow_t flow)
{
    switch (flow) {
        case UART_FLOW_NONE:
            return "None";
        case UART_FLOW_HARDWARE:
            return "Hardware (RTS/CTS)";
        case UART_FLOW_SOFTWARE:
            return "Software (XON/XOFF)";
        default:
            return "Invalid";
    }
}

void uart_dump_config(const uart_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }

    const uart_config_t *c = &ctx->cfg;

    printf("UART Configuration\n");
    printf("  Baud rate : %u\n", c->baud_rate);
    printf("  Data bits : %d\n", (int)c->data_bits);
    printf("  Parity    : %s\n", parity_to_str(c->parity));
    printf("  Stop bits : %d\n", (int)c->stop_bits);
    printf("  Flow ctrl : %s\n", flow_to_str(c->flow));
    printf("  fd        : %d\n", ctx->fd);
}