#!/usr/bin/env python3
"""
uds_tester.py — Standalone DoIP/UDS connectivity tester (raw TCP, no doipclient).

Usage:
    python uds_tester.py <ECU_IP>
    python uds_tester.py <ECU_IP> --verbose

Tests:
  1. TCP connection to port 13400
  2. DoIP Routing Activation
  3. UDS Session Control (0x10 -> Extended)
  4. UDS Security Access (0x27 seed/key)
  5. ReadDataByIdentifier (0x22) for all DIDs
  6. ReadDTCInformation (0x19)
  7. TesterPresent (0x3E)
  8. Network ping (ICMP) if available
"""

from __future__ import annotations

import argparse
import socket
import struct
import subprocess
import sys
import time

DOIP_PORT = 13400
PROTO_VER = 0x02

PT_ROUTING_ACT_REQ = 0x0005
PT_ROUTING_ACT_RSP = 0x0006
PT_DIAG_MSG        = 0x8001
PT_DIAG_ACK        = 0x8002

ECU_LOGICAL_ADDR = 0x1000
TESTER_ADDR = 0x0E00

DEFAULT_TIMEOUT = 3.0

DID_ENGINE_RPM      = 0x2001
DID_COOLANT_TEMP    = 0x2002
DID_VEHICLE_SPEED   = 0x2003
DID_DRIVE_MODE      = 0x2004
DID_UDS_SESSION     = 0x2005
DID_SECURITY_STATUS = 0x2006
DID_OIL_PRESSURE    = 0x2007
DID_FUEL_LEVEL      = 0x2008

_DID_NAMES = {
    0x2001: "Engine RPM",
    0x2002: "Coolant Temp",
    0x2003: "Vehicle Speed",
    0x2004: "Drive Mode",
    0x2005: "UDS Session",
    0x2006: "Security Status",
    0x2007: "Oil Pressure",
    0x2008: "Fuel Level",
}

_PASS = "\033[92mPASS\033[0m"
_FAIL = "\033[91mFAIL\033[0m"
_SKIP = "\033[93mSKIP\033[0m"
_BOLD = "\033[1m"
_RST = "\033[0m"


def _build_header(ptype: int, plen: int) -> bytes:
    return struct.pack('!BBHI', PROTO_VER, (~PROTO_VER) & 0xFF, ptype, plen)


def _recv_doip(sock: socket.socket, timeout: float) -> tuple[int, int, bytes]:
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


def _send_uds(sock: socket.socket, uds_data: list[int],
              sa: int = TESTER_ADDR, ta: int = ECU_LOGICAL_ADDR) -> bytes:
    payload = struct.pack('!HH', sa, ta) + bytes(uds_data)
    sock.sendall(_build_header(PT_DIAG_MSG, len(payload)) + payload)
    ptype, plen, rsp = _recv_doip(sock, DEFAULT_TIMEOUT)
    if not rsp or len(rsp) < 5:
        return b''
    if ptype == 0x0000:
        return b''
    return rsp[4:]


def log(label: str, message: str, ok: bool = True) -> None:
    status = _PASS if ok else _FAIL
    print(f"  [{status}] {label}: {message}")


def fmt_uds(data: bytes) -> str:
    return " ".join(f"{b:02X}" for b in data)


def parse_uds_response(rsp: bytes) -> str:
    if not rsp:
        return "(empty)"
    if rsp[0] == 0x7F:
        nrc = rsp[2] if len(rsp) > 2 else 0
        return f"NEGATIVE: SID=0x{rsp[1]:02X} NRC=0x{nrc:02X}"
    return f"POSITIVE: SID=0x{rsp[0]:02X} [{fmt_uds(rsp)}]"


def test_ping(ip: str) -> bool:
    try:
        result = subprocess.run(
            ["ping", "-c", "1", "-W", "2", ip],
            capture_output=True, text=True, timeout=5,
        )
        return result.returncode == 0
    except Exception:
        return False


def test_tcp_connect(ip: str, port: int, timeout: float = 3.0) -> bool:
    try:
        s = socket.create_connection((ip, port), timeout=timeout)
        s.close()
        return True
    except OSError:
        return False


