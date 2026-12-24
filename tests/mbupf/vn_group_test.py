"""PFCP-level tests of the 5G VN group communication of the UPF without N6-based forwarding (TS 29.244 V19.6.0 clause 5.23): the packets of
a group member that are for the group go to the UPF internal interface, where the PDRs of the members detect them and forward them to the
UE they are for.

Cases of board 84: 0d15ca7cb0c4 (the rules of the SMF, tested in tests/unit/smf-vn-group-test.c, are the ones that this test sends), dfc2e4717a8d
(no forwarding of a broadcast or multicast packet whose source address the UPF does not know), 1a69861e3363 (the members of a group
receive the multicast traffic of the (DNN, S-NSSAI) of the group).

Runs on the harness of n4mb_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the SMF side played by this
script, the NG-RAN nodes as UDP sockets of the test, the UEs as the source of the GTP-U packets that the test sends.
"""
import importlib.util
import os
import socket
import struct
import sys
import time

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('n4mb_test', os.path.join(here, 'n4mb_test.py'))
H = importlib.util.module_from_spec(_spec)
sys.modules['n4mb_test'] = H
_spec.loader.exec_module(H)
_spec = importlib.util.spec_from_file_location('iptv_test', os.path.join(here, 'iptv_test.py'))
I = importlib.util.module_from_spec(_spec)
sys.modules['iptv_test'] = I
_spec.loader.exec_module(I)
I.H = H                 # one harness for both: the helpers of iptv_test use the UPF that this script starts
sys.modules['n4mb_test'] = H

ie = H.ie
T_FTEID, T_FWD_PARAMS, T_UE_IP, T_CARRY_ON, T_PDN_TYPE = 21, 4, 93, 179, 113
APPLY_FORW = 0x0200
SRC_ACCESS, SRC_CORE, SRC_VN = 0, 1, 4
DST_ACCESS, DST_CORE, DST_VN = 0, 1, 5
FILTER = sys.argv[2:]
TESTS = []

GROUP_SUBNET = '10.46.0.0/16'


def test(f):
    TESTS.append(f)
    return f


def sdf(*descriptions):
    return [I.sdf(d) for d in descriptions]


def ni(name):
    out = b''
    for label in name.split('.'):
        out += bytes([len(label)]) + label.encode()
    return ie(H.T_NET_INST, out)


def pdr(n, far_id, src_if, filters=(), precedence=20, network_instance=None, f_teid=False, ue_ip=None, carry_on=None):
    pdi = [ie(H.T_SRC_IF, bytes([src_if]))]
    if network_instance:
        pdi.append(ni(network_instance))
    if f_teid:
        pdi.append(ie(T_FTEID, b'\x0d\x01'))        # V4, CH and CHID with the choose ID 1: one TEID for the PDRs of the tunnel
    if ue_ip:
        pdi.append(ie(T_UE_IP, b'\x02' + socket.inet_aton(ue_ip)))
    pdi += sdf(*filters)
    parts = [ie(H.T_PDR_ID, struct.pack('>H', n)), ie(H.T_PRECEDENCE, struct.pack('>I', precedence)), ie(H.T_PDI, pdi),
             ie(H.T_FAR_ID, struct.pack('>I', far_id))]
    if carry_on is not None:
        parts.append(ie(T_CARRY_ON, bytes([carry_on])))
    return ie(H.T_CREATE_PDR, parts)


def far(n, dst_if, network_instance=None, peer=None, teid=None):
    params = [ie(H.T_DST_IF, bytes([dst_if]))]
    if network_instance:
        params.append(ni(network_instance))
    if peer:
        params.append(ie(H.T_OHC, b'\x01\x00' + struct.pack('>I', teid) + socket.inet_aton(peer)))
    return ie(H.T_CREATE_FAR, [ie(H.T_FAR_ID, struct.pack('>I', n)), ie(H.T_APPLY, struct.pack('>H', APPLY_FORW)), ie(T_FWD_PARAMS, params)])


