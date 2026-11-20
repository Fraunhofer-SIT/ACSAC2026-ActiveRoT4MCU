#!/usr/bin/env python3
import argparse
import hashlib
import hmac
import os
import struct
import sys
import time

import serial

# -----------------------------------------------------------------------------

# Configuration

# -----------------------------------------------------------------------------

DEFAULT_PORT = "/dev/ttyACM0"
DEFAULT_BAUD = 115200
SHARED_KEY = b"replace-with-your-32-byte-secret-key"  # must match MCU
CHUNK_SIZE = 256
MAX_RETRIES = 10

# Message types

MSG_CMD_UPDATE   = 0x01
MSG_CMD_ACCEPT   = 0x02
MSG_CMD_REJECT   = 0x03
MSG_CMD_SEND_CYCLES = 0x04
MSG_DATA         = 0x10
MSG_DATA_ACK     = 0x11
MSG_DATA_NACK    = 0x12
MSG_DATA_FINISH  = 0x13
MSG_DATA_DEBUG   = 0x20

# -----------------------------------------------------------------------------

# COBS encoding/decoding (no external dependency)

# -----------------------------------------------------------------------------

def cobs_encode(data: bytes) -> bytes:
    """COBS-encode arbitrary binary data (no delimiter)."""
    out = bytearray()
    code_index = 0
    out.append(0)  # placeholder for first code byte
    code = 1

    for b in data:
        if b != 0:
            out.append(b)
            code += 1
            if code == 0xFF:
                out[code_index] = 0xFF
                code_index = len(out)
                out.append(0)  # placeholder for next code byte
                code = 1
        else:
            out[code_index] = code
            code_index = len(out)
            out.append(0)  # placeholder for next code byte
            code = 1

    out[code_index] = code
    return bytes(out)


def cobs_decode(encoded: bytes) -> bytes:
    """COBS-decode into original binary data."""
    if not encoded:
        raise ValueError("Empty COBS packet")

    out = bytearray()
    idx = 0
    length = len(encoded)

    while idx < length:
        code = encoded[idx]
        if code == 0:
            raise ValueError("Zero byte in COBS data")
        idx += 1

        end = idx + code - 1
        if end > length:
            raise ValueError("COBS decode: code out of range")

        out.extend(encoded[idx:end])
        idx = end

        if code < 0xFF and idx < length:
            out.append(0)

    return bytes(out)

# -----------------------------------------------------------------------------

# HMAC helpers

# -----------------------------------------------------------------------------

def sign_message(msg_type: int, payload: bytes) -> bytes:
    """
    Message format:
        [msg_type:1][payload:N][HMAC:32]
    HMAC is calculated over [msg_type || payload].
    """
    header = bytes([msg_type]) + payload
    mac = hmac.new(SHARED_KEY, header, hashlib.sha256).digest()
    return header + mac


def verify_message(data: bytes, msg_type: int):
    """
    Returns (msg_type, payload) if HMAC is valid, else raises ValueError.
    """
    if len(data) < 32:
        raise ValueError("Message too short to contain HMAC")

    body = bytes([msg_type]) + data[:-32]
    recv_mac = data[-32:]
    calc_mac = hmac.new(SHARED_KEY, body, hashlib.sha256).digest()

    if not hmac.compare_digest(recv_mac, calc_mac):
        raise ValueError("Invalid HMAC")

    payload = data[:-32]
    return payload

# -----------------------------------------------------------------------------

# UART / packet helpers

# -----------------------------------------------------------------------------

def send_packet(ser: serial.Serial, payload: bytes) -> None:
    """
    COBS-encode the payload and send it terminated with 0x00 as a packet delimiter.
    """
    encoded = cobs_encode(payload)
    ser.write(encoded + b"\x00")
    ser.flush()


def recv_packet(ser: serial.Serial, timeout: float = 2.0):
    """
    Receive a single COBS-framed packet (terminated by 0x00).
    Returns decoded payload bytes or None on timeout.
    """
    old_timeout = ser.timeout
    ser.timeout = timeout
    data = ser.read_until(b"\x00")
    ser.timeout = old_timeout

    if not data or data[-1] != 0:
        return None, None

    encoded = data[:-1]
    if not encoded:
        return None, b""

    #print(encoded)
    msg_type = encoded[0]

    try:
        return msg_type, cobs_decode(encoded[1:])
    except ValueError as e:
        print(f"COBS decode error: {e}, reply: {encoded}", file=sys.stderr)
        return None, None

# -----------------------------------------------------------------------------

# Protocol-level functions

# -----------------------------------------------------------------------------

def send_send_cycles_command(ser: serial.Serial):
    print("Sending 'send cycles' command")
    payload = os.urandom(8)
    message = sign_message(MSG_CMD_SEND_CYCLES, payload)
    send_packet(ser, message)


def run(port: str, baud: int):

    print(f"Opening serial port {port} @ {baud} baud...")
    with serial.Serial(port, baud, timeout=10, bytesize=serial.EIGHTBITS,
                       parity=serial.PARITY_NONE, stopbits=serial.STOPBITS_ONE) as ser:
        send_send_cycles_command(ser)

        while(1):
            msg_type, decoded = recv_packet(ser)
            if (msg_type != None):
                if (msg_type == MSG_DATA_FINISH):
                    print("Received last cycle count! Exit.")
                    return
                else:
                    print(decoded)



def main():
    parser = argparse.ArgumentParser(description="Program for requesting cycles from MCU")
    parser.add_argument("--port", default=DEFAULT_PORT, help=f"Serial port (default: {DEFAULT_PORT})")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUD, help=f"Baud rate (default: {DEFAULT_BAUD})")
    args = parser.parse_args()

    try:
        run(args.port, args.baud)
    except Exception as e:
        print(f"Error: {e}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()