def test_routing_activation(sock: socket.socket, verbose: bool = False) -> bool:
    req = struct.pack('!H', TESTER_ADDR) + b'\x00' * 8
    sock.sendall(_build_header(PT_ROUTING_ACT_REQ, len(req)) + req)
    ptype, plen, rsp = _recv_doip(sock, DEFAULT_TIMEOUT)
    if ptype == PT_ROUTING_ACT_RSP and len(rsp) >= 5:
        result = rsp[4]
        if verbose:
            sa, ta = struct.unpack_from('!HH', rsp, 0)
            print(f"     SA=0x{sa:04X} TA=0x{ta:04X} result=0x{result:02X}")
        return result == 0x01
    if verbose:
        print(f"     Unexpected pt=0x{ptype:04X} rsp={rsp.hex()}")
    return False


def test_uds(sock: socket.socket, data: list[int],
             expected_sid: int | None = None, verbose: bool = False) -> bool:
    try:
        rsp = _send_uds(sock, data)
    except Exception as exc:
        if verbose:
            print(f"     Exception: {exc}")
        return False

    if not rsp:
        if verbose:
            print(f"     Empty response")
        return False

    if rsp[0] == 0x7F:
        if verbose:
            nrc = rsp[2] if len(rsp) > 2 else 0
            print(f"     NRC 0x{nrc:02X}")
        return False

    if expected_sid is not None and rsp[0] != expected_sid:
        if verbose:
            print(f"     Expected SID 0x{expected_sid:02X}, got 0x{rsp[0]:02X}")
        return False

    return True


def test_read_all_dids(sock: socket.socket, verbose: bool = False) -> dict[int, bytes]:
    results = {}
    for did in _DID_NAMES:
        try:
            rsp = _send_uds(sock, [0x22, did >> 8, did & 0xFF])
        except Exception:
            continue
        if rsp and len(rsp) > 3 and rsp[0] != 0x7F:
            results[did] = rsp[3:]
    return results


