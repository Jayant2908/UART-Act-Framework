#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "uart_driver.h"

#define ACT_FRAME_VERSION "v1.0"
#define ACT_PAYLOAD_MAX   256

/*
 * CRC-8 with polynomial 0x07.
 * This is not meant for security; it only helps detect simple frame corruption.
 */
static uint8_t crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0x00;

    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];

        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x80) {
                crc = (uint8_t)((crc << 1) ^ 0x07);
            } else {
                crc = (uint8_t)(crc << 1);
            }
        }
    }

    return crc;
}

/*
 * Build one simple ACT command frame.
 *
 * Example output:
 *   [ACT:v1.0] SEQ=0 CMD=PING CRC=4E\r\n
 *
 * The payload is first built without CRC. Then CRC is calculated over that
 * payload and appended at the end.
 */
static int build_act_frame(char *out, size_t out_sz,
                           uint32_t seq, const char *cmd)
{
    char payload[ACT_PAYLOAD_MAX];

    int plen = snprintf(payload, sizeof(payload),
                        "[ACT:%s] SEQ=%u CMD=%s",
                        ACT_FRAME_VERSION, seq, cmd);

    if (plen <= 0 || (size_t)plen >= sizeof(payload)) {
        return -1;
    }

    uint8_t crc = crc8((const uint8_t *)payload, (size_t)plen);

    int flen = snprintf(out, out_sz, "%s CRC=%02X\r\n", payload, crc);

    if (flen <= 0 || (size_t)flen >= out_sz) {
        return -1;
    }

    return flen;
}

/*
 * Print received bytes in a hex + ASCII format.
 * This is useful because firmware output may contain non-printable bytes.
 */
static void hexdump(const uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i += 16) {
        printf("  %04zx  ", i);

        for (size_t j = 0; j < 16; j++) {
            if (i + j < len) {
                printf("%02x ", buf[i + j]);
            } else {
                printf("   ");
            }

            if (j == 7) {
                putchar(' ');
            }
        }

        printf(" |");

        for (size_t j = 0; j < 16 && i + j < len; j++) {
            unsigned char ch = buf[i + j];
            putchar(isprint(ch) ? ch : '.');
        }

        printf("|\n");
    }
}

/*
 * Return a monotonic timestamp in microseconds.
 * Used only to show approximate UART send time.
 */
static uint64_t now_us(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }

    return (uint64_t)ts.tv_sec * 1000000ULL +
           (uint64_t)(ts.tv_nsec / 1000);
}

/* Convert CLI data-bit argument into driver enum. */
static int parse_data_bits(const char *s, uart_databits_t *out)
{
    int bits = atoi(s);

    switch (bits) {
        case 5:
            *out = UART_DATABITS_5;
            return 0;
        case 6:
            *out = UART_DATABITS_6;
            return 0;
        case 7:
            *out = UART_DATABITS_7;
            return 0;
        case 8:
            *out = UART_DATABITS_8;
            return 0;
        default:
            return -1;
    }
}

/* Convert CLI stop-bit argument into driver enum. */
static int parse_stop_bits(const char *s, uart_stopbits_t *out)
{
    int bits = atoi(s);

    if (bits == 1) {
        *out = UART_STOPBITS_1;
        return 0;
    }

    if (bits == 2) {
        *out = UART_STOPBITS_2;
        return 0;
    }

    return -1;
}

/* Convert CLI parity argument into driver enum. */
static int parse_parity(const char *s, uart_parity_t *out)
{
    if (strcmp(s, "none") == 0) {
        *out = UART_PARITY_NONE;
        return 0;
    }

    if (strcmp(s, "odd") == 0) {
        *out = UART_PARITY_ODD;
        return 0;
    }

    if (strcmp(s, "even") == 0) {
        *out = UART_PARITY_EVEN;
        return 0;
    }

    return -1;
}

