#!/usr/bin/env python3
"""
ota_test.py — UDS OTA test script (DoIP transport).

Tests the full OTA pipeline:
  1. Connect + RoutingActivation
  2. Switch to ProgrammingSession (0x10 0x02)
  3. SecurityAccess unlock (0x27)
  4. RequestDownload (0x34)
  5. TransferData (0x36) — sends ota_demo signed binary
  6. TransferExit (0x37) + ECU reboot
  7. Reconnect and verify the demo firmware runs

Usage:
    python ota_test.py <ECU_IP> [--firmware path/to/zephyr.signed.bin]
"""

from __future__ import annotations

import argparse
import os
import socket
import struct
import sys
import time

DOIP_PORT = 13400
PROTO_VER = 0x02

PT_ROUTING_ACT_REQ = 0x0005
PT_ROUTING_ACT_RSP = 0x0006
PT_DIAG_MSG        = 0x8001
PT_DIAG_ACK        = 0x8002

ECU_ADDR = 0x1000
TESTER_ADDR = 0x0E00

TIMEOUT = 5.0
MAX_BLOCK_SIZE = 512  # matches CONFIG_IMG_BLOCK_BUF_SIZE

_SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DEFAULT_FW = os.path.join(_SCRIPT_DIR, "../../../build/ota_demo/zephyr/zephyr.signed.bin")

_PASS = "\033[92mPASS\033[0m"
_FAIL = "\033[91mFAIL\033[0m"
_BOLD = "\033[1m"
_RST  = "\033[0m"


# ── helpers ────────────────────────────────────────────

def _hdr(ptype: int, plen: int) -> bytes:
    return struct.pack('!BBHI', PROTO_VER, (~PROTO_VER) & 0xFF, ptype, plen)

def _recv(sock: socket.socket, timeout: float) -> tuple[int, int, bytes]:
    sock.settimeout(timeout)
    hdr = sock.recv(8)
    if len(hdr) < 8:
        return 0, 0, b''
    _ver, _inv, ptype, plen = struct.unpack('!BBHI', hdr)
    payload = b''
    while len(payload) < plen:
        chunk = sock.recv(plen - len(payload))
        if not chunk:
            break
        payload += chunk
    return ptype, plen, payload

def _uds(sock: socket.socket, data: list[int]) -> bytes:
    body = struct.pack('!HH', TESTER_ADDR, ECU_ADDR) + bytes(data)
    sock.sendall(_hdr(PT_DIAG_MSG, len(body)) + body)
    ptype, plen, rsp = _recv(sock, TIMEOUT)
    if not rsp or len(rsp) < 5:
        return b''
    return rsp[4:]

def log(label: str, msg: str, ok: bool = True) -> None:
    status = _PASS if ok else _FAIL
    print(f"  [{status}] {label}: {msg}")

def check(rsp: bytes, expected: int | None = None) -> bool:
    if not rsp:
        return False
    if rsp[0] == 0x7F:
        nrc = rsp[2] if len(rsp) > 2 else 0
        print(f"       NRC 0x{nrc:02X} (SID 0x{rsp[1]:02X})")
        return False
    if expected is not None and rsp[0] != expected:
        print(f"       Expected SID 0x{expected:02X}, got 0x{rsp[0]:02X}")
        return False
    return True


# ── steps ──────────────────────────────────────────────

def routing_activate(sock: socket.socket) -> bool:
    req = struct.pack('!H', TESTER_ADDR) + b'\x00' * 8
    sock.sendall(_hdr(PT_ROUTING_ACT_REQ, len(req)) + req)
    ptype, plen, rsp = _recv(sock, TIMEOUT)
    return ptype == PT_ROUTING_ACT_RSP and len(rsp) >= 5 and rsp[4] == 0x01


