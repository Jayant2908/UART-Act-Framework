# RISC-V ACT Framework — UART M-Mode Firmware Validation Tool

A UART interface driver and validation tool built on the POSIX `termios` API. It is designed for Linux-based RISC-V hardware bring-up, M-Mode firmware log capture, and ACT-style command/response testing.

The project can be tested without physical hardware using pseudo-terminals, and it can also run against real UART devices such as `/dev/ttyUSB0`, `/dev/ttyACM0`, or `/dev/ttyS0` when hardware is available.

---

## Features

| Capability | Details |
|---|---|
| Full `termios` configuration | Baud rate, data bits, parity, stop bits, flow control |
| Timeout-based RX | `select()`-driven receive timeout |
| TX with drain sync | `tcdrain()` waits until queued bytes are transmitted |
| ACT test frame format | CRC-8 protected frames with sequence numbers |
| Custom ACT command | Send commands like `PING`, `STATUS`, or `RESET` using `-c` |
| Optional loopback mode | Available for users with TX→RX UART loopback hardware |
| Hex + ASCII dump | Prints received data in a readable debug format |
| Graceful error handling | Typed driver error codes with readable strings |
| Virtual serial testing | Full software-only test using `socat` pty pairs |
| Unit tests | `openpty()`-based tests, no hardware required |
| Cross-compile ready | Supports `make CC=riscv64-linux-gnu-gcc` |

---

## Repository Layout

```text
uart_framework/
├── include/
│   └── uart_driver.h          # Public UART API, config types, and error codes
├── src/
│   ├── uart_driver.c          # Core UART driver using termios
│   ├── main.c                 # CLI demo for ACT frame TX/RX and optional loopback
│   └── uart_echo_server.c     # Virtual echo server for no-hardware testing
├── tests/
│   └── test_uart_driver.c     # Unit tests using openpty() pty pairs
├── scripts/
│   └── run_software_test.sh   # Full integration test using socat
├── Makefile
├── README.md
└── LICENSE
```

---

## Requirements

On Ubuntu/Debian:

```bash
sudo apt update
sudo apt install build-essential socat
```

Notes:

- `socat` is required for the software integration test.
- Unit tests use `openpty()` and are linked with `-lutil`.
- For real UART hardware, the user may need access to the `dialout` group.

---

## Quick Start

### 1. Build

```bash
make
```

Expected output binaries:

```text
build/uart_demo
build/uart_echo_server
```

Clean build files:

```bash
make clean
```

---

### 2. Run Unit Tests

```bash
make test
```

Expected final result:

```text
Results: 24 passed, 0 failed  (total 24)
```

These tests use pseudo-terminal pairs created with `openpty()`, so no physical UART hardware is required.

---

### 3. Run Software Integration Test

```bash
make software-test
```

or directly:

```bash
./scripts/run_software_test.sh
```

This creates two connected virtual serial ports using `socat`.

The test flow is:

```text
uart_demo  <---->  uart_echo_server
```

`uart_demo` sends ACT frames, `uart_echo_server` receives them, and the same bytes are echoed back.

Expected final line:

```text
[PASS] Software integration test COMPLETE
```

---

## Basic Usage

```bash
./build/uart_demo -d /dev/ttyUSB0 -b 115200
```

Verbose mode:

```bash
./build/uart_demo -d /dev/ttyUSB0 -b 115200 -v
```

Longer timeout:

```bash
./build/uart_demo -d /dev/ttyUSB0 -b 115200 -t 5000
```

Send more frames:

```bash
./build/uart_demo -d /dev/ttyUSB0 -b 115200 -n 5
```

Send a custom ACT command:

```bash
./build/uart_demo -d /dev/ttyUSB0 -b 115200 -c STATUS
```

Use explicit UART format:

```bash
./build/uart_demo -d /dev/ttyUSB0 -b 115200 -D 8 -P none -S 1
```

---

## Command-Line Options

```text
Usage: uart_demo [OPTIONS]

RISC-V ACT UART validation tool

Options:
  -d <device>   Serial device           (default: /dev/ttyUSB0)
  -b <baud>     Baud rate               (default: 115200)
  -D <bits>     Data bits: 5/6/7/8      (default: 8)
  -P <parity>   Parity: none/odd/even   (default: none)
  -S <bits>     Stop bits: 1/2          (default: 1)
  -t <ms>       RX timeout in ms        (default: 2000)
  -n <count>    Number of frames        (default: 3)
  -c <cmd>      ACT command             (default: PING)
  -l            Optional loopback mode, needs TX connected to RX
  -v            Print UART configuration
  -h            Show help
```

---

## Manual Two-Terminal Software Test

This test does the same idea as `make software-test`, but manually.

### Terminal 1 — create virtual UART pair

```bash
socat -d -d pty,raw,echo=0 pty,raw,echo=0
```

`socat` prints something like:

```text
PTY is /dev/pts/3
PTY is /dev/pts/4
```

Keep this terminal open.

### Terminal 2 — start echo server

```bash
./build/uart_echo_server /dev/pts/4
```

### Terminal 3 — run demo

```bash
./build/uart_demo -d /dev/pts/3 -b 115200 -t 1000 -n 3 -v
```

The ACT frames should be echoed back and printed in hex + ASCII format.

---

## Usage on Real Hardware

### Find the UART device

