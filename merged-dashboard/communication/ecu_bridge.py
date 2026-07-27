from __future__ import annotations

import socket
import struct
import threading
import time
from collections.abc import Callable
from dataclasses import dataclass

DOIP_PORT = 13400
PROTO_VER = 0x02

PT_ROUTING_ACT_REQ = 0x0005
PT_ROUTING_ACT_RSP = 0x0006
PT_DIAG_MSG        = 0x8001
PT_DIAG_ACK        = 0x8002

ECU_LOGICAL_ADDR = 0x1000
TESTER_ADDR = 0x0E00

DEFAULT_TIMEOUT = 3.0

_DEBUG = False

_log_callback: Callable[[str], None] | None = None


def set_log_callback(cb: Callable[[str], None] | None) -> None:
    global _log_callback
    _log_callback = cb


def _dbg(msg: str) -> None:
    if not _DEBUG:
        return
    t = time.time()
    ts = f"{time.strftime('%H:%M:%S', time.localtime(t))}.{int((t - int(t)) * 1000):03d}"
    line = f"[{ts}] [DoIP] {msg}"
    print(line)
    if _log_callback:
        _log_callback(line)


def doip_discover(timeout: float = 2.0) -> str | None:
    """Send DoIP Vehicle Identification Request (0x0001) via UDP broadcast
    on port 13400, return the IP address of the first ECU that responds
    with a Vehicle Announcement (0x0004), or None if no response."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.settimeout(timeout)
    req = _build_header(0x0001, 0)
    try:
        sock.sendto(req, ('255.255.255.255', DOIP_PORT))
        data, addr = sock.recvfrom(1024)
        if len(data) >= 8:
            _, _, ptype, _ = struct.unpack('!BBHI', data[:8])
            if ptype == 0x0004:
                _dbg(f"Discovered ECU at {addr[0]}")
                return addr[0]
        _dbg(f"Unexpected response type 0x{ptype:04X} from {addr[0]}")
    except socket.timeout:
        _dbg("Discovery: no ECU responded")
    except OSError as exc:
        _dbg(f"Discovery error: {exc}")
    finally:
        sock.close()
    return None


def _build_header(ptype: int, plen: int) -> bytes:
    return struct.pack('!BBHI', PROTO_VER, (~PROTO_VER) & 0xFF, ptype, plen)


def _recv_doip(sock: socket.socket, timeout: float) -> tuple[int, int, bytes]:
    sock.settimeout(timeout)
    hdr = b''
    while len(hdr) < 8:
        chunk = sock.recv(8 - len(hdr))
        if not chunk:
            _dbg(f"_recv_doip: connection closed while reading header (got {len(hdr)}/8 bytes)")
            return 0, 0, b''
        hdr += chunk
    ver, inv, ptype, plen = struct.unpack('!BBHI', hdr)
    if ver != PROTO_VER or inv != ((~PROTO_VER) & 0xFF):
        _dbg(f"WARN: header version mismatch ver=0x{ver:02X} inv=0x{inv:02X}")
    _dbg(f"RX header: pt=0x{ptype:04X} plen={plen}")
    payload = b''
    while len(payload) < plen:
        chunk = sock.recv(plen - len(payload))
        if not chunk:
            _dbg(f"_recv_doip: connection closed while reading payload (got {len(payload)}/{plen} bytes)")
            break
        payload += chunk
    hex_str = " ".join(f"{b:02X}" for b in payload[:64])
    _dbg(f"RX payload [{len(payload)}]: {hex_str}{'...' if len(payload) > 64 else ''}")
    return ptype, plen, payload


def _doip_send_uds(sock: socket.socket, uds_data: bytes,
                   sa: int = TESTER_ADDR, ta: int = ECU_LOGICAL_ADDR) -> bytes:
    payload = struct.pack('!HH', sa, ta) + uds_data
    sock.sendall(_build_header(PT_DIAG_MSG, len(payload)) + payload)
    ptype, plen, rsp = _recv_doip(sock, DEFAULT_TIMEOUT)
    if not rsp:
        raise ECUBridgeError("empty DoIP response")
    PT_GENERIC_NACK = 0x0000
    if ptype == PT_GENERIC_NACK:
        nack = rsp[0] if rsp else 0xFF
        raise ECUBridgeError(f"Generic DoIP NACK 0x{nack:02X}")
    if len(rsp) < 5:
        raise ECUBridgeError(f"DoIP response too short ({len(rsp)} bytes)")
    uds_rsp = rsp[4:]
    if not uds_rsp:
        raise ECUBridgeError("empty UDS response in DoIP payload")
    if uds_rsp[0] == 0x7F:
        nrc = uds_rsp[2] if len(uds_rsp) > 2 else 0
        sid = uds_rsp[1]
        raise ECUBridgeError(f"NRC 0x{nrc:02X} for SID 0x{sid:02X}")
    return uds_rsp


DID_ENGINE_RPM      = 0x2001
DID_COOLANT_TEMP    = 0x2002
DID_VEHICLE_SPEED   = 0x2003
DID_DRIVE_MODE      = 0x2004
DID_UDS_SESSION     = 0x2005
DID_SECURITY_STATUS = 0x2006
DID_OIL_PRESSURE    = 0x2007
DID_FUEL_LEVEL      = 0x2008
DID_GEAR            = 0x2009
DID_DTC_STATUS      = 0x200A
DID_VIN             = 0xF190
DID_MAC             = 0xF1A0
DID_ECU_VERSION     = 0xF1C0
DID_CPU_LOAD        = 0x2014

_DID_ALL = [
    ("RPM",       DID_ENGINE_RPM,     2,   "uint16"),
    ("TEMP",      DID_COOLANT_TEMP,   4,   "float"),
    ("SPEED",     DID_VEHICLE_SPEED,  4,   "float"),
    ("MODE",      DID_DRIVE_MODE,     1,   "uint8"),
    ("SESSION",   DID_UDS_SESSION,    1,   "uint8"),
    ("SECURITY",  DID_SECURITY_STATUS, 1,  "uint8"),
    ("OIL_PRESS", DID_OIL_PRESSURE,   4,   "float"),
    ("FUEL",      DID_FUEL_LEVEL,     1,   "uint8"),
    ("GEAR",      DID_GEAR,           1,   "uint8"),
    ("VIN",       DID_VIN,            17,  "string"),
    ("VERSION",   DID_ECU_VERSION,    8,   "string"),
]


class ECUBridgeError(Exception):
    pass


@dataclass
class ECUResponse:
    ok: bool
    data: str = ""
    error: str = ""

    def fields(self) -> dict:
        result = {}
        if not self.data:
            return result
        for token in self.data.split():
            if "=" in token:
                key, _, value = token.partition("=")
                result[key] = value
        return result


class ECUBridge:

    def __init__(self, host: str, port: int = DOIP_PORT, timeout: float = DEFAULT_TIMEOUT):
        self.host = host
        self.port = port
        self.timeout = timeout
        self._sock: socket.socket | None = None
        self._lock = threading.Lock()
        _dbg(f"ECUBridge created: {host}:{port}")

    @property
    def is_connected(self) -> bool:
        return self._sock is not None

    def connect(self) -> None:
        self.disconnect()
        _dbg(f"Connecting to {self.host}:{self.port} ...")
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.settimeout(self.timeout)
            sock.connect((self.host, self.port))
        except Exception as exc:
            _dbg(f"TCP connect failed: {exc}")
            raise ECUBridgeError(f"TCP connect failed: {exc}") from exc

        _dbg(f"TCP connected to {self.host}:{self.port}")
        _dbg("Sending Routing Activation ...")
        try:
            req = struct.pack('!H', TESTER_ADDR) + b'\x00' * 8
            sock.sendall(_build_header(PT_ROUTING_ACT_REQ, len(req)) + req)
            ptype, plen, rsp = _recv_doip(sock, self.timeout)
            if ptype == PT_ROUTING_ACT_RSP and len(rsp) >= 5:
                rsp_sa, rsp_ta, result = struct.unpack_from('!HHB', rsp, 0)
                _dbg(f"Routing Activation: SA=0x{rsp_sa:04X} TA=0x{rsp_ta:04X} result=0x{result:02X}")
                if result != 0x01:
                    sock.close()
                    raise ECUBridgeError(f"Routing denied (result=0x{result:02X})")
            else:
                sock.close()
                raise ECUBridgeError(f"Unexpected routing response: pt=0x{ptype:04X}")
        except ECUBridgeError:
            sock.close()
            raise
        except Exception as exc:
            sock.close()
            raise ECUBridgeError(f"Routing Activation failed: {exc}") from exc

        self._sock = sock
        _dbg(f"Connected + Routing Activated (SA=0x{TESTER_ADDR:04X}, TA=0x{ECU_LOGICAL_ADDR:04X})")

    def disconnect(self) -> None:
        if self._sock is not None:
            _dbg("Disconnecting")
            try:
                self._sock.close()
                _dbg("Disconnected")
            except Exception as exc:
                _dbg(f"Disconnect error: {exc}")
            self._sock = None

    def _send_uds(self, uds_data: bytes | list[int]) -> bytes:
        if isinstance(uds_data, list):
            uds_data = bytes(uds_data)
        uds_hex = " ".join(f"{b:02X}" for b in uds_data)
        _dbg(f"TX: [{len(uds_data)}] {uds_hex}")
        with self._lock:
            if self._sock is None:
                _dbg("TX skipped: not connected")
                raise ECUBridgeError("not connected")
            try:
                rsp = _doip_send_uds(self._sock, uds_data)
            except ECUBridgeError:
                raise
            except Exception as exc:
                _dbg(f"TX failed: {exc}")
                self.disconnect()
                raise ECUBridgeError(f"send failed: {exc}") from exc
            rsp_hex = " ".join(f"{b:02X}" for b in rsp)
            _dbg(f"RX: [{len(rsp)}] {rsp_hex}")
            return rsp

    # -- High-level wrappers ---------------------------------------------

    def read_all(self) -> ECUResponse:
        _dbg("read_all: reading 8 DIDs ...")
        fields = {}
        ok_count = 0
        for name, did, _length, ftype in _DID_ALL:
            try:
                uds_rsp = self._send_uds([0x22, did >> 8, did & 0xFF])
            except ECUBridgeError as exc:
                _dbg(f"  DID 0x{did:04X} ({name}) failed: {exc}")
                continue
            if len(uds_rsp) < 3:
                _dbg(f"  DID 0x{did:04X} ({name}) short response")
                continue
            data = uds_rsp[3:]
            if ftype == "uint16" and len(data) >= 2:
                val = (data[0] << 8) | data[1]
                fields[name] = str(val)
                _dbg(f"  DID 0x{did:04X} ({name}) = {val}")
            elif ftype == "uint8" and len(data) >= 1:
                fields[name] = str(data[0])
                _dbg(f"  DID 0x{did:04X} ({name}) = {data[0]}")
            elif ftype == "float" and len(data) >= 4:
                val = struct.unpack('>f', data[:4])[0]
                fields[name] = f"{val:.1f}"
                _dbg(f"  DID 0x{did:04X} ({name}) = {val:.1f}")
            elif ftype == "string" and len(data) > 0:
                val = data.decode("ascii", errors="replace").strip("\x00")
                fields[name] = val
                _dbg(f"  DID 0x{did:04X} ({name}) = {val}")
            else:
                fields[name] = data.hex()
                _dbg(f"  DID 0x{did:04X} ({name}) = raw {data.hex()}")
            ok_count += 1

        _dbg(f"read_all: {ok_count}/{len(_DID_ALL)} DIDs read successfully")

        fields.setdefault("RPM", "0")
        fields.setdefault("TEMP", "0")
        fields.setdefault("SPEED", "0")
        fields.setdefault("MODE", "0")
        fields.setdefault("SESSION", "1")
        fields.setdefault("SECURITY", "0")
        fields.setdefault("OIL_PRESS", "0")
        fields.setdefault("FUEL", "0")
        fields.setdefault("GEAR", "0")
        fields.setdefault("THROTTLE", "0")
        fields.setdefault("BRAKE", "0")
        fields.setdefault("VIN", "")
        fields.setdefault("VERSION", "")

        data_str = " ".join(f"{k}={v}" for k, v in fields.items())
        _dbg(f"read_all result: {data_str}")
        return ECUResponse(ok=True, data=data_str)

    def read_dtc(self) -> ECUResponse:
        _dbg("read_dtc: reading DTCs ...")
        try:
            uds_rsp = self._send_uds([0x19, 0x02, 0x2F])
        except ECUBridgeError as exc:
            _dbg(f"read_dtc 0x19 0x02 failed ({exc}), trying 0x19 0x0A ...")
            try:
                uds_rsp = self._send_uds([0x19, 0x0A])
            except ECUBridgeError as exc2:
                _dbg(f"read_dtc 0x19 0x0A also failed: {exc2}")
                return ECUResponse(ok=False, error=str(exc2))

        if uds_rsp[0] == 0x59 and uds_rsp[1] == 0x02:
            count = uds_rsp[3]
            _dbg(f"read_dtc: {count} DTC(s) by mask")
            tokens = []
            off = 4
            for i in range(count):
                if off + 4 > len(uds_rsp):
                    break
                code = (uds_rsp[off] << 16) | (uds_rsp[off+1] << 8) | uds_rsp[off+2]
                status = uds_rsp[off+3]
                tokens.append(f"DTC=0x{code:06X} STATUS=0x{status:02X}")
                _dbg(f"  [{i+1}] 0x{code:06X} status=0x{status:02X}")
                off += 4
            return ECUResponse(ok=True, data=" ".join(tokens))

        if uds_rsp[0] == 0x59 and uds_rsp[1] == 0x0A:
            count = ((uds_rsp[3] << 24) | (uds_rsp[4] << 16) |
                     (uds_rsp[5] << 8) | uds_rsp[6])
            _dbg(f"read_dtc: {count} supported DTC(s)")
            tokens = []
            off = 7
            for i in range(count):
                if off + 4 > len(uds_rsp):
                    break
                code = (uds_rsp[off] << 16) | (uds_rsp[off+1] << 8) | uds_rsp[off+2]
                status = uds_rsp[off+3]
                tokens.append(f"DTC=0x{code:06X} STATUS=0x{status:02X}")
                _dbg(f"  [{i+1}] 0x{code:06X} status=0x{status:02X}")
                off += 4
            return ECUResponse(ok=True, data=" ".join(tokens))

        _dbg("read_dtc: unexpected response format")
        return ECUResponse(ok=True, data="")

    def read_did(self, did: str) -> ECUResponse:
        _dbg(f"read_did: 0x{did}")
        try:
            d = int(did, 16) & 0xFFFF
        except ValueError:
            _dbg(f"read_did: invalid DID format '{did}'")
            return ECUResponse(ok=False, error="invalid DID")
        try:
            uds_rsp = self._send_uds([0x22, d >> 8, d & 0xFF])
        except ECUBridgeError as exc:
            _dbg(f"read_did 0x{d:04X} failed: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        result = uds_rsp[3:].hex()
        _dbg(f"read_did 0x{d:04X} = {result}")
        return ECUResponse(ok=True, data=result)

    def read_cpu_usage(self, did: int = DID_CPU_LOAD) -> ECUResponse:
        try:
            uds_rsp = self._send_uds([0x22, did >> 8, did & 0xFF])
        except ECUBridgeError as exc:
            return ECUResponse(ok=False, error=str(exc))
        payload = uds_rsp[3:]
        if len(payload) < 4:
            return ECUResponse(ok=False, error="short response")
        cpu_pct = struct.unpack('>f', payload[:4])[0]
        return ECUResponse(ok=True, data=f"CPU={cpu_pct:.1f}")

    def session(self, session_id: int) -> ECUResponse:
        _dbg(f"session: switching to 0x{session_id:02X}")
        try:
            self._send_uds([0x10, session_id & 0x7F])
        except ECUBridgeError as exc:
            _dbg(f"session failed: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        _dbg(f"session: switched to 0x{session_id:02X}")
        return ECUResponse(ok=True, data=f"SESSION={session_id}")

    def security(self) -> ECUResponse:
        _dbg("security: requesting seed ...")
        try:
            seed_rsp = self._send_uds([0x27, 0x01])
        except ECUBridgeError as exc:
            _dbg(f"security: seed request failed: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        if len(seed_rsp) < 6:
            _dbg("security: short seed response")
            return ECUResponse(ok=False, error="short seed response")
        seed = int.from_bytes(seed_rsp[2:6], 'big')
        key = (~seed) & 0xFFFFFFFF
        _dbg(f"security: seed=0x{seed:08X} key=0x{key:08X}")
        try:
            self._send_uds([0x27, 0x02,
                            (key >> 24) & 0xFF, (key >> 16) & 0xFF,
                            (key >> 8) & 0xFF, key & 0xFF])
        except ECUBridgeError as exc:
            _dbg(f"security: key rejected: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        _dbg("security: UNLOCKED")
        return ECUResponse(ok=True, data="SECURITY=1")

    def ecu_reset(self, reset_type: int = 1) -> ECUResponse:
        _dbg(f"ecu_reset: type=0x{reset_type:02X}")
        try:
            self._send_uds([0x11, reset_type & 0x7F])
        except ECUBridgeError as exc:
            _dbg(f"ecu_reset failed: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        _dbg("ecu_reset: accepted")
        return ECUResponse(ok=True, data="")

    def clear_dtc(self) -> ECUResponse:
        _dbg("clear_dtc: clearing all DTCs ...")
        try:
            self._send_uds([0x14, 0xFF, 0xFF, 0xFF])
        except ECUBridgeError as exc:
            _dbg(f"clear_dtc failed: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        _dbg("clear_dtc: OK")
        return ECUResponse(ok=True, data="")

    def write_data(self, did_hex: str, data_hex: str) -> ECUResponse:
        try:
            did = int(did_hex, 16) & 0xFFFF
            data = bytes.fromhex(data_hex)
        except ValueError as exc:
            return ECUResponse(ok=False, error=str(exc))
        _dbg(f"write_data: DID=0x{did:04X} data={data_hex}")
        try:
            self._send_uds([0x2E, did >> 8, did & 0xFF] + list(data))
        except ECUBridgeError as exc:
            _dbg(f"write_data failed: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        _dbg("write_data: OK")
        return ECUResponse(ok=True, data="")

    def tickle(self) -> ECUResponse:
        try:
            self._send_uds([0x3E, 0x00])
        except ECUBridgeError as exc:
            _dbg(f"tickle failed: {exc}")
            return ECUResponse(ok=False, error="tickle failed")
        return ECUResponse(ok=True, data="")

    def send_raw_uds(self, data: bytes | list[int]) -> bytes:
        """Send raw UDS bytes via DoIP and return the response payload."""
        return self._send_uds(data)

    # -- Fault injection via UDS RoutineControl (RID 0xFF00) -----------

    FAULT_SIGNAL_IDS = {
        "RPM":        0x01,
        "TEMP":       0x02,
        "VSS":        0x03,
        "OIL_PRESS":  0x04,
        "FUEL_LEVEL": 0x05,
    }

    FAULT_TYPE_IDS = {
        "stuck":     0x00,
        "zero":      0x01,
        "offset":    0x02,
        "noise":     0x03,
        "oscillate": 0x04,
    }

    def inject_fault(self, fault: str, fault_type: str = "zero",
                     duration: int = 30, param1: float = 0.0, param2: float = 0.0) -> ECUResponse:
        sig_id = self.FAULT_SIGNAL_IDS.get(fault)
        if sig_id is None:
            return ECUResponse(ok=False, error=f"Unknown fault: {fault}")
        type_id = self.FAULT_TYPE_IDS.get(fault_type)
        if type_id is None:
            return ECUResponse(ok=False, error=f"Unknown type: {fault_type}")
        _dbg(f"inject_fault: {fault} type={fault_type} dur={duration} p1={param1} p2={param2}")
        p1_bytes = list(struct.pack('>f', float(param1)))
        p2_bytes = list(struct.pack('>f', float(param2)))
        try:
            self._send_uds(bytes([0x31, 0x01, 0xFF, 0x00,
                                  sig_id, type_id, duration & 0xFF])
                           + bytes(p1_bytes) + bytes(p2_bytes))
        except ECUBridgeError as exc:
            _dbg(f"inject_fault failed: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        _dbg(f"inject_fault: {fault} OK")
        return ECUResponse(ok=True, data="")

    def stop_fault(self, fault: str) -> ECUResponse:
        sig_id = self.FAULT_SIGNAL_IDS.get(fault)
        if sig_id is None:
            return ECUResponse(ok=False, error=f"Unknown fault: {fault}")
        _dbg(f"stop_fault: {fault}")
        try:
            self._send_uds(bytes([0x31, 0x01, 0xFF, 0x00,
                                  sig_id, 0x00, 0x00])
                           + b'\x00' * 8)
        except ECUBridgeError as exc:
            _dbg(f"stop_fault failed: {exc}")
            return ECUResponse(ok=False, error=str(exc))
        return ECUResponse(ok=True, data="")