class Member:
    """A PFCP session of a member of a 5G VN group with the rules of clause 5.23.2: the UL PDR of the group traffic to the internal interface,
    the default UL PDR to N6, the DL PDRs at the internal interface for the unicast and the multicast and broadcast traffic of the group,
    and the default DL PDR of N6."""
    def __init__(self, cp_seid, peer_ip, n3_teid, ue_ip, group='vn.group1'):
        self.peer = H.GtpuPeer(peer_ip)
        self.ue_ip = ue_ip
        self.n3_teid = n3_teid
        rules = [
            pdr(1, 1, SRC_ACCESS, precedence=1000, f_teid=True), far(1, DST_CORE),
            pdr(2, 2, SRC_ACCESS, ['permit out ip from any to ' + GROUP_SUBNET, 'permit out ip from any to 224.0.0.0/4',
                                   'permit out ip from any to 255.255.255.255'], f_teid=True), far(2, DST_VN, group),
            pdr(3, 3, SRC_CORE, precedence=1000, ue_ip=ue_ip), far(3, DST_ACCESS, peer=peer_ip, teid=n3_teid),
            pdr(4, 3, SRC_VN, ['permit out ip from any to ' + ue_ip], network_instance=group),
            pdr(5, 3, SRC_VN, ['permit out ip from any to 224.0.0.0/4', 'permit out ip from any to 255.255.255.255'],
                network_instance=group, carry_on=0x09),     # PRIUEAI and DCARONI
        ]
        rules.append(ie(T_PDN_TYPE, b'\x01'))            # IPv4: the UE IP Address of the PDR is the address of the session
        self.r = H.U.establish(I.request(cp_seid, *rules))
        self.s = H.accepted(self.r, 'the PFCP session of the member ' + ue_ip)
        self.teid = I.uplink_teid(self.r)

    def close(self):
        H.U.delete(self.s)
        self.peer.close()


def udp(src, dst, payload=b'vn-data'):
    return I.ipv4(17, src, dst, struct.pack('>HHHH', 4000, 5000, 8 + len(payload), 0) + payload)


def packets(member):
    return H.GtpuPeer.packets(member.peer)


def inner(packet):
    return H.gtpu_parse(packet)['tpdu']


# ---- the tests ----------------------------------------------------------------------------------------------------------------

# TS 29.244 V19.6.0 clause 5.23.1: “The SMF may instruct the UPF to forward unicast and/or broadcast traffic as described below if the UPF has indicated support of 5G VN Group Communication (see feature GCOM in clause 8.2.25).”
@test
def t_vn_the_association_response_has_the_gcom_feature():
    ies = dict(H.parse_ies(H.U.assoc_rsp[8:]))
    features = ies[43]                  # UP Function Features, clause 8.2.25
    assert len(features) >= 3, 'the UP Function Features have %d octets' % len(features)
    assert features[2] & 0x80, 'octet 7 of the UP Function Features is %#x: the GCOM flag (bit 8) is not set' % features[2]


# TS 23.501 V19.9.0 clause 5.8.2.13.1: “in order to detect the traffic, a PDR containing Source Interface set to "5G VN internal" and Destination Address set to the IP/MAC address (es) of this 5G VN group member; and”
@test
def t_vn_a_unicast_packet_goes_to_the_member_it_is_for():
    a = Member(0xc001, '127.0.0.41', 0x4101, '10.46.0.11')
    b = Member(0xc002, '127.0.0.42', 0x4201, '10.46.0.12')
    c = Member(0xc003, '127.0.0.43', 0x4301, '10.46.0.13')
    try:
        I.from_ue(a.teid, udp('10.46.0.11', '10.46.0.12'))
        got_b = packets(b)
        assert len(got_b) == 1 and not packets(a) and not packets(c), 'the packet reaches %d copies at B, A and C get more' % len(got_b)
        g = H.gtpu_parse(got_b[0])
        assert g['teid'] == 0x4201 and b'vn-data' in g['tpdu'], 'the packet is %s' % g
        I.from_ue(c.teid, udp('10.46.0.13', '10.46.0.11'))
        got_a = packets(a)
        assert len(got_a) == 1 and not packets(b) and not packets(c), 'the packet of C reaches A %d times' % len(got_a)
        assert H.gtpu_parse(got_a[0])['teid'] == 0x4101
    finally:
        a.close()
        b.close()
        c.close()


# TS 23.501 V19.9.0 clause 5.8.2.13.3.2: “When the UPF receives a broadcast packet from a UE (source UE) via PDU Session associated with a 5G VN group, it shall distribute it to:”
# TS 23.501 V19.9.0 clause 5.8.2.13.3.2: “All 5G VN group members (except the source UE) connected to this UPF via local switch; and”
@test
def t_vn_a_broadcast_or_multicast_packet_goes_to_every_member_but_its_source():
    a = Member(0xc011, '127.0.0.41', 0x4101, '10.46.0.11')
    b = Member(0xc012, '127.0.0.42', 0x4201, '10.46.0.12')
    c = Member(0xc013, '127.0.0.43', 0x4301, '10.46.0.13')
    try:
        for dst in ('255.255.255.255', '224.1.2.3'):
            I.from_ue(a.teid, udp('10.46.0.11', dst, b'to-' + dst.encode()))
            got = [packets(x) for x in (a, b, c)]
            assert [len(x) for x in got] == [0, 1, 1], 'to %s: copies at A, B and C %s' % (dst, [len(x) for x in got])
            assert all(b'to-' + dst.encode() in inner(x[0]) for x in got[1:]), 'the copies differ from the packet'
            assert H.gtpu_parse(got[1][0])['teid'] == 0x4201 and H.gtpu_parse(got[2][0])['teid'] == 0x4301
    finally:
        a.close()
        b.close()
        c.close()


