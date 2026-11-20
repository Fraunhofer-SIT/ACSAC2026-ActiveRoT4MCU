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
MSG_DATA         = 0x10
MSG_DATA_ACK     = 0x11
MSG_DATA_NACK    = 0x12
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

def send_update_command(ser: serial.Serial, firmware_size: int):
    """
    Send initial authenticated update command:
        payload: [nonce:8][firmware_size:4 little-endian]
    MCU should respond with MSG_CMD_ACCEPT or MSG_CMD_REJECT, payload: [nonce:8]
    """
    nonce = os.urandom(8)
    payload = nonce + struct.pack("<I", firmware_size)
    message = sign_message(MSG_CMD_UPDATE, payload)

    print("Sending update command...")
    send_packet(ser, message)

    retry = 0
    while (1):
        msg_type, reply = recv_packet(ser, timeout=5.0)
        if reply is None:
            if (retry < 5):
                retry+=1
                continue
            raise TimeoutError("No reply to update command")
        elif msg_type == MSG_DATA_DEBUG:
            # DEBUG package, print it, then continue receiving packages
            print("MSG_DATA_DEBUG: ", reply)
            continue
        else:
            break

    reply_payload = verify_message(reply, msg_type)

    if len(reply_payload) != 8:
        raise ValueError("Invalid reply payload size")

    reply_nonce = reply_payload[:8]
    if reply_nonce != nonce:
        raise ValueError("Nonce mismatch in reply")

    if msg_type == MSG_CMD_ACCEPT:
        print("Update command accepted by MCU.")
        return True
    elif msg_type == MSG_CMD_REJECT:
        print("Update command rejected by MCU.")
        return False
    else:
        raise ValueError(f"Unexpected message type in reply: 0x{msg_type:02X}")


def send_firmware(ser: serial.Serial, firmware_path: str):
    """
    Send firmware in CHUNK_SIZE blocks with stop-and-wait:
        DATA packet payload:
            [seq:4 little-endian][length:2 little-endian][data:length]
    MCU must respond with MSG_DATA_ACK or MSG_DATA_NACK with payload:
            [seq:4 little-endian]
    """
    file_size = os.path.getsize(firmware_path)
    print(f"Sending firmware: {firmware_path} ({file_size} bytes)")

    with open(firmware_path, "rb") as f:
        seq = 0
        total_sent = 0

        while True:
            chunk = f.read(CHUNK_SIZE)
            if not chunk:
                break

            chunk_len = len(chunk)
            payload = struct.pack("<IH", seq, chunk_len) + chunk
            message = sign_message(MSG_DATA, payload)

            for attempt in range(1, MAX_RETRIES + 1):
                print(f"Sending chunk seq={seq}, len={len(message)}, attempt={attempt}, payload size={len(payload)}")
                send_packet(ser, message)
                #print(message)

                received=0
                while(received==0):
                    msg_type, reply = recv_packet(ser, timeout=5.0)
                    if reply is None:
                        print("Timeout waiting for ACK/NACK, retrying...")
                        break
                    elif msg_type == MSG_DATA_DEBUG:
                        # DEBUG package, print it, then continue receiving packages
                        print("MSG_DATA_DEBUG: ", reply)
                        continue
                    else:
                        received=1
                        break

                if (received == 1):
                    # try to decode package
                    try:
                        reply_payload = verify_message(reply, msg_type)
                    except ValueError as e:
                        print(f"Invalid reply (HMAC/format): {e}, retrying...")
                        continue

                    if len(reply_payload) != 4:
                        print("Invalid ACK/NACK payload size, retrying...")
                        continue

                    (reply_seq,) = struct.unpack("<I", reply_payload)

                    if reply_seq != seq:
                        print(f"ACK/NACK seq mismatch (expected {seq}, got {reply_seq}), retrying...")
                        continue

                    if msg_type == MSG_DATA_ACK:
                        total_sent += chunk_len
                        print(f"Chunk seq={seq} ACKed. {total_sent}/{file_size} bytes sent.")
                        seq += 1
                        break
                    elif msg_type == MSG_DATA_NACK:
                        print(f"Chunk seq={seq} NACKed, retrying...")
                        continue
                    else:
                        print(f"Unexpected message type 0x{msg_type:02X}, retrying...")
                        continue
            else:
                raise RuntimeError(f"Failed to send chunk seq={seq} after {MAX_RETRIES} attempts")

    print("Firmware transfer completed.")


def run_update(port: str, baud: int, firmware_path: str):
    firmware_size = os.path.getsize(firmware_path)

    print(f"Opening serial port {port} @ {baud} baud...")
    with serial.Serial(port, baud, timeout=10, bytesize=serial.EIGHTBITS,
                       parity=serial.PARITY_NONE, stopbits=serial.STOPBITS_ONE) as ser:
        accepted = send_update_command(ser, firmware_size)
        if not accepted:
            print("Aborting: MCU rejected update command.")
            return

        send_firmware(ser, firmware_path)
        print("Update process finished.")
        return


def main():
    parser = argparse.ArgumentParser(description="Simple UART-based firmware update server (COBS + HMAC-SHA256)")
    parser.add_argument("firmware", help="Path to firmware binary file")
    parser.add_argument("--port", default=DEFAULT_PORT, help=f"Serial port (default: {DEFAULT_PORT})")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUD, help=f"Baud rate (default: {DEFAULT_BAUD})")
    args = parser.parse_args()

    if not os.path.isfile(args.firmware):
        print(f"Firmware file not found: {args.firmware}", file=sys.stderr)
        sys.exit(1)

    try:
        run_update(args.port, args.baud, args.firmware)
    except Exception as e:
        print(f"Error: {e}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()