After connecting the USB-UART adapter or board, run:

```bash
ls /dev/ttyUSB* /dev/ttyACM* /dev/ttyS*
dmesg | tail -20
```

Common device names are:

```text
/dev/ttyUSB0
/dev/ttyACM0
/dev/ttyS0
```

### Fix permission issue if needed

If opening the UART fails with permission denied:

```bash
sudo usermod -aG dialout $USER
```

Then log out and log back in.

Check:

```bash
groups | grep dialout
```

### Real board connection

For a real RISC-V board UART test:

```text
USB-UART TXD  ->  Board RX
USB-UART RXD  ->  Board TX
USB-UART GND  ->  Board GND
```

Then run:

```bash
./build/uart_demo -d /dev/ttyUSB0 -b 115200 -t 2000 -n 3 -v
```

If the firmware replies, the response is printed as a hex dump and also as text if it is printable.

If no data is received, check:

- correct serial device path
- baud rate match
- TX/RX wiring
- common ground
- board UART pin configuration
- whether the firmware actually replies to the command

---

## WSL2 Note

If running inside WSL2 on Windows, `/dev/ttyUSB0` may not appear automatically.

Attach the USB-UART adapter to WSL using `usbipd-win`.

PowerShell as Administrator:

```powershell
usbipd list
usbipd bind --busid <BUSID>
usbipd attach --wsl --busid <BUSID>
```

Then inside WSL:

```bash
ls /dev/ttyUSB* /dev/ttyACM*
```

Use whichever device appears.

If no UART device is available in WSL, hardware UART testing can be skipped. The software unit tests and `socat` integration test still validate the main UART code path without hardware.

---

## ACT Frame Format

The tool sends simple ACT-style frames:

```text
[ACT:v1.0] SEQ=<n> CMD=<cmd> CRC=<crc8>\r\n
```

Example:

```text
[ACT:v1.0] SEQ=0 CMD=PING CRC=4E
```

| Field | Description |
|---|---|
| `ACT:v1.0` | Protocol identifier and version |
| `SEQ` | Frame sequence number |
| `CMD` | Command string, for example `PING` or `STATUS` |
| `CRC` | CRC-8 checksum over the payload before the CRC field |

The CRC is used as a simple integrity check. It is not a security mechanism.

---

## Design Decisions

### Why `O_NOCTTY` at open?

It prevents the UART from becoming the process's controlling terminal. This avoids unexpected terminal behavior when running over SSH, in scripts, or in CI.

### Why open with `O_NONBLOCK` and then clear it?

`O_NONBLOCK` avoids blocking during `open()`, which can happen on some serial devices if modem-control lines are not asserted. After configuration, the flag is cleared and `select()` is used for receive timeout control.

### Why use `select()` for RX?

`select()` lets the program wait for incoming UART data with a timeout. This prevents the program from hanging forever if the firmware does not reply.

### Why call `tcdrain()` after write?

`tcdrain()` waits until queued bytes are transmitted by the UART driver. This keeps command/response timing cleaner during firmware validation.

### Why use `cfmakeraw()`?

Raw mode disables echo, line editing, newline conversion, and terminal signal processing. This is needed so firmware logs and binary data pass through unchanged.

### Why save and restore `termios` settings?

The driver restores the original serial port settings in `uart_close()`. This keeps the port from being left in a modified state after tests.

---

## Cross-Compilation for RISC-V

Install a RISC-V Linux toolchain:

```bash
sudo apt install gcc-riscv64-linux-gnu
```

Build using the cross-compiler:

```bash
make CC=riscv64-linux-gnu-gcc
```

Copy to the board:

```bash
scp build/uart_demo root@192.168.1.100:/usr/local/bin/
```

---

## Supported Baud Rates

```text
50, 75, 110, 134, 150, 200, 300, 600,
1200, 1800, 2400, 4800, 9600, 19200,
38400, 57600, 115200, 230400, 460800,
500000, 576000, 921600, 1000000, 1152000,
1500000, 2000000, 2500000, 3000000,
3500000, 4000000
```

---

## Error Reference

| Code | Meaning | Common Fix |
|---|---|---|
| `UART_ERR_OPEN` | Device could not be opened | Check cable and device path |
| `UART_ERR_NOT_TTY` | Path is not a serial/TTY device | Use `/dev/ttyUSBx`, `/dev/ttyACMx`, or `/dev/ttySx` |
| `UART_ERR_PERM` | Permission denied | Add user to `dialout` group |
| `UART_ERR_CONFIG` | `termios` configuration failed | Check device and OS support |
| `UART_ERR_BAUD` | Unsupported baud rate | Use a supported baud rate |
| `UART_ERR_WRITE` | Write failed | Check device disconnect or cable issue |
| `UART_ERR_READ` | Read failed | Check device state |
| `UART_ERR_TIMEOUT` | No data received before timeout | Check firmware reply, baud rate, and wiring |
| `UART_ERR_PARAM` | Invalid API argument | Check function arguments |
| `UART_ERR_FLUSH` | Flush or drain failed | Check serial device state |
| `UART_ERR_LOOPBACK` | Optional loopback data did not match | Check TX→RX jumper if running loopback mode |

---

## Install

```bash
sudo make install
```

This installs:

```text
/usr/local/bin/uart_demo
```

---

## License

MIT — see `LICENSE`.