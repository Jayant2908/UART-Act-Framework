#!/usr/bin/env bash

# Software-only UART integration test.
# It creates two connected virtual serial ports using socat:
#
#   uart_demo  <---->  uart_echo_server
#
# This checks the full TX/RX path without needing real UART hardware.

set -euo pipefail

DEMO=./build/uart_demo
ECHO=./build/uart_echo_server

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m'

die()  { echo -e "${RED}[FAIL]${NC} $1" >&2; exit 1; }
info() { echo -e "${YELLOW}[INFO]${NC} $1"; }
pass() { echo -e "${GREEN}[PASS]${NC} $1"; }

# Temporary directory keeps logs separate for each test run.
TMP_DIR=$(mktemp -d)
SOCAT_LOG="$TMP_DIR/socat.log"
ECHO_LOG="$TMP_DIR/echo.log"
DEMO_LOG="$TMP_DIR/demo.log"

SOCAT_PID=""
ECHO_PID=""

cleanup()
{
    # Stop background processes if they are still running.
    if [[ -n "$ECHO_PID" ]]; then
        kill "$ECHO_PID" 2>/dev/null || true
        wait "$ECHO_PID" 2>/dev/null || true
    fi

    if [[ -n "$SOCAT_PID" ]]; then
        kill "$SOCAT_PID" 2>/dev/null || true
        wait "$SOCAT_PID" 2>/dev/null || true
    fi

    rm -rf "$TMP_DIR"
}

trap cleanup EXIT

# Basic dependency and build checks.
command -v socat >/dev/null 2>&1 || die "socat not found. Install it using: sudo apt install socat"
[[ -x "$DEMO" ]] || die "$DEMO not found. Run 'make' first"
[[ -x "$ECHO" ]] || die "$ECHO not found. Run 'make' first"

info "Creating virtual serial port pair with socat..."

# socat prints the generated /dev/pts/X paths to stderr.
socat -d -d pty,raw,echo=0 pty,raw,echo=0 >"$SOCAT_LOG" 2>&1 &
SOCAT_PID=$!

# Give socat time to create and print both pty paths.
sleep 0.4

# Extract the two pty paths from socat output.
PTY_A=$(grep -oE 'PTY is /dev/pts/[0-9]+' "$SOCAT_LOG" | awk 'NR==1 {print $3}')
PTY_B=$(grep -oE 'PTY is /dev/pts/[0-9]+' "$SOCAT_LOG" | awk 'NR==2 {print $3}')

[[ -n "$PTY_A" && -n "$PTY_B" ]] || die "Could not parse pty paths from socat output"

info "pty pair: $PTY_A <--> $PTY_B"

info "Starting echo server on $PTY_B..."

# Echo server acts like the remote UART device.
stdbuf -oL -eL "$ECHO" "$PTY_B" >"$ECHO_LOG" 2>&1 &
ECHO_PID=$!

sleep 0.2

info "Running uart_demo on $PTY_A..."

# Run the demo on the other side of the virtual serial pair.
# It sends ACT frames and should receive the echoed response.
if ! "$DEMO" -d "$PTY_A" -b 115200 -t 1000 -n 2 -v >"$DEMO_LOG" 2>&1; then
    echo ""
    echo "========== uart_demo output =========="
    cat "$DEMO_LOG"
    echo "======================================"
    die "uart_demo exited with an error"
fi

echo ""
echo "========== uart_demo output =========="
cat "$DEMO_LOG"
echo "======================================"
echo ""

echo "========== echo server log ==========="
cat "$ECHO_LOG"
echo "======================================"
echo ""

# Check that the UART port opened successfully.
if grep -q "Port opened successfully" "$DEMO_LOG"; then
    pass "UART port opened"
else
    die "UART port did not open successfully"
fi

# Check that uart_demo reached TX phase.
if grep -q "TX Phase" "$DEMO_LOG"; then
    pass "TX phase executed"
else
    die "TX phase did not execute"
fi

# Check that the echo server received bytes from uart_demo.
if grep -q "RX" "$ECHO_LOG"; then
    pass "Echo server received data"
else
    die "Echo server did not receive data"
fi

# Check that uart_demo also received the echoed bytes back.
if grep -q "Received Data Dump" "$DEMO_LOG" || grep -q "As Text" "$DEMO_LOG"; then
    pass "uart_demo received echoed data"
else
    die "uart_demo did not receive echoed data"
fi

echo ""
pass "Software integration test COMPLETE"