static void print_usage(const char *prog)
{
    printf(
        "Usage: %s [OPTIONS]\n"
        "\n"
        "RISC-V ACT UART validation tool\n"
        "\n"
        "Options:\n"
        "  -d <device>   Serial device          (default: /dev/ttyUSB0)\n"
        "  -b <baud>     Baud rate              (default: 115200)\n"
        "  -D <bits>     Data bits: 5/6/7/8     (default: 8)\n"
        "  -P <parity>   Parity: none/odd/even  (default: none)\n"
        "  -S <bits>     Stop bits: 1/2         (default: 1)\n"
        "  -t <ms>       RX timeout in ms       (default: 2000)\n"
        "  -n <count>    Number of frames       (default: 3)\n"
        "  -c <cmd>      ACT command            (default: PING)\n"
        "  -l            Run loopback test, needs TX connected to RX\n"
        "  -v            Print UART configuration\n"
        "  -h            Show this help\n"
        "\n"
        "Examples:\n"
        "  %s -d /dev/ttyUSB0 -b 115200\n"
        "  %s -d /dev/ttyS0 -b 9600 -D 8 -P none -S 1\n"
        "  %s -d /dev/ttyUSB0 -b 115200 -l\n",
        prog, prog, prog, prog);
}

/*
 * Check whether the received buffer is safe to print directly as text.
 * If it contains binary data, the hex dump is still shown.
 */
static int rx_buffer_is_printable(const uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (!isprint(buf[i]) && buf[i] != '\r' && buf[i] != '\n') {
            return 0;
        }
    }

    return 1;
}

