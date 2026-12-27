"""PFCP and GTP-U tests of the PIM that the UPF sends towards a PDU session for a 5G VN group (case 2ece36a9c461, the part of TS 23.501
clause 5.8.2.13.3.1 that the N6 signalling of tests/mbupf/pim_test.py does not have): for a source specific flow whose source address is the one of a
PDU session, the UPF sends the PIM Join (and the Prune) to that PDU session and not to N6; for a request that is not for a source specific flow no PIM
goes to any PDU session.

Runs on the harness of n4mb_test.py, iptv_test.py and vn_group_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the
member whose address is the source of the flow is a session of the 5G VN group with a GTP-U peer of the test, the UE that asks for the flow is a session
of the IPTV test.
"""
import importlib.util
import os
import socket
import struct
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

FILTER = sys.argv[2:]
TESTS = []

CONFIG = "  ip_multicast:\n    pdu_session_pim: true\n"
GROUP = '232.9.9.9'
SOURCE = '10.46.0.11'           # the address of the PDU session that supports the source
GATEWAY = '10.46.0.1'
JOIN_PRUNE = 3
S_FLAG = 4


def test(f):
    TESTS.append(f)
    return f


def inet_sum(data):
    if len(data) % 2:
        data += b'\0'
    total = sum(struct.unpack('>%dH' % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return total


def pim_of(member, timeout=1.5):
    """The PIM message (type, the fields of the IP header and the Join/Prune lists) that the UPF sent down the PDU session of \\p member, or None."""
    end = time.time() + timeout
    while time.time() < end:
        for packet in V.packets(member):
            ip = H.gtpu_parse(packet)['tpdu']
            if len(ip) < 28 or ip[9] != 103:
                continue
            ihl = (ip[0] & 15) * 4
            pim = ip[ihl:]
            m = {'ttl': ip[8], 'src': socket.inet_ntoa(ip[12:16]), 'dst': socket.inet_ntoa(ip[16:20]), 'sum_ok': inet_sum(pim) == 0xffff,
                 'ip_sum_ok': inet_sum(ip[:ihl]) == 0xffff, 'type': pim[0] & 15, 'version': pim[0] >> 4}
            if m['type'] == JOIN_PRUNE:
                off = 4 + 2 + 4
                m['neighbor'] = socket.inet_ntoa(pim[6:10])
                _, ngroups, hold = struct.unpack('>BBH', pim[10:14])
                off = 14
                m['hold'] = hold
                m['groups'] = []
                for _ in range(ngroups):
                    group = socket.inet_ntoa(pim[off + 4:off + 8])
                    nj, np_ = struct.unpack('>HH', pim[off + 8:off + 12])
                    off += 12
                    lists = []
                    for count in (nj, np_):
                        entries = []
                        for _ in range(count):
                            entries.append((socket.inet_ntoa(pim[off + 4:off + 8]), pim[off + 2] & 7))
                            off += 8
                        lists.append(entries)
                    m['groups'].append({'group': group, 'join': lists[0], 'prune': lists[1]})
            return m
        time.sleep(0.1)
    return None


class Setup:
    def __init__(self, config=CONFIG):
        H.U.restart(extra_upf=config)
        self.source = V.Member(0xc301, '127.0.0.41', 0x4101, SOURCE)
        self.ue = I.Ue(0xc302, '127.0.0.42', 0x4201)

    def close(self):
        self.ue.close()
        self.source.close()


# TS 23.501 V19.9.0 clause 5.8.2.13.3.1: “PIM signalling is generally exchanged over N6 but may be sent towards the PDU Session supporting the source address of multicast traffic identified by IGMP / MLD signalling for Source Specific Multicast.”
@test
def t_pimsess_a_source_specific_request_is_joined_towards_the_pdu_session_of_the_source_and_the_leave_is_pruned():
    s = Setup()
    try:
        I.from_ue(s.ue.teid, I.igmp_v3_report((1, GROUP, [SOURCE])))
        m = pim_of(s.source)
        assert m is not None, 'no PIM message went down the PDU session of the source'
        assert m['version'] == 2 and m['type'] == JOIN_PRUNE and m['ttl'] == 1 and m['dst'] == '224.0.0.13' and m['src'] == GATEWAY, m
        assert m['sum_ok'] and m['ip_sum_ok'], 'the checksum of the PIM message or of the IP header is not valid: %s' % m
        assert m['neighbor'] == SOURCE and m['hold'] == 210, m
        assert m['groups'] == [{'group': GROUP, 'join': [(SOURCE, S_FLAG)], 'prune': []}], m['groups']
        I.from_ue(s.ue.teid, I.igmp_v3_report((3, GROUP, [])))
        m = pim_of(s.source)
        assert m is not None and m['groups'] == [{'group': GROUP, 'join': [], 'prune': [(SOURCE, S_FLAG)]}], 'the leave gives no Prune: %s' % m
    finally:
        s.close()


# TS 23.501 V19.9.0 clause 5.8.2.13.3.1: “In the case of IGMP / MLD signalling not related with Source Specific Multicast no PIM signalling is sent towards any PDU Session”
@test
def t_pimsess_a_request_for_any_source_sends_no_pim_to_any_pdu_session():
    s = Setup()
    try:
        I.from_ue(s.ue.teid, I.igmp_v2_report(GROUP))
        assert pim_of(s.source) is None, 'PIM went down a PDU session for a request that is not for a source specific flow'
    finally:
        s.close()


@test
def t_pimsess_a_source_that_is_no_pdu_session_and_the_option_off_send_nothing_to_the_sessions():
    s = Setup()
    try:
        I.from_ue(s.ue.teid, I.igmp_v3_report((1, GROUP, ['10.46.0.77'])))
        assert pim_of(s.source) is None, 'PIM went down the PDU session of another address'
    finally:
        s.close()
    s = Setup(config='')
    try:
        I.from_ue(s.ue.teid, I.igmp_v3_report((1, GROUP, [SOURCE])))
        assert pim_of(s.source) is None, 'PIM went down a PDU session with the option off'
    finally:
        s.close()


def main():
    H.U = H.Upf()
    I.setup_routes()
    failed = 0
    ran = 0
    try:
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
    print('%d run, %d failed' % (ran, failed))
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
