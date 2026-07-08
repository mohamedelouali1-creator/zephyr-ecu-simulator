#!/usr/bin/env python3
"""
DoIP Tester - Test ISO 13400-2 Routing Activation + UDS over TCP.
Usage: python3 doip_tester.py <ECU_IP>
"""
import socket, struct, sys

DOIP_PORT = 13400
PROTO_VER = 0x02

# Payload types
PT_GENERIC_NACK     = 0x0000
PT_VEHICLE_ID_REQ   = 0x0001
PT_VEHICLE_ANNOUNC  = 0x0004
PT_ROUTING_ACT_REQ  = 0x0005
PT_ROUTING_ACT_RSP  = 0x0006
PT_DIAG_MSG         = 0x8001
PT_DIAG_ACK         = 0x8002

CONTROL_PORT = 5000

ECU_LOGICAL_ADDR = 0x1000

session = 0x01
security = False

def build_header(ptype, plen):
    return struct.pack('!BBHI', PROTO_VER, (~PROTO_VER) & 0xFF, ptype, plen)

def recv_msg(sock, timeout=5):
    sock.settimeout(timeout)
    hdr = sock.recv(8)
    if len(hdr) < 8:
        return None, 0, b''
    ver, inv, pt, plen = struct.unpack('!BBHI', hdr)
    if ver != PROTO_VER or inv != (~PROTO_VER) & 0xFF:
        print(f'  [!!] Bad header: ver={ver:#x} inv={inv:#x}')
        return None, 0, b''
    payload = b''
    while len(payload) < plen:
        chunk = sock.recv(plen - len(payload))
        if not chunk:
            break
        payload += chunk
    return pt, plen, payload

def routing_activation(sock, sa=0x0E00):
    print(f'\n-- Routing Activation (SA=0x{sa:04X}) --')
    payload = struct.pack('!H', sa) + b'\x00' * 8
    sock.sendall(build_header(PT_ROUTING_ACT_REQ, len(payload)) + payload)
    pt, plen, rsp = recv_msg(sock)
    if pt == PT_ROUTING_ACT_RSP and len(rsp) >= 5:
        rsp_sa, rsp_ta, result = struct.unpack_from('!HHB', rsp, 0)
        print(f'  SA={rsp_sa:#06x} TA={rsp_ta:#06x} result={result:#04x}')
        if result == 0x01:
            print('  >> Routing ACTIVATED')
            return True
        else:
            print('  >> Routing DENIED')
    else:
        print(f'  Unexpected response: pt={pt:#06x} rsp={rsp.hex()}')
    return False

def send_uds(sock, uds_data, sa=0x0E00, ta=ECU_LOGICAL_ADDR):
    payload = struct.pack('!HH', sa, ta) + bytes(uds_data)
    sock.sendall(build_header(PT_DIAG_MSG, len(payload)) + payload)
    return recv_msg(sock)

def uds_from_doip(rsp):
    """Extract UDS data from DoIP diagnostic payload (skip SA+TA header)."""
    if len(rsp) < 5:
        return b''
    return rsp[4:]

def control_cmd(ip, cmd):
    """Send a text command to the control server (port 5000) and return the response."""
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.settimeout(5)
        s.connect((ip, CONTROL_PORT))
        s.recv(128)  # discard "OK CONTROL\n" banner
        s.sendall((cmd + '\n').encode())
        rsp = s.recv(1024).decode(errors='replace').strip()
        s.close()
        return rsp
    except Exception as e:
        return f'ERROR {e}'

def print_uds_rsp(pt, rsp):
    if not rsp:
        print('  No response')
        return
    print(f'  DoIP payload ({len(rsp)} bytes): {rsp.hex()}')
    uds = uds_from_doip(rsp)
    if not uds:
        return
    if uds[0] == 0x7F:
        nrc = uds[2] if len(uds) > 2 else 0
        names = {0x11:'SNS',0x12:'SFNS',0x13:'IMLOIF',0x22:'CNC',
                 0x31:'ROOR',0x33:'SAD',0x7E:'SFNSIAS'}
        print(f'  >> NEGATIVE: SID={uds[1]:#04x} NRC={nrc:#04x} ({names.get(nrc,"?")})')
    else:
        print(f'  >> POSITIVE: SID={uds[0]:#04x}')
        if uds[0] == 0x62 and len(uds) >= 4:
            did = (uds[1] << 8) | uds[2]
            val = uds[3:]
            print(f'     DID={did:#06x} data={val.hex()}')

def menu_read(sock):
    print('\n--- ReadDataByIdentifier (0x22) ---')
    items = [
        ('1', 0x2001, 'Engine RPM'),
        ('2', 0x2002, 'Coolant Temp'),
        ('3', 0x2003, 'Vehicle Speed'),
        ('4', 0x2004, 'Drive Mode'),
        ('5', 0x2005, 'UDS Session'),
        ('6', 0x2006, 'Security Status'),
        ('7', 0x2007, 'Oil Pressure'),
        ('8', 0x2008, 'Fuel Level'),
        ('9', 0xF190, 'VIN'),
        ('a', 0xF1A0, 'MAC'),
    ]
    for k, _, name in items:
        print(f'  {k}. {name}')
    c = input('Choice: ').strip()
    did_map = {k: v for k, v, _ in items}
    name_map = {k: n for k, _, n in items}
    if c not in did_map:
        return
    did = did_map[c]
    pt, plen, rsp = send_uds(sock, [0x22, did>>8, did&0xFF])
    print_uds_rsp(pt, rsp)
    uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
    if uds and len(uds) > 3 and uds[0] != 0x7F:
        if c == '9':
            print(f'  >> VIN = {uds[3:].decode("ascii", errors="replace")}')
        elif c == 'a':
            mac = uds[3:9]
            print(f'  >> MAC = {":".join(f"{b:02X}" for b in mac)}')
        elif c == '1' and len(uds) >= 5:
            rpm = (uds[3] << 8) | uds[4]
            print(f'  >> RPM = {rpm}')
        elif c in ('2', '3', '7') and len(uds) >= 7:
            val = struct.unpack('>f', uds[3:7])[0]
            unit = {'2':'C','3':'km/h','7':'bar'}[c]
            print(f'  >> {name_map[c]} = {val:.1f} {unit}')
        elif c in ('4', '5', '6', '8'):
            val = uds[3]
            if c == '4':
                modes = ['CITY','HIGHWAY','SPORT']
                val_str = modes[val] if val < 3 else f'0x{val:02X}'
            elif c == '5':
                val_str = f'0x{val:02X}'
            elif c == '6':
                val_str = 'UNLOCKED' if val else 'LOCKED'
            else:
                val_str = f'{val}%'
            print(f'  >> {name_map[c]} = {val_str}')

def menu_session(sock):
    global session
    print('\n--- Session Control (0x10) ---')
    print('1. Default  2. Extended  3. Programming')
    c = input('Choice: ').strip()
    vals = {'1':0x01,'2':0x03,'3':0x02}
    if c not in vals:
        return
    pt, plen, rsp = send_uds(sock, [0x10, vals[c]])
    print_uds_rsp(pt, rsp)
    uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
    if uds and uds[0] != 0x7F:
        session = vals[c]
        global security; security = False

def menu_security(sock):
    global security
    print('\n--- Security Access (0x27) ---')
    pt, plen, rsp = send_uds(sock, [0x27, 0x01])
    uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
    if not uds or uds[0] == 0x7F:
        print('Seed request failed'); return
    seed = int.from_bytes(uds[2:6], 'big') if len(uds) >= 6 else 0
    print(f'  Seed = {seed:#010x}')
    key = (~seed) & 0xFFFFFFFF
    print(f'  Key  = {key:#010x} (NOT seed)')
    pt2, plen2, rsp2 = send_uds(sock, [0x27, 0x02,
                                (key>>24)&0xFF,(key>>16)&0xFF,(key>>8)&0xFF,key&0xFF])
    print_uds_rsp(pt2, rsp2)
    uds2 = uds_from_doip(rsp2) if pt2 == PT_DIAG_MSG else b''
    if uds2 and uds2[0] != 0x7F:
        security = True; print('  >> UNLOCKED')

def menu_write(sock):
    print('\n--- WriteDataByIdentifier (0x2E) ---')
    print('  1. Drive Mode    (0x2004) 0=CITY 1=HIGHWAY 2=SPORT')
    print('  2. UDS Session   (0x2005) 1=DEFAULT 2=PROG 3=EXT')
    print('  3. Security      (0x2006) 0=LOCK 1=UNLOCK')
    c = input('Choice: ').strip()
    val = input('Value (hex/decimal): ').strip()
    try:
        v = int(val, 0) & 0xFF
    except:
        print('Invalid value'); return
    dids = {'1':0x2004,'2':0x2005,'3':0x2006}
    if c not in dids:
        return
    did = dids[c]
    pt, plen, rsp = send_uds(sock, [0x2E, did>>8, did&0xFF, v])
    print_uds_rsp(pt, rsp)
    uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
    if uds and uds[0] != 0x7F:
        print('  >> Write accepted')