int main(int argc, char *argv[])
{
    const char *device = "/dev/ttyUSB0";
    const char *cmd = "PING";

    uint32_t baud = 115200;
    uint32_t timeout_ms = 2000;

    int n_frames = 3;
    int do_loopback = 0;
    int verbose = 0;

    /*
     * Default UART format is 115200 8N1:
     * 8 data bits, no parity, 1 stop bit, no flow control.
     */
    uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATABITS_8,
        .parity    = UART_PARITY_NONE,
        .stop_bits = UART_STOPBITS_1,
        .flow      = UART_FLOW_NONE,
    };

    int opt;

    /*
     * Parse command-line options.
     * UART format can be changed using -D, -P, and -S.
     */
    while ((opt = getopt(argc, argv, "d:b:D:P:S:t:n:c:lvh")) != -1) {
        switch (opt) {
            case 'd':
                device = optarg;
                break;

            case 'b':
                baud = (uint32_t)strtoul(optarg, NULL, 10);
                break;

            case 'D':
                if (parse_data_bits(optarg, &cfg.data_bits) < 0) {
                    fprintf(stderr, "[!] invalid data bits: %s\n", optarg);
                    return 1;
                }
                break;

            case 'P':
                if (parse_parity(optarg, &cfg.parity) < 0) {
                    fprintf(stderr, "[!] invalid parity: %s\n", optarg);
                    return 1;
                }
                break;

            case 'S':
                if (parse_stop_bits(optarg, &cfg.stop_bits) < 0) {
                    fprintf(stderr, "[!] invalid stop bits: %s\n", optarg);
                    return 1;
                }
                break;

            case 't':
                timeout_ms = (uint32_t)strtoul(optarg, NULL, 10);
                break;

            case 'n':
                n_frames = atoi(optarg);
                break;

            case 'c':
                cmd = optarg;
                break;

            case 'l':
                do_loopback = 1;
                break;

            case 'v':
                verbose = 1;
                break;

            case 'h':
                print_usage(argv[0]);
                return 0;

            default:
                print_usage(argv[0]);
                return 1;
        }
    }

    if (n_frames <= 0) {
        fprintf(stderr, "[!] frame count must be positive\n");
        return 1;
    }

    cfg.baud_rate = baud;

    printf("============================================\n");
    printf("  RISC-V ACT Framework - UART Validation\n");
    printf("============================================\n\n");

    printf("[*] Device    : %s\n", device);
    printf("[*] Baud rate : %u\n", baud);
    printf("[*] Timeout   : %u ms\n", timeout_ms);
    printf("[*] Command   : %s\n\n", cmd);

    /*
     * Open and configure the UART port using the driver.
     * All termios details are handled inside uart_open().
     */
    uart_ctx_t *uart = NULL;
    uart_err_t err = uart_open(device, &cfg, &uart);

    if (err != UART_OK) {
        fprintf(stderr, "[!] uart_open failed: %s\n", uart_strerror(err));
        return 1;
    }

    printf("[+] Port opened successfully\n");

    if (verbose) {
        uart_dump_config(uart);
    }

    /*
     * Loopback mode is for real UART adapter testing.
     * Connect TX to RX before running with -l.
     */
    if (do_loopback) {
        const char *test_vec = "UART-LOOPBACK-ACT-TEST-FRAME-12345\r\n";

        printf("\n[*] Running loopback test. Connect TX to RX.\n");

        err = uart_loopback_test(uart, test_vec, timeout_ms);

        if (err != UART_OK) {
            fprintf(stderr, "[!] loopback test failed: %s\n", uart_strerror(err));
            uart_close(uart);
            return 1;
        }

        uart_close(uart);
        return 0;
    }

    printf("\n-- TX Phase --------------------------------\n");

    char frame[ACT_PAYLOAD_MAX];

    /*
     * Send the selected number of ACT command frames.
     * By default, this sends three PING frames.
     */
    for (int i = 0; i < n_frames; i++) {
        int flen = build_act_frame(frame, sizeof(frame), (uint32_t)i, cmd);

        if (flen <= 0) {
            fprintf(stderr, "[!] frame build failed\n");
            uart_close(uart);
            return 1;
        }

        uint64_t start = now_us();

        err = uart_send(uart, (const uint8_t *)frame, (size_t)flen);

        uint64_t end = now_us();

        if (err != UART_OK) {
            fprintf(stderr, "[!] uart_send failed: %s\n", uart_strerror(err));
            uart_close(uart);
            return 1;
        }

        /*
         * Remove CRLF only for printing.
         * The original full frame was already sent through UART.
         */
        frame[flen - 2] = '\0';

        printf("[TX] %s  (took %llu us)\n",
               frame,
               (unsigned long long)(end - start));
    }

    printf("\n-- RX Phase (timeout=%u ms) ----------------\n", timeout_ms);

    uint8_t rx_buf[4096];
    size_t rx_total = 0;

    /*
     * Keep receiving until timeout or until the buffer is almost full.
     * Timeout is normal here; it simply means the board stopped sending data.
     */
    while (rx_total < sizeof(rx_buf) - 1) {
        size_t got = 0;

        err = uart_recv(uart,
                        rx_buf + rx_total,
                        sizeof(rx_buf) - 1 - rx_total,
                        timeout_ms,
                        &got);

        if (err == UART_ERR_TIMEOUT) {
            printf("[*] RX timeout - no more data\n");
            break;
        }

        if (err != UART_OK) {
            fprintf(stderr, "[!] uart_recv failed: %s\n", uart_strerror(err));
            break;
        }

        if (got == 0) {
            break;
        }

        rx_total += got;

        printf("[RX] Received %zu byte(s), total: %zu\n", got, rx_total);
    }

    if (rx_total > 0) {
        printf("\n-- Received Data Dump ----------------------\n");
        hexdump(rx_buf, rx_total);

        /*
         * If all bytes are printable text, show a clean text view also.
         * Otherwise the hex dump above is the reliable output.
         */
        if (rx_buffer_is_printable(rx_buf, rx_total)) {
            rx_buf[rx_total] = '\0';
            printf("\n-- As Text ---------------------------------\n");
            printf("%s\n", rx_buf);
        }
    } else {
        printf("[*] No data received. Check device, baud rate, or wiring.\n");
    }

    uart_close(uart);

    printf("\n[+] Port closed. Done.\n");
    return 0;
}