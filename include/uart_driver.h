#ifndef UART_DRIVER_H
#define UART_DRIVER_H

#include <stddef.h>
#include <stdint.h>
#include <termios.h>

#define UART_DRIVER_VERSION_MAJOR 1
#define UART_DRIVER_VERSION_MINOR 0
#define UART_DRIVER_VERSION_PATCH 0

/* Driver return codes. All errors are negative. */
typedef enum {
    UART_OK           =  0,   /* Operation completed successfully */
    UART_ERR_OPEN     = -1,   /* Could not open the device path */
    UART_ERR_NOT_TTY  = -2,   /* Opened path is not a serial/TTY device */
    UART_ERR_PERM     = -3,   /* Permission denied while opening device */
    UART_ERR_CONFIG   = -4,   /* termios configuration failed */
    UART_ERR_BAUD     = -5,   /* Unsupported or invalid baud rate */
    UART_ERR_WRITE    = -6,   /* write() failed or wrote incomplete data */
    UART_ERR_READ     = -7,   /* read() or select() failed */
    UART_ERR_TIMEOUT  = -8,   /* No data received before timeout */
    UART_ERR_PARAM    = -9,   /* Invalid argument passed to API */
    UART_ERR_FLUSH    = -10,  /* tcflush() or tcdrain() failed */
    UART_ERR_LOOPBACK = -11,  /* Loopback data did not match */
} uart_err_t;

/* UART parity setting. */
typedef enum {
    UART_PARITY_NONE = 0,     /* No parity bit */
    UART_PARITY_ODD,          /* Odd parity */
    UART_PARITY_EVEN,         /* Even parity */
} uart_parity_t;

/* UART stop bit count. */
typedef enum {
    UART_STOPBITS_1 = 1,      /* One stop bit */
    UART_STOPBITS_2 = 2,      /* Two stop bits */
} uart_stopbits_t;

/* Number of data bits per UART frame. */
typedef enum {
    UART_DATABITS_5 = 5,
    UART_DATABITS_6 = 6,
    UART_DATABITS_7 = 7,
    UART_DATABITS_8 = 8,
} uart_databits_t;

/* UART flow control mode. */
typedef enum {
    UART_FLOW_NONE = 0,       /* No flow control */
    UART_FLOW_HARDWARE,       /* RTS/CTS hardware flow control */
    UART_FLOW_SOFTWARE,       /* XON/XOFF software flow control */
} uart_flow_t;

/* Complete UART configuration used by uart_open(). */
typedef struct {
    uint32_t        baud_rate;   /* Example: 9600, 115200, 921600 */
    uart_databits_t data_bits;   /* Usually 8 */
    uart_parity_t   parity;      /* None, odd, or even */
    uart_stopbits_t stop_bits;   /* Usually 1 */
    uart_flow_t     flow;        /* Usually none */
} uart_config_t;

/* Internal UART state. Definition is kept private in uart_driver.c. */
typedef struct uart_ctx uart_ctx_t;

/*
 * Open and configure a UART device.
 * If cfg is NULL, default config is 115200 8N1 with no flow control.
 */
uart_err_t uart_open(const char *device,
                     const uart_config_t *cfg,
                     uart_ctx_t **ctx);

/* Send len bytes and wait for the transmit queue to drain. */
uart_err_t uart_send(uart_ctx_t *ctx, const uint8_t *buf, size_t len);

/*
 * Receive up to max_len bytes.
 * timeout_ms = 0 makes it a non-blocking poll.
 */
uart_err_t uart_recv(uart_ctx_t *ctx,
                     uint8_t *buf,
                     size_t max_len,
                     uint32_t timeout_ms,
                     size_t *received);

/*
 * Send a test string and check whether the same bytes come back.
 * This needs TX and RX connected together.
 */
uart_err_t uart_loopback_test(uart_ctx_t *ctx,
                              const char *test_str,
                              uint32_t timeout_ms);

/* Flush pending TX/RX data from the driver buffers. */
uart_err_t uart_flush(uart_ctx_t *ctx, int flush_tx, int flush_rx);

/* Restore old terminal settings and close the UART device. */
void uart_close(uart_ctx_t *ctx);

/* Convert driver error code to readable message. */
const char *uart_strerror(uart_err_t err);

/* Print current UART configuration for debugging. */
void uart_dump_config(const uart_ctx_t *ctx);

#endif