def menu_dtc(sock):
    print('\n--- ReadDTCInformation (0x19) ---')
    print('  1. Report number of DTC by status mask')
    print('  2. Report DTCs by status mask')
    print('  3. Report snapshot by DTC')
    print('  4. Report all supported DTCs')
    print('  5. Delete a specific DTC')
    print('  6. Set DTC status byte')
    c = input('Choice: ').strip()
    if c == '1':
        mask = input('Status mask (hex, e.g. 2F): ').strip()
        try:
            m = int(mask, 16) & 0xFF
        except:
            print('Invalid mask'); return
        pt, plen, rsp = send_uds(sock, [0x19, 0x01, m])
        print_uds_rsp(pt, rsp)
        uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
        if uds and len(uds) >= 4 and uds[0] != 0x7F:
            cnt = (uds[3] << 24) | (uds[4] << 16) | (uds[5] << 8) | uds[6]
            print(f'  >> DTC count = {cnt}')
    elif c == '2':
        mask = input('Status mask (hex, e.g. 2F): ').strip()
        try:
            m = int(mask, 16) & 0xFF
        except:
            print('Invalid mask'); return
        pt, plen, rsp = send_uds(sock, [0x19, 0x02, m])
        print_uds_rsp(pt, rsp)
        uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
        if uds and len(uds) >= 4 and uds[0] != 0x7F:
            cnt = uds[3]
            print(f'  >> {cnt} DTC(s):')
            off = 4
            for i in range(cnt):
                if off + 4 > len(uds): break
                code = (uds[off] << 16) | (uds[off+1] << 8) | uds[off+2]
                st = uds[off+3]
                print(f'     {code:06X} status=0x{st:02X}')
                off += 4
    elif c == '3':
        dtc_str = input('DTC code (6 hex digits, e.g. 021900): ').strip()
        try:
            dtc = int(dtc_str, 16) & 0xFFFFFF
        except:
            print('Invalid DTC'); return
        pt, plen, rsp = send_uds(sock, [0x19, 0x04,
                                (dtc>>16)&0xFF, (dtc>>8)&0xFF, dtc&0xFF, 0x01])
        print_uds_rsp(pt, rsp)
        uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
        if uds and len(uds) >= 19 and uds[0] != 0x7F:
            rsp_dtc = (uds[1] << 16) | (uds[2] << 8) | uds[3]
            rec = uds[4]; st = uds[5]
            rpm = (uds[6] << 8) | uds[7]
            temp_raw = (uds[8] << 8) | uds[9]
            temp = (temp_raw if temp_raw < 0x8000 else temp_raw - 0x10000) / 10.0
            speed = ((uds[10] << 8) | uds[11]) / 10.0
            oil = struct.unpack('>f', uds[12:16])[0]
            fuel = uds[16]
            throttle = uds[17]
            brake = uds[18]
            print(f'  >> DTC {rsp_dtc:06X} record={rec} status=0x{st:02X}')
            print(f'     RPM={rpm} Temp={temp:.1f}C Speed={speed:.1f}km/h')
            print(f'     Oil={oil:.2f}bar Fuel={fuel}% Throttle={throttle}% Brake={brake}%')
    elif c == '4':
        pt, plen, rsp = send_uds(sock, [0x19, 0x0A])
        print_uds_rsp(pt, rsp)
        uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
        if uds and len(uds) >= 7 and uds[0] != 0x7F:
            cnt = (uds[3] << 24) | (uds[4] << 16) | (uds[5] << 8) | uds[6]
            print(f'  >> {cnt} DTC(s) supported:')
            off = 7
            for i in range(cnt):
                if off + 4 > len(uds): break
                code = (uds[off] << 16) | (uds[off+1] << 8) | uds[off+2]
                st = uds[off+3]
                print(f'     {code:06X} status=0x{st:02X}')
                off += 4
    elif c == '5':
        dtc_str = input('DTC code (6 hex digits): ').strip()
        try:
            dtc = int(dtc_str, 16) & 0xFFFFFF
        except:
            print('Invalid DTC'); return
        pt, plen, rsp = send_uds(sock, [0x19, 0x50,
                                (dtc>>16)&0xFF, (dtc>>8)&0xFF, dtc&0xFF])
        print_uds_rsp(pt, rsp)
        uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
        if uds and uds[0] != 0x7F and len(uds) >= 4:
            print(f'  >> DTC {dtc:06X} deleted')
    elif c == '6':
        dtc_str = input('DTC code (6 hex digits): ').strip()
        try:
            dtc = int(dtc_str, 16) & 0xFFFFFF
        except:
            print('Invalid DTC'); return
        st_str = input('Status byte (hex, e.g. 2F): ').strip()
        try:
            st = int(st_str, 16) & 0xFF
        except:
            print('Invalid status'); return
        pt, plen, rsp = send_uds(sock, [0x19, 0x51,
                                (dtc>>16)&0xFF, (dtc>>8)&0xFF, dtc&0xFF, st])
        print_uds_rsp(pt, rsp)
        uds = uds_from_doip(rsp) if pt == PT_DIAG_MSG else b''
        if uds and uds[0] != 0x7F and len(uds) >= 5:
            print(f'  >> DTC {dtc:06X} status set to 0x{st:02X}')
    else:
        print('  Invalid choice')

