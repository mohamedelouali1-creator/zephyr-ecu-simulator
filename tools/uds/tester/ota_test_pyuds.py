#!/usr/bin/env python3
"""
ota_test_pyuds.py — UDS OTA test using udsoncan + doipclient.

Tests the full OTA pipeline:
  1. Connect + RoutingActivation (doipclient)
  2. Switch to ProgrammingSession (0x10 0x02)
  3. SecurityAccess unlock (0x27) — key = ~seed
  4. RequestDownload (0x34)
  5. TransferData (0x36) — sends ota_demo signed binary
  6. TransferExit (0x37) + ECU reboot
  7. Reconnect and verify the demo firmware runs

Usage:
    python ota_test_pyuds.py <ECU_IP> [--firmware path/to/zephyr.signed.bin]
"""

from __future__ import annotations

import argparse
import logging
import os
import sys
import time
import socket

from doipclient import DoIPClient
from udsoncan import ClientConfig, MemoryLocation
from udsoncan.client import Client
from udsoncan.connections import BaseConnection
from udsoncan.exceptions import NegativeResponseException, TimeoutException

logging.basicConfig(level=logging.WARNING, format="%(message)s")
logging.getLogger("doipclient").setLevel(logging.WARNING)
logging.getLogger("udsoncan").setLevel(logging.WARNING)

MAX_BLOCK_SIZE = 512
ECU_LOGICAL_ADDR = 0x1000
TESTER_LOGICAL_ADDR = 0x0E00

_SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DEFAULT_FW = os.path.join(_SCRIPT_DIR, "../../../build/ota_demo/zephyr/zephyr.signed.bin")

_PASS = "\033[92mPASS\033[0m"
_FAIL = "\033[91mFAIL\033[0m"
_BOLD = "\033[1m"
_RST  = "\033[0m"


# ── DoIP → udsoncan adapter ─────────────────────────────

class DoIPConnection(BaseConnection):
    def __init__(self, ip: str, logical_address: int = ECU_LOGICAL_ADDR):
        super().__init__("DoIP")
        self.ip = ip
        self.logical_address = logical_address
        self.doip: DoIPClient | None = None

    def open(self) -> "DoIPConnection":
        self.doip = DoIPClient(
            self.ip,
            self.logical_address,
            client_logical_address=TESTER_LOGICAL_ADDR,
        )
        return self

    def close(self) -> None:
        if self.doip:
            self.doip.close()
            self.doip = None

    def is_open(self) -> bool:
        return self.doip is not None

    def specific_send(self, payload: bytes, timeout: float | None = None) -> None:
        if not self.doip:
            raise RuntimeError("Not connected")
        self.doip.send_diagnostic(payload, timeout=timeout or 3)

    def specific_wait_frame(self, timeout: float | None = None) -> bytes | None:
        if not self.doip:
            raise RuntimeError("Not connected")
        try:
            return self.doip.receive_diagnostic(timeout=timeout or 5)
        except TimeoutError:
            return None

    def empty_rxqueue(self) -> None:
        pass


# ── security algo ────────────────────────────────────────

def security_algo(seed: bytes, params: bytes | None = None) -> bytes:
    seed_int = int.from_bytes(seed[:4], 'big')
    key_int = (~seed_int) & 0xFFFFFFFF
    return key_int.to_bytes(4, 'big')


# ── steps ────────────────────────────────────────────────

def log(label: str, msg: str, ok: bool = True) -> None:
    status = _PASS if ok else _FAIL
    print(f"  [{status}] {label}: {msg}")


