"""GTP-U data plane tests of the CN-TL of the UPF as a Talker (case abb3d357014c, the part that the PFCP tests of tests/mbupf/tsn_tl_test.py do not
have): a downlink packet of a TN stream that the SMF/CUC configured in the CN-TL goes out of the interface of the CN-TL in an Ethernet frame with the
InterfaceConfiguration (source MAC address, destination MAC address, VLAN tag), and the Talker holds it until the TimeAwareOffset of the stream is
reached; a packet that is of no stream goes out as before. What the 3GPP text leaves to IEEE Std 802.1Q is the gate control of the interface and the
time base of the cycle (the Gate Control Information is calculated from the TimeAwareOffset by the End Station): the UPF here starts the cycles of the
Interval at multiples of the Interval of its own clock.

Runs on the harness of n4mb_test.py, vn_group_test.py and tsn_tl_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the
CN-TL interface is one end (tn0) of a veth pair that the test makes and the test reads the frames at the other end (tn1); the packet of the stream is
the one of a member of a 5G VN group to another member whose GTP-U peer is the tunnel end that the stream names.
"""
import importlib.util
import os
import socket
import struct
import subprocess
import sys
import time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))


def load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(here, name + '.py'))
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


V = load('vn_group_test')       # loads n4mb_test (H) and iptv_test (I) too
H, I = V.H, V.I
sys.modules['n4mb_test'] = H
T = load('tsn_tl_test')         # the messages of TS 29.585 (the module of the PFCP tests of the CN-TL)
sys.modules['n4mb_test'] = H

FILTER = sys.argv[2:]
TESTS = []

ITF = 'tn0'
DST_MAC = bytes.fromhex('0200000000aa')
SRC_MAC = bytes.fromhex('0200000000bb')
STREAM_MAC = bytes.fromhex('021122334455')
ETH_P_ALL = 3
SOL_PACKET, PACKET_AUXDATA = 263, 8


def test(f):
    TESTS.append(f)
    return f


def itf_mac():
    """The MAC address of the interface of the CN-TL (the namespace of the test has its own interfaces; /sys is the one of the host)."""
    sk = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(ETH_P_ALL))
    try:
        sk.bind((ITF, 0))
        return bytes(sk.getsockname()[4][:6])
    finally:
        sk.close()


def config(vlan_capable=True):
    return ("  tsn:\n    interface:\n      - mac: %s\n        name: %s\n    vlan_tag_capable: %s\n    buffer_ms: 5\n" %
            (':'.join('%02x' % b for b in itf_mac()), ITF, 'true' if vlan_capable else 'false'))


def add_stream(dst_ip, src=True, vlan=(5, 100), offset=None, interval=None, unique_id=1, seq=2):
    """A Set Request that adds a TN stream whose Data Frame Specification is the destination address of its GTP-U tunnel."""
    stream_id = T.tl_ie(10, STREAM_MAC + struct.pack('>H', unique_id))
    spec = T.tl_ie(8, T.tl_ie(15, b'\x02' + socket.inet_aton(dst_ip)))
    itf = T.tl_ie(3, itf_mac() + bytes([len(ITF)]) + ITF.encode())
    cfg = T.tl_ie(12, DST_MAC)
    if src:
        cfg += T.tl_ie(13, SRC_MAC)
    if vlan:
        cfg += T.tl_ie(14, bytes([(vlan[0] << 5) | (vlan[1] >> 8), vlan[1] & 0xff]))
    if offset is not None:
        cfg += T.tl_ie(9, struct.pack('>I', offset))
    body = stream_id + spec + itf + T.tl_ie(17, cfg)
    if interval:
        body += T.tl_ie(6, b'\x01' + struct.pack('>II', interval[0], interval[1]))
    return T.tl_message(3, seq, T.tl_ie(5, body))


def set_request(member, message):
    m = H.modify(member.s, H.ie(T.T_TL_CONTAINER, message))
    assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'modification: %s' % (H.cause(m) if m else None)
    c = [v for t, v in m['ies'] if t == T.T_TL_CONTAINER]
    assert len(c) == 1, 'no Set Response'
    mtype, seq, ies = T.tl_parse(c[0])
    assert mtype == 4 and dict(ies)[1] == b'\x01', 'the Set Response is type %d with cause %s' % (mtype, dict(ies).get(1))


def sniffer():
    sk = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(ETH_P_ALL))
    sk.bind(('tn1', 0))
    sk.setsockopt(SOL_PACKET, PACKET_AUXDATA, 1)    # the kernel takes the VLAN tag of a received frame out of the data: it is in the auxiliary data
    sk.settimeout(0.05)
    return sk


def csum(data):
    if len(data) % 2:
        data += b'\0'
    total = sum(struct.unpack('>%dH' % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return (~total) & 0xffff


def frames(sk, wait=1.0):
    """The frames for the destination MAC of the streams that arrive within wait seconds: (time, frame, VLAN TCI of the auxiliary data or None)."""
    out = []
    end = time.time() + wait
    while time.time() < end:
        try:
            f, anc, _, _ = sk.recvmsg(65535, 1024)
        except socket.timeout:
            continue
        tci = None
        for level, kind, data in anc:
            if level == SOL_PACKET and kind == PACKET_AUXDATA:
                status, _, _, _, _, vlan_tci, _ = struct.unpack('=IIIHHHH', data[:20])
                if status & 0x10:                       # TP_STATUS_VLAN_VALID
                    tci = vlan_tci
        if f[0:6] == DST_MAC:
            out.append((time.time(), f, tci))
    return out


def parse_frame(f, aux_tci=None):
    d = dict(dst=f[0:6], src=f[6:12])
    et = struct.unpack('>H', f[12:14])[0]
    pos = 14
    d['tci'] = aux_tci
    if et == 0x8100:
        d['tci'] = struct.unpack('>H', f[14:16])[0]
        et = struct.unpack('>H', f[16:18])[0]
        pos = 18
    d['ethertype'] = et
    ip = f[pos:]
    ihl = (ip[0] & 0x0f) * 4
    d['ip_ok'] = csum(ip[:ihl]) == 0
    d['proto'] = ip[9]
    d['ip_src'] = socket.inet_ntoa(ip[12:16])
    d['ip_dst'] = socket.inet_ntoa(ip[16:20])
    total = struct.unpack('>H', ip[2:4])[0]
    udp = ip[ihl:total]
    d['sport'], d['dport'], d['ulen'], d['usum'] = struct.unpack('>HHHH', udp[:8])
    pseudo = ip[12:20] + struct.pack('>BBH', 0, 17, len(udp))
    d['udp_ok'] = d['usum'] == 0 or csum(pseudo + udp) == 0
    d['gtpu'] = H.gtpu_parse(udp[8:])
    return d


def setup(**kw):
    H.U.restart(extra_upf=config(**kw))
    a = V.Member(0xc501, '127.0.0.41', 0x4101, '10.46.0.11')
    b = V.Member(0xc502, '127.0.0.42', 0x4201, '10.46.0.12')
    return a, b


def close(*members):
    for m in members:
        m.close()


# ---- the tests ----------------------------------------------------------------------------------------------------------------

# TS 23.501 V19.9.0 clause M.1: “The Talker in AN-TL/CN-TL shall use the indicated InterfaceConfiguration, e.g. source MAC address, multicast destination MAC address, VLAN ID, as assigned by the TN CNC for the data stream in a QoS Flow.”
# TS 29.585 V19.0.0 clause 5.2.2.1: “Interface configuration part, indicating the Source MAC address, Destination MAC address, Priority Code Point and/or VLAN ID (if the ES interface is VLAN capable) to be used for the new TN stream before it is transmitted via the interface/port of the ES, if stream transformation is required to be performed at the AN-TL/CN-TL.”
@test
def t_tsndp_a_packet_of_a_stream_goes_out_in_a_frame_with_the_interface_configuration():
    a, b = setup()
    sk = sniffer()
    try:
        set_request(b, add_stream('127.0.0.42'))
        I.from_ue(a.teid, V.udp('10.46.0.11', '10.46.0.12', b'tn-stream-data'))
        got = frames(sk)
        assert len(got) == 1, 'the interface of the CN-TL sent %d frames for the stream' % len(got)
        d = parse_frame(got[0][1], got[0][2])
        assert d['dst'] == DST_MAC and d['src'] == SRC_MAC, 'the frame has the MAC addresses %s and %s' % (d['dst'].hex(), d['src'].hex())
        assert d['tci'] == (5 << 13) | 100, 'the VLAN tag is %s' % d['tci']
        assert d['ethertype'] == 0x0800 and d['proto'] == 17 and d['ip_ok'] and d['udp_ok'], d
        assert d['ip_src'] == '127.0.0.31' and d['ip_dst'] == '127.0.0.42' and d['sport'] == 2152 and d['dport'] == 2152, d
        assert d['gtpu']['type'] == 255 and d['gtpu']['teid'] == b.n3_teid, 'the GTP-U header is %s' % d['gtpu']
        assert V.udp('10.46.0.11', '10.46.0.12', b'tn-stream-data') == d['gtpu']['tpdu'], 'the T-PDU is not the packet'
        assert not V.packets(b), 'the packet of the stream also went out of the GTP-U socket'
    finally:
        sk.close()
        close(a, b)


# TS 29.585 V19.0.0 clause 5.2.2.1: “Interface configuration part, indicating the Source MAC address, Destination MAC address, Priority Code Point and/or VLAN ID (if the ES interface is VLAN capable) to be used for the new TN stream before it is transmitted via the interface/port of the ES, if stream transformation is required to be performed at the AN-TL/CN-TL.”
@test
def t_tsndp_an_interface_that_is_not_vlan_tag_capable_sends_the_frame_untagged():
    a, b = setup(vlan_capable=False)
    sk = sniffer()
    try:
        set_request(b, add_stream('127.0.0.42'))
        I.from_ue(a.teid, V.udp('10.46.0.11', '10.46.0.12'))
        got = frames(sk)
        assert len(got) == 1, 'the interface of the CN-TL sent %d frames for the stream' % len(got)
        d = parse_frame(got[0][1], got[0][2])
        assert d['tci'] is None and d['ethertype'] == 0x0800, 'the frame has the VLAN tag %s and the ethertype %#x' % (d['tci'], d['ethertype'])
        assert d['dst'] == DST_MAC, d
    finally:
        sk.close()
        close(a, b)


# TS 29.585 V19.0.0 clause 5.2.2.1: “delete the configuration of an existing TN stream at the AN-TL/CN-TL (e.g. when a QoS flow is terminated).”
# TS 29.585 V19.0.0 clause 5.2.2.1: “b) TN stream identification information, identifying the packets belonging to the new stream being configured.”
@test
def t_tsndp_a_packet_of_no_stream_and_a_packet_of_a_deleted_stream_go_out_of_the_gtpu_socket():
    a, b = setup()
    sk = sniffer()
    try:
        set_request(b, add_stream('127.0.0.99'))        # the destination address of another tunnel
        I.from_ue(a.teid, V.udp('10.46.0.11', '10.46.0.12'))
        assert not frames(sk, 0.3), 'a frame went out for a packet that is of no stream'
        assert len(V.packets(b)) == 1, 'the packet of no stream did not go out of the GTP-U socket'
        set_request(b, add_stream('127.0.0.42', unique_id=2, seq=3))
        I.from_ue(a.teid, V.udp('10.46.0.11', '10.46.0.12'))
        assert len(frames(sk, 0.5)) == 1 and not V.packets(b), 'the packet of the stream did not go out in a frame'
        set_request(b, T.tl_message(3, 4, T.tl_ie(7, T.tl_ie(10, STREAM_MAC + struct.pack('>H', 2)))))
        I.from_ue(a.teid, V.udp('10.46.0.11', '10.46.0.12'))
        assert not frames(sk, 0.3), 'a frame went out for a packet of a deleted stream'
        assert len(V.packets(b)) == 1, 'the packet of the deleted stream did not go out of the GTP-U socket'
    finally:
        sk.close()
        close(a, b)


# TS 23.501 V19.9.0 clause M.1: “The AN-TL or CN-TL acting as Talker buffers the data burst until the time indicated in the TimeAwareOffset is reached.”
# TS 29.585 V19.0.0 clause 8.2.13: “The Time Aware Offset field shall contain the TimeAwareOffset as defined in clause 46.2.5.3.5 of IEEE Std 802.1Q [4].”
@test
def t_tsndp_the_talker_holds_the_frame_until_the_time_aware_offset_of_the_interval_is_reached():
    a, b = setup()
    sk = sniffer()
    try:
        # the Interval is 1 s (the numerator 1 and the denominator 1) and the TimeAwareOffset 0.5 s (500000000 ns)
        set_request(b, add_stream('127.0.0.42', offset=500000000, interval=(1, 1)))
        now = time.time()
        time.sleep((0.1 - now % 1.0) % 1.0)             # the packet comes shortly after the start of a cycle
        sent_at = time.time()
        I.from_ue(a.teid, V.udp('10.46.0.11', '10.46.0.12'))
        got = frames(sk, 1.5)
        assert len(got) == 1, 'the interface of the CN-TL sent %d frames for the stream' % len(got)
        phase = got[0][0] % 1.0
        assert 0.49 <= phase <= 0.62, 'the frame left at %.3f s of the cycle, the TimeAwareOffset is 0.5 s' % phase
        assert got[0][0] - sent_at >= 0.35, 'the frame left %.3f s after the packet came: it was not held' % (got[0][0] - sent_at)
    finally:
        sk.close()
        close(a, b)


def main():
    H.U = H.Upf()
    failed = 0
    ran = 0
    try:
        for cmd in (['ip', 'link', 'add', ITF, 'type', 'veth', 'peer', 'name', 'tn1'], ['ip', 'link', 'set', ITF, 'up'],
                    ['ip', 'link', 'set', 'tn1', 'up']):
            subprocess.run(cmd, check=True)
        for f in TESTS:
            if FILTER and not any(x in f.__name__ for x in FILTER):
                continue
            ran += 1
            try:
                f()
                if not H.U.alive():
                    raise AssertionError('upfd died')
                print('PASS', f.__name__)
            except Exception as e:
                failed += 1
                print('FAIL', f.__name__, '-', repr(e))
                if not H.U.alive():
                    print('upfd exited with status %s; end of its log:' % H.U.proc.returncode)
                    print('\n'.join(H.U.log_text().splitlines()[-12:]))
                    H.U.start()
    finally:
        H.U.stop()
    print('%d tests, %d failed' % (ran, failed))
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