def menu_ecu_reset(sock):
    print('\n--- ECUReset (0x11) ---')
    print('  1. Hard Reset (0x01)')
    print('  2. Key Off/On Reset (0x02)')
    c = input('Choice: ').strip()
    subs = {'1': 0x01, '2': 0x02}
    if c not in subs:
        return
    pt, plen, rsp = send_uds(sock, [0x11, subs[c]])
    print_uds_rsp(pt, rsp)

def menu_clear_dtc(sock):
    print('\n--- ClearDiagnosticInformation (0x14) ---')
    pt, plen, rsp = send_uds(sock, [0x14, 0xFF, 0xFF, 0xFF])
    print_uds_rsp(pt, rsp)

def menu_raw(sock):
    hex_str = input('Enter hex bytes: ').strip()
    try:
        data = bytes.fromhex(hex_str.replace(' ', ''))
    except:
        print('Invalid hex'); return
    pt, plen, rsp = send_uds(sock, list(data))
    print_uds_rsp(pt, rsp)

def menu_control(ip):
    print('\n--- Control Server (TCP port 5000) ---')
    print('  1. Set Throttle   (0-100%)')
    print('  2. Set Brake      (0-100%)')
    print('  3. Set Drive Mode (0=CITY 1=HIGHWAY 2=SPORT)')
    print('  4. Get Vehicle State')
    c = input('Choice: ').strip()
    if c == '1':
        val = input('Throttle % (0-100): ').strip()
        rsp = control_cmd(ip, f'SET_THROTTLE {val}')
        print(f'  >> {rsp}')
    elif c == '2':
        val = input('Brake % (0-100): ').strip()
        rsp = control_cmd(ip, f'SET_BRAKE {val}')
        print(f'  >> {rsp}')
    elif c == '3':
        val = input('Mode (0=CITY 1=HIGHWAY 2=SPORT): ').strip()
        rsp = control_cmd(ip, f'SET_DRIVE_MODE {val}')
        print(f'  >> {rsp}')
    elif c == '4':
        rsp = control_cmd(ip, 'GET_STATE')
        print(f'  >> {rsp}')

def main():
    if len(sys.argv) < 2:
        print(f'Usage: {sys.argv[0]} <ECU_IP>')
        sys.exit(1)
    ip = sys.argv[1]
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.settimeout(10)
    try:
        sock.connect((ip, DOIP_PORT))
        print(f'Connected to {ip}:{DOIP_PORT}')
    except Exception as e:
        print(f'Connection failed: {e}'); sys.exit(1)

    if not routing_activation(sock):
        sock.close(); sys.exit(1)

    while True:
        print(f'\n{"="*50}')
        print(f'  Session: 0x{session:02X}  Security: {"UNLOCKED" if security else "LOCKED"}')
        print('  1. ReadDataByIdentifier (0x22)')
        print('  2. DiagnosticSessionControl (0x10)')
        print('  3. SecurityAccess (0x27)')
        print('  4. TesterPresent (0x3E)')
        print('  5. WriteDataByIdentifier (0x2E)')
        print('  6. ReadDTCInformation (0x19)')
        print('  7. ECUReset (0x11)')
        print('  8. ClearDiagnosticInfo (0x14)')
        print('  C. Control Server (TCP 5000)')
        print('  9. Send Raw UDS Command')
        print('  0. Exit')
        c = input('Choice: ').strip()
        if c == '1': menu_read(sock)
        elif c == '2': menu_session(sock)
        elif c == '3': menu_security(sock)
        elif c == '4':
            pt, plen, rsp = send_uds(sock, [0x3E, 0x00])
            print_uds_rsp(pt, rsp)
        elif c == '5': menu_write(sock)
        elif c == '6': menu_dtc(sock)
        elif c == '7': menu_ecu_reset(sock)
        elif c == '8': menu_clear_dtc(sock)
        elif c == '9': menu_raw(sock)
        elif c in ('c', 'C'): menu_control(ip)
        elif c == '0': break

    sock.close()
    print('Done.')

if __name__ == '__main__':
    main()