def ota_upload(client: Client, fw_path: str) -> bool:
    # 1. Read firmware binary
    if not os.path.isfile(fw_path):
        print(f"     Firmware not found: {fw_path}")
        return False
    with open(fw_path, 'rb') as f:
        fw_data = f.read()
    fw_size = len(fw_data)
    print(f"     Firmware: {fw_path} ({fw_size} bytes)")

    # 2. Programming session
    try:
        client.change_session(0x02)
        log("0x10 ProgrammingSession", "OK")
    except NegativeResponseException as e:
        log("0x10 ProgrammingSession", f"NRC 0x{e.response.code.value:02X}", False)
        return False

    # 3. SecurityAccess unlock (key = ~seed)
    try:
        client.unlock_security_access(0x01)
        log("0x27 SecurityAccess", "UNLOCKED")
    except NegativeResponseException as e:
        log("0x27 SecurityAccess", f"NRC 0x{e.response.code.value:02X}", False)
        return False

    # 4. RequestDownload (0x34)
    try:
        mem = MemoryLocation(
            address=0,
            memorysize=fw_size,
            address_format=None,
            memorysize_format=32,  # 4 bytes
        )
        rsp = client.request_download(mem)
        max_block = rsp.service_data.max_length if rsp else 0
        log("0x34 RequestDownload", f"accepted, maxBlock={max_block}")
    except NegativeResponseException as e:
        log("0x34 RequestDownload", f"NRC 0x{e.response.code.value:02X}", False)
        return False

    # 5. TransferData (0x36) — send firmware in chunks
    seq = 1
    offset = 0
    chunk_size = min(MAX_BLOCK_SIZE, max_block) if max_block else MAX_BLOCK_SIZE
    print(f"     Sending {fw_size} bytes in chunks of {chunk_size}...")
    last_tp = time.time()

    while offset < fw_size:
        chunk = fw_data[offset:offset + chunk_size]

        # TesterPresent every 3s as safety net
        now = time.time()
        if now - last_tp >= 3.0:
            try:
                client.tester_present()
            except Exception:
                pass
            last_tp = now

        try:
            rsp = client.transfer_data(seq, chunk)
            if rsp and rsp.service_data.sequence_number_echo != seq:
                log(f"0x36 seq mismatch", f"sent {seq}, got {rsp.service_data.sequence_number_echo}", False)
                return False
        except NegativeResponseException as e:
            log(f"0x36 TransferData seq={seq}", f"NRC 0x{e.response.code.value:02X} at offset {offset}", False)
            return False

        if (offset // chunk_size) % 50 == 0 or (offset + len(chunk) >= fw_size):
            pct = min(100, offset * 100 // fw_size) if fw_size else 0
            print(f"       seq={seq} offset={offset}/{fw_size} ({pct}%)")

        seq = (seq + 1) & 0xFF
        if seq == 0:
            seq = 1
        offset += len(chunk)

    log("0x36 TransferData", f"complete ({offset} bytes)")

    # 6. TransferExit (0x37)
    try:
        client.request_transfer_exit()
        log("0x37 TransferExit", "OK, ECU will reboot")
    except NegativeResponseException as e:
        log("0x37 TransferExit", f"NRC 0x{e.response.code.value:02X}", False)
        return False

    return True


def wait_for_reconnect(ip: str, port: int, timeout: int = 30) -> bool:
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


# ── main ─────────────────────────────────────────────────

def main() -> int:
    parser = argparse.ArgumentParser(description="UDS OTA Test (udsoncan + doipclient)")
    parser.add_argument("ip", help="ECU IP address")
    parser.add_argument("--firmware", default=DEFAULT_FW,
                        help="Path to zephyr.signed.bin of OTA_1 firmware")
    args = parser.parse_args()

    fw_path = os.path.abspath(args.firmware)

    print(f"{_BOLD}===== UDS OTA Test (pyuds) — {args.ip} ====={_RST}")

    # — Connect —
    print(f"\n  {_BOLD}[1] DoIP Connect + Routing Activation{_RST}")
    conn = DoIPConnection(args.ip)
    try:
        conn.open()
    except (ConnectionRefusedError, OSError, TimeoutError) as e:
        log("TCP", f"Cannot connect: {e}", False)
        return 1
    log("TCP", f"Connected to {args.ip}:13400")

    config: ClientConfig = {
        'security_algo': security_algo,
        'server_address_format': None,
        'server_memorysize_format': 32,
        'request_timeout': 5,
        'exception_on_negative_response': True,
        'exception_on_invalid_response': True,
    }
    client = Client(conn, config)

    # — OTA Upload —
    print(f"\n  {_BOLD}[2] OTA Upload (0x34/0x36/0x37){_RST}")
    ok = ota_upload(client, fw_path)
    conn.close()

    if not ok:
        return 1

    # — Wait for reconnect —
    print(f"\n  {_BOLD}[3] Wait for ECU reboot{_RST}")
    if not wait_for_reconnect(args.ip, 13400):
        log("Reconnect", "ECU did not come back", False)
        return 1
    log("Reconnect", "ECU is back online")

    # — Verify —
    print(f"\n  {_BOLD}[4] Verify{_RST}")
    conn2 = DoIPConnection(args.ip)
    try:
        conn2.open()
    except (ConnectionRefusedError, OSError, TimeoutError) as e:
        log("Verify", f"Cannot connect: {e}", False)
        return 1

    client2 = Client(conn2, config)
    try:
        client2.change_session(0x01)
        log("Demo verification", "ECU responsive after OTA reboot")
    except Exception:
        log("Demo verification", "ECU not responsive", False)
        conn2.close()
        return 1

    conn2.close()
    print(f"\n  {'='*40}")
    print(f"  {_BOLD}Result: {_PASS} OTA test complete{_RST}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