def main() -> int:
    parser = argparse.ArgumentParser(description="DoIP/UDS Connectivity Tester")
    parser.add_argument("ecus", nargs="+", help="ECU IP address(es)")
    parser.add_argument("-v", "--verbose", action="store_true", help="Verbose output")
    args = parser.parse_args()

    for ip in args.ecus:
        print(f"\n{_BOLD}===== ECU Connectivity Test: {ip} ====={_RST}")
        all_ok = True

        # -- Step 1: ICMP ping -------------------------------------------
        print(f"\n  {_BOLD}[1/8] Network ping{_RST}")
        ok = test_ping(ip)
        log("ICMP", f"Host {ip} {'reachable' if ok else 'unreachable'}", ok)
        all_ok &= ok

        # -- Step 2: TCP connect -----------------------------------------
        print(f"\n  {_BOLD}[2/8] TCP connect ({ip}:{DOIP_PORT}){_RST}")
        ok = test_tcp_connect(ip, DOIP_PORT)
        log("TCP", f"Port {DOIP_PORT} {'open' if ok else 'closed/filtered'}", ok)
        all_ok &= ok

        if not ok:
            print(f"\n  {_SKIP} Skipping UDS tests - TCP connection failed")
            continue

        # -- Step 3: DoIP Routing Activation ------------------------------
        print(f"\n  {_BOLD}[3/8] DoIP Routing Activation{_RST}")
        sock: socket.socket | None = None
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.settimeout(DEFAULT_TIMEOUT)
            sock.connect((ip, DOIP_PORT))
            ok = test_routing_activation(sock, verbose=args.verbose)
            if ok:
                log("DoIP", f"Routing Activated (SA=0x{TESTER_ADDR:04X}, TA=0x{ECU_LOGICAL_ADDR:04X})", True)
            else:
                log("DoIP", "Routing Activation DENIED", False)
                all_ok = False
                sock.close()
                sock = None
                continue
        except Exception as exc:
            ok = False
            log("DoIP", f"Routing Activation failed: {exc}", False)
            all_ok = False
            if sock:
                sock.close()
                sock = None
            continue

        # -- Step 4: UDS Session Control (0x10 -> Extended) -------------
        print(f"\n  {_BOLD}[4/8] UDS Session Control (0x10){_RST}")
        ok = test_uds(sock, [0x10, 0x03], expected_sid=0x50, verbose=args.verbose)
        log("0x10", f"Switch to Extended session {'OK' if ok else 'FAILED'}", ok)
        all_ok &= ok

        # -- Step 5: UDS Security Access (0x27) -------------------------
        print(f"\n  {_BOLD}[5/8] UDS Security Access (0x27){_RST}")
        try:
            seed_rsp = _send_uds(sock, [0x27, 0x01])
            if seed_rsp and len(seed_rsp) >= 6 and seed_rsp[0] != 0x7F:
                seed = int.from_bytes(seed_rsp[2:6], 'big')
                key = (~seed) & 0xFFFFFFFF
                key_rsp = _send_uds(sock, [
                    0x27, 0x02,
                    (key >> 24) & 0xFF, (key >> 16) & 0xFF,
                    (key >> 8) & 0xFF, key & 0xFF,
                ])
                ok = key_rsp and len(key_rsp) >= 2 and key_rsp[0] != 0x7F
                if args.verbose:
                    print(f"     Seed=0x{seed:08X} Key=0x{key:08X} -> {'UNLOCKED' if ok else 'DENIED'}")
                log("0x27", f"Security access {'UNLOCKED' if ok else 'DENIED'}", ok)
            else:
                ok = False
                log("0x27", f"Seed request failed: {parse_uds_response(seed_rsp)}", False)
        except Exception as exc:
            ok = False
            log("0x27", f"Exception: {exc}", False)
        all_ok &= ok

        # -- Step 6: ReadDataByIdentifier (0x22) ------------------------
        print(f"\n  {_BOLD}[6/8] ReadDataByIdentifier (0x22){_RST}")
        dids = test_read_all_dids(sock, verbose=args.verbose)
        for did in _DID_NAMES:
            if did in dids:
                data = dids[did]
                if len(data) == 2:
                    val = (data[0] << 8) | data[1]
                elif len(data) == 4:
                    val = struct.unpack('>f', data)[0]
                else:
                    val = data[0] if data else 0
                log(f"0x{did:04X}", f"{_DID_NAMES[did]} = {val}", True)
            else:
                log(f"0x{did:04X}", f"{_DID_NAMES[did]} = (no response)", False)
                all_ok = False

        # -- Step 7: ReadDTCInformation (0x19 0x0A) ---------------------
        print(f"\n  {_BOLD}[7/8] ReadDTCInformation (0x19){_RST}")
        try:
            dtc_rsp = _send_uds(sock, [0x19, 0x0A])
            if dtc_rsp and dtc_rsp[0] != 0x7F and len(dtc_rsp) >= 7:
                count = (dtc_rsp[3] << 24) | (dtc_rsp[4] << 16) | (dtc_rsp[5] << 8) | dtc_rsp[6]
                log("0x19", f"Supported DTCs: {count}", True)
                if args.verbose and count > 0:
                    off = 7
                    for i in range(count):
                        if off + 4 > len(dtc_rsp):
                            break
                        code = (dtc_rsp[off] << 16) | (dtc_rsp[off+1] << 8) | dtc_rsp[off+2]
                        st = dtc_rsp[off+3]
                        print(f"     [{i+1}] 0x{code:06X} status=0x{st:02X}")
                        off += 4
            else:
                log("0x19", f"Unexpected response", False)
                all_ok = False
        except Exception as exc:
            log("0x19", f"Exception: {exc}", False)
            all_ok = False

        # -- Step 8: TesterPresent (0x3E) --------------------------------
        print(f"\n  {_BOLD}[8/8] TesterPresent (0x3E){_RST}")
        ok = test_uds(sock, [0x3E, 0x00], verbose=args.verbose)
        log("0x3E", f"TesterPresent {'OK' if ok else 'FAILED'}", ok)
        all_ok &= ok

        # -- Cleanup ------------------------------------------------------
        if sock is not None:
            try:
                sock.close()
            except Exception:
                pass

        # -- Summary ------------------------------------------------------
        print(f"\n  {'='*40}")
        if all_ok:
            print(f"  {_BOLD}Result: {_PASS} All tests passed{_RST}")
            print(f"  ECU {ip} is fully reachable via DoIP/UDS")
        else:
            print(f"  {_BOLD}Result: {_FAIL} Some tests failed{_RST}")

    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