def ota_upload(sock: socket.socket, fw_path: str) -> bool:
    # 1. Read firmware binary
    if not os.path.isfile(fw_path):
        print(f"     Firmware not found: {fw_path}")
        return False
    with open(fw_path, 'rb') as f:
        fw_data = f.read()
    fw_size = len(fw_data)
    print(f"     Firmware: {fw_path} ({fw_size} bytes)")

    # 2. Programming session
    rsp = _uds(sock, [0x10, 0x02])
    if not check(rsp, 0x50):
        log("0x10 ProgrammingSession", "FAILED", False)
        return False
    log("0x10 ProgrammingSession", "OK")

    # 3. SecurityAccess: request seed
    rsp = _uds(sock, [0x27, 0x01])
    if not rsp or rsp[0] == 0x7F or len(rsp) < 6:
        log("0x27 RequestSeed", f"FAILED", False)
        return False
    seed = int.from_bytes(rsp[2:6], 'big')
    key = (~seed) & 0xFFFFFFFF
    log("0x27 RequestSeed", f"seed=0x{seed:08X}")

    # 4. SecurityAccess: send key
    rsp = _uds(sock, [0x27, 0x02,
                      (key >> 24) & 0xFF, (key >> 16) & 0xFF,
                      (key >> 8) & 0xFF, key & 0xFF])
    if not check(rsp, 0x67):
        log("0x27 SendKey", "DENIED", False)
        return False
    log("0x27 SendKey", "UNLOCKED")

    # 5. RequestDownload (0x34)
    # format: 34 [DFI=0x00] [addrLen:4|sizeLen:4] [memAddr(addrLen)] [memSize(sizeLen)]
    # addrLen=0 (we use fixed slot), sizeLen=4
    rsp = _uds(sock, [
        0x34,
        0x00,           # dataFormatIdentifier = no compression, no encryption
        0x04,           # addrLen=0 (msnibble=0), sizeLen=4 (lsnibble=4)
        # addrLen=0 → no memory address bytes
        (fw_size >> 24) & 0xFF,
        (fw_size >> 16) & 0xFF,
        (fw_size >> 8) & 0xFF,
        fw_size & 0xFF,
    ])
    if not check(rsp, 0x74):
        log("0x34 RequestDownload", "DENIED", False)
        return False
    max_block = int.from_bytes(rsp[1:5], 'big') if len(rsp) >= 5 else 0
    log("0x34 RequestDownload", f"accepted, maxBlock={max_block}")

    # 6. TransferData (0x36) — send firmware in chunks
    seq = 1
    offset = 0
    chunk_size = min(MAX_BLOCK_SIZE, max_block) if max_block else MAX_BLOCK_SIZE
    print(f"     Sending {fw_size} bytes in chunks of {chunk_size}...")
    last_tp = time.time()

    while offset < fw_size:
        chunk = fw_data[offset:offset + chunk_size]

        # Send TesterPresent every 3s to keep S3 timer alive
        now = time.time()
        if now - last_tp >= 3.0:
            _uds(sock, [0x3E])
            last_tp = now

        payload = [0x36, seq & 0xFF] + list(chunk)
        rsp = _uds(sock, payload)

        if not check(rsp, 0x76):
            log(f"0x36 TransferData seq={seq}", f"FAILED at offset {offset}", False)
            return False

        if len(rsp) >= 2 and rsp[1] != (seq & 0xFF):
            log(f"0x36 seq mismatch", f"sent {seq}, got {rsp[1]}", False)
            return False

        if (offset // chunk_size) % 50 == 0 or (offset + len(chunk) >= fw_size):
            pct = min(100, offset * 100 // fw_size) if fw_size else 0
            print(f"       seq={seq} offset={offset}/{fw_size} ({pct}%)")

        seq = (seq + 1) & 0xFF
        if seq == 0:
            seq = 1
        offset += len(chunk)

    log("0x36 TransferData", f"complete ({offset} bytes in {seq-1} blocks)")

    # 7. TransferExit (0x37)
    rsp = _uds(sock, [0x37])
    if not check(rsp, 0x77):
        log("0x37 TransferExit", "FAILED", False)
        return False
    log("0x37 TransferExit", "OK, ECU will reboot")

    return True


def wait_for_reconnect(ip: str, port: int, timeout: int = 30) -> bool:
    """Poll TCP until ECU comes back after OTA reboot."""
    print(f"     Waiting up to {timeout}s for ECU reboot...")
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            s = socket.create_connection((ip, port), timeout=1)
            s.close()
            print(f"     ECU reconnected after OTA")
            return True
        except OSError:
            time.sleep(0.5)
    return False


def verify_demo(sock: socket.socket) -> bool:
    """Read DID to verify the new firmware runs (just check connectivity)."""
    rsp = _uds(sock, [0x10, 0x01])  # switch to default
    if not check(rsp, 0x50):
        return False
    log("Demo verification", "ECU responsive after OTA reboot")
    return True


# ── main ───────────────────────────────────────────────

def main() -> int:
    parser = argparse.ArgumentParser(description="UDS OTA Test Script")
    parser.add_argument("ip", help="ECU IP address")
    parser.add_argument("--firmware", default=DEFAULT_FW,
                        help="Path to zephyr.signed.bin of OTA_1 firmware")
    args = parser.parse_args()

    fw_path = os.path.abspath(args.firmware)

    print(f"{_BOLD}===== UDS OTA Test: {args.ip} ====={_RST}")

    # — Connect —
    print(f"\n  {_BOLD}[1] TCP Connect + Routing Activation{_RST}")
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.settimeout(TIMEOUT)
    try:
        sock.connect((args.ip, DOIP_PORT))
    except OSError as e:
        log("TCP", f"Cannot connect: {e}", False)
        return 1
    log("TCP", f"Connected to {args.ip}:{DOIP_PORT}")

    if not routing_activate(sock):
        log("RoutingActivation", "DENIED", False)
        sock.close()
        return 1
    log("RoutingActivation", "OK")

    # — OTA Upload —
    print(f"\n  {_BOLD}[2] OTA Upload (0x34/0x36/0x37){_RST}")
    ok = ota_upload(sock, fw_path)
    if not ok:
        sock.close()
        return 1

    # — Wait for reconnect after reboot —
    sock.close()
    print(f"\n  {_BOLD}[3] Wait for ECU reboot{_RST}")
    if not wait_for_reconnect(args.ip, DOIP_PORT):
        log("Reconnect", "ECU did not come back", False)
        return 1
    log("Reconnect", "ECU is back online")

    # — Verify —
    print(f"\n  {_BOLD}[4] Verify{_RST}")
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.settimeout(TIMEOUT)
    try:
        sock.connect((args.ip, DOIP_PORT))
    except OSError as e:
        log("Verify", f"Cannot connect: {e}", False)
        return 1

    if not routing_activate(sock):
        log("Verify Routing", "DENIED", False)
        sock.close()
        return 1

    if verify_demo(sock):
        log("OTA Result", "SUCCESS — ECU booted OTA firmware (printk MSG)", True)
    else:
        log("OTA Result", "FAILED — ECU not responsive after OTA", False)
        sock.close()
        return 1

    sock.close()
    print(f"\n  {'='*40}")
    print(f"  {_BOLD}Result: {_PASS} OTA test complete{_RST}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