# TS 23.501 V19.9.0 clause 5.8.2.13.3.1: “Clauses 7.7.1.1.2 and 7.7.1.1.4 of TS 23.316 [84] are not applicable to 5G VN groups: members of the 5G VN groups may receive any multicast traffic associated with the (DNN, S-NSSAI) of the 5G VN group.”
@test
def t_vn_a_member_receives_any_multicast_group_without_a_join_or_an_access_list():
    a = Member(0xc021, '127.0.0.41', 0x4101, '10.46.0.11')
    b = Member(0xc022, '127.0.0.42', 0x4201, '10.46.0.12')
    try:
        for group in ('224.0.0.9', '232.9.9.9', '239.255.1.1'):
            I.from_ue(a.teid, udp('10.46.0.11', group))
            assert len(packets(b)) == 1, 'the member does not receive the group %s' % group
            assert not packets(a)
    finally:
        a.close()
        b.close()


# TS 23.501 V19.9.0 clause 5.8.2.13.3.2: “There is no support for forwarding a broadcast/multicast packet with source address not known to SMF/UPF.”
@test
def t_vn_a_broadcast_or_multicast_packet_from_an_unknown_source_is_not_forwarded():
    a = Member(0xc031, '127.0.0.41', 0x4101, '10.46.0.11')
    b = Member(0xc032, '127.0.0.42', 0x4201, '10.46.0.12')
    try:
        for dst in ('255.255.255.255', '224.1.2.3'):
            I.from_ue(a.teid, udp('10.46.0.99', dst))       # 10.46.0.99 is no address of the UE of A
            assert not packets(a) and not packets(b), 'a packet from an unknown source address is forwarded to %s' % dst
        I.from_ue(a.teid, udp('10.46.0.11', '224.1.2.3'))
        assert len(packets(b)) == 1, 'the packet of the UE itself is not forwarded'
    finally:
        a.close()
        b.close()


# TS 29.244 V19.6.0 clause 5.23.1: “If more than one 5G VN group has to be supported, the Network Instance set to a value representing the 5G VN group is used in addition to the UPF internal interface to enable isolation of the 5G VN group communication during the packet detection and forwarding process.”
@test
def t_vn_the_network_instance_keeps_the_groups_apart():
    a = Member(0xc041, '127.0.0.41', 0x4101, '10.46.0.11', group='vn.group1')
    b = Member(0xc042, '127.0.0.42', 0x4201, '10.46.0.12', group='vn.group2')
    c = Member(0xc043, '127.0.0.43', 0x4301, '10.46.0.13', group='vn.group1')
    try:
        I.from_ue(a.teid, udp('10.46.0.11', '224.1.2.3'))
        assert not packets(b), 'a member of another group receives the multicast packet'
        assert len(packets(c)) == 1, 'a member of the same group does not'
        I.from_ue(a.teid, udp('10.46.0.11', '10.46.0.12'))
        assert not packets(b), 'a member of another group receives the unicast packet'
    finally:
        a.close()
        b.close()
        c.close()


# TS 29.244 V19.6.0 clause 5.23.2: “Additionally, if the N19-based forwarding applies, the SMF shall not configure the group-level N4 Session to forward 5G VN group communication traffic to N6.”
# TS 23.501 V19.9.0 clause 5.8.2.13.0: “In the case of N19-based forwarding is not applied for a 5G VN group, group level N4 session is not required.”
@test
def t_vn_a_packet_for_an_address_of_no_member_is_dropped_and_the_traffic_not_for_the_group_is_not_copied():
    a = Member(0xc051, '127.0.0.41', 0x4101, '10.46.0.11')
    b = Member(0xc052, '127.0.0.42', 0x4201, '10.46.0.12')
    try:
        I.from_ue(a.teid, udp('10.46.0.11', '10.46.0.77'))      # in the group subnet, no member has it
        I.from_ue(a.teid, udp('10.46.0.11', '203.0.113.5'))     # not for the group: the default UL PDR, to N6
        assert not packets(a) and not packets(b), 'a packet reaches a member that is not for it'
    finally:
        a.close()
        b.close()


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
