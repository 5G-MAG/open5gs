"""PFCP-level tests of the IPTV service of the UPF (TS 29.244 V19.6.0 clause 5.25): the IGMP and the MLD messages of the UE end in the UPF,
which keeps the IP multicast groups the PFCP session has joined and replicates the downlink IP multicast traffic to the sessions
that have joined.

Cases of board 84: d4f7ba6069ca (card 857: the downlink PDRs of different PFCP sessions that have the same IP multicast address overlap, and the UPF looks up the PDRs of the other sessions too, so that each session that joined gets a copy), 311b5621f1d3 (card 533: the UPF replicates the downlink IP multicast traffic to each PDU session that has joined the
group and has a DL PDR for it), a2a3801342e1 (card 533: the UPF adds the PDU session to, and removes it from, the DL replication tree of
an IP multicast flow) and 8098b1dcfaac (card 778: the report of the UPF has the multicast IP address and the source addresses of the flow).

Runs on the harness of n4mb_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the SMF side played by this
script, the NG-RAN nodes and the UEs as UDP sockets of the test. The IP multicast traffic of the N6 interface is sent to the TUN device
of the UPF (the routes of 232.0.0.0/8 and 233.0.0.0/8 and of ff3e::/16 are those of the TUN device).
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
_spec = importlib.util.spec_from_file_location('n4mb_test', os.path.join(here, 'n4mb_test.py'))
H = importlib.util.module_from_spec(_spec)
sys.modules['n4mb_test'] = H
_spec.loader.exec_module(H)

ie = H.ie
T_FTEID, T_SDF, T_FWD_PARAMS = 21, 23, 4
T_ACTIVATE_PREDEFINED = 106
T_IPMC_INFO, T_IPMC_ADDR, T_SRC_IP = 188, 191, 192
T_CREATED_PDR = 8
T_CREATE_URR, T_URR_ID, T_MEAS_METHOD, T_REP_TRIGGERS = 6, 81, 62, 37
T_USAGE_REPORT, T_UR_TRIGGER, T_JOIN_INFO, T_LEAVE_INFO = 80, 63, 189, 190
APPLY_FORW, APPLY_DROP, APPLY_IPMA, APPLY_IPMD = 0x0200, 0x0100, 0x2000, 0x4000
SRC_ACCESS, SRC_CORE = 0, 1
FILTER = sys.argv[2:]
TESTS = []

UE_IP = '10.46.0.10'
N6_SOURCE_1, N6_SOURCE_2 = '10.46.0.1', '10.46.0.2'      # addresses of the TUN device: the sources of the IP multicast traffic of N6
GROUP = '232.9.9.9'


def test(f):
    TESTS.append(f)
    return f


def setup_routes():
    """The IP multicast traffic of N6 that the test sends goes out of the TUN device, which the UPF reads."""
    for cmd in (['ip', 'route', 'add', '233.0.0.0/8', 'dev', 'ogstunt'],
                ['ip', '-6', 'addr', 'add', 'fd46::1/64', 'dev', 'ogstunt', 'nodad'],
                ['ip', '-6', 'addr', 'add', 'fd46::2/64', 'dev', 'ogstunt', 'nodad'],
                ['ip', '-6', 'route', 'add', 'ff3e::/16', 'dev', 'ogstunt']):
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


# ---- the rules ----------------------------------------------------------------------------------------------------------------

def group_ie(group, flags=None, end=None):
    """An IP Multicast Address IE (clause 8.2.137) of a group, a range of groups or any group."""
    if group is None:
        return ie(T_IPMC_ADDR, b'\x08')
    if ':' in group:
        raw = socket.inet_pton(socket.AF_INET6, group)
        endraw = socket.inet_pton(socket.AF_INET6, end) if end else b''
        return ie(T_IPMC_ADDR, bytes([0x01 | (0x04 if end else 0)]) + raw + endraw)
    raw = socket.inet_aton(group)
    endraw = socket.inet_aton(end) if end else b''
    return ie(T_IPMC_ADDR, bytes([0x02 | (0x04 if end else 0)]) + raw + endraw)


def source_ie(source):
    if ':' in source:
        return ie(T_SRC_IP, b'\x01' + socket.inet_pton(socket.AF_INET6, source))
    return ie(T_SRC_IP, b'\x02' + socket.inet_aton(source))


def mc_info(group, end=None, sources=()):
    """An IP Multicast Addressing Info IE: a group (a range, or any with None) and the sources of the flow, if any."""
    return ie(T_IPMC_INFO, [group_ie(group, end=end)] + [source_ie(s) for s in sources])


def sdf(description):
    d = description.encode()
    return ie(T_SDF, b'\x01\x00' + struct.pack('>H', len(d)) + d)


def ul_pdr(n, far_id, infos=(), proto=2, precedence=10, urr=None, predefined=()):
    """An uplink PDR that identifies the IGMP (protocol 2) or the MLD (protocol 58) messages of the UE, with the IP Multicast Addressing
    Info IEs of the groups it is for (none: any group; IEs of the Create PDR IE), and the URR that reports the joins and the leaves. With predefined, the PDR
    activates these pre-defined PDRs (Activate Predefined Rules IEs) instead of having an SDF filter."""
    pdi = [ie(H.T_SRC_IF, bytes([SRC_ACCESS])), ie(T_FTEID, b'\x05')]
    if not predefined:
        pdi.append(sdf('permit out %d from any to any' % proto))
    # the IP Multicast Addressing Info IEs of an UL PDR are IEs of the Create PDR IE, not of its PDI (Table 7.5.2.2-1)
    parts = [ie(H.T_PDR_ID, struct.pack('>H', n)), ie(H.T_PRECEDENCE, struct.pack('>I', precedence)),
             ie(H.T_PDI, pdi), ie(H.T_FAR_ID, struct.pack('>I', far_id))] + list(infos)
    parts += [ie(T_ACTIVATE_PREDEFINED, name.encode()) for name in predefined]
    if urr is not None:
        parts.append(ie(T_URR_ID, struct.pack('>I', urr)))
    return ie(H.T_CREATE_PDR, parts)


def ipmjl_urr(n, triggers=0x40):
    """A URR with the Reporting Trigger \"IP multicast join/leave\" (octet 6 of the Reporting Triggers, bit 7), measuring the volume."""
    return ie(T_CREATE_URR, [ie(T_URR_ID, struct.pack('>I', n)), ie(T_MEAS_METHOD, b'\x02'), ie(T_REP_TRIGGERS, bytes([0, triggers, 0]))])


def dl_pdr(n, far_id, infos, precedence=20):
    """A downlink PDR of the IP multicast flows of the IP Multicast Addressing Info IEs."""
    pdi = [ie(H.T_SRC_IF, bytes([SRC_CORE]))] + list(infos)
    return ie(H.T_CREATE_PDR, [ie(H.T_PDR_ID, struct.pack('>H', n)), ie(H.T_PRECEDENCE, struct.pack('>I', precedence)),
                               ie(H.T_PDI, pdi), ie(H.T_FAR_ID, struct.pack('>I', far_id))])


def control_far(n, apply):
    return ie(H.T_CREATE_FAR, [ie(H.T_FAR_ID, struct.pack('>I', n)), ie(H.T_APPLY, struct.pack('>H', apply))])


def fwd_far(n, peer, teid):
    """The FAR that forwards the downlink packets to the NG-RAN node of the PDU session over its N3 tunnel."""
    ohc = b'\x01\x00' + struct.pack('>I', teid) + socket.inet_aton(peer)
    return ie(H.T_CREATE_FAR, [ie(H.T_FAR_ID, struct.pack('>I', n)), ie(H.T_APPLY, struct.pack('>H', APPLY_FORW)),
                               ie(T_FWD_PARAMS, [ie(H.T_DST_IF, b'\x00'), ie(H.T_OHC, ohc)])])


def request(cp_seid, *rules):
    return [H.node_id(), H.fseid(cp_seid)] + list(rules)


def uplink_teid(r):
    """The TEID the UPF allocated for the uplink PDR (the F-TEID of the Created PDR)."""
    for t, v in r['ies']:
        if t == T_CREATED_PDR:
            d = dict(H.parse_ies(v))
            if T_FTEID in d:
                return struct.unpack('>I', d[T_FTEID][1:5])[0]
    raise AssertionError('no F-TEID in the Created PDR')


# ---- the packets --------------------------------------------------------------------------------------------------------------

def checksum(data):
    if len(data) % 2:
        data += b'\x00'
    s = sum(struct.unpack('>%dH' % (len(data) // 2), data))
    while s >> 16:
        s = (s & 0xffff) + (s >> 16)
    return (~s) & 0xffff


def ipv4(proto, src, dst, payload, options=b''):
    ihl = 5 + len(options) // 4
    hdr = struct.pack('>BBHHHBBH4s4s', 0x40 | ihl, 0, ihl * 4 + len(payload), 0, 0, 1, proto, 0,
                      socket.inet_aton(src), socket.inet_aton(dst)) + options
    hdr = hdr[:10] + struct.pack('>H', checksum(hdr)) + hdr[12:]
    return hdr + payload


def igmp(type_, body, group='0.0.0.0'):
    msg = struct.pack('>BBH', type_, 0, 0) + socket.inet_aton(group) + body
    return msg[:2] + struct.pack('>H', checksum(msg)) + msg[4:]


ROUTER_ALERT = b'\x94\x04\x00\x00'


def igmp_packet(type_, group, body=b'', dst=None):
    return ipv4(2, UE_IP, dst or group, igmp(type_, body, group), options=ROUTER_ALERT)


def igmp_v2_report(group):
    return igmp_packet(0x16, group)


def igmp_v2_leave(group):
    return igmp_packet(0x17, group, dst='224.0.0.2')


def igmp_v3_report(*records):
    """records: (type, group, sources)"""
    body = b''
    for rtype, group, sources in records:
        body += struct.pack('>BBH', rtype, 0, len(sources)) + socket.inet_aton(group) + b''.join(socket.inet_aton(s) for s in sources)
    msg = struct.pack('>BBHHH', 0x22, 0, 0, 0, len(records)) + body
    msg = msg[:2] + struct.pack('>H', checksum(msg)) + msg[4:]
    return ipv4(2, UE_IP, '224.0.0.22', msg, options=ROUTER_ALERT)


def ipv6(next_header, src, dst, payload, hbh=False):
    ext = b''
    if hbh:     # hop-by-hop options with the router alert option of MLD and a PadN
        ext = bytes([next_header, 0, 0x05, 0x02, 0, 0, 0x01, 0x00])
        next_header = 0
    return (struct.pack('>IHBB', 0x60000000, len(ext) + len(payload), next_header, 1) +
            socket.inet_pton(socket.AF_INET6, src) + socket.inet_pton(socket.AF_INET6, dst) + ext + payload)


def icmpv6(src, dst, body):
    msg = body[:2] + b'\x00\x00' + body[4:]
    pseudo = socket.inet_pton(socket.AF_INET6, src) + socket.inet_pton(socket.AF_INET6, dst) + struct.pack('>I3xB', len(msg), 58)
    return msg[:2] + struct.pack('>H', checksum(pseudo + msg)) + msg[4:]


UE_IP6 = 'fe80::10'


def mld_v1(type_, group):
    body = struct.pack('>BBHHH', type_, 0, 0, 0, 0) + socket.inet_pton(socket.AF_INET6, group)
    return ipv6(58, UE_IP6, group if type_ == 131 else 'ff02::2', icmpv6(UE_IP6, group if type_ == 131 else 'ff02::2', body), hbh=True)


def mld_v2_report(*records):
    body = b''
    for rtype, group, sources in records:
        body += struct.pack('>BBH', rtype, 0, len(sources)) + socket.inet_pton(socket.AF_INET6, group)
        body += b''.join(socket.inet_pton(socket.AF_INET6, s) for s in sources)
    msg = struct.pack('>BBHHH', 143, 0, 0, 0, len(records)) + body
    return ipv6(58, UE_IP6, 'ff02::16', icmpv6(UE_IP6, 'ff02::16', msg), hbh=True)


def gtpu(teid, ip_packet):
    return bytes([0x30, 255]) + struct.pack('>HI', len(ip_packet), teid) + ip_packet


def from_ue(teid, ip_packet):
    sk = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sk.bind(('127.0.0.60', 0))
    sk.sendto(gtpu(teid, ip_packet), ('127.0.0.31', 2152))
    sk.close()
    time.sleep(0.15)


def from_n6(group=GROUP, source=N6_SOURCE_1, payload=b'iptv-data'):
    """An IP multicast packet that comes from N6: sent out of the TUN device."""
    sk = socket.socket(socket.AF_INET6 if ':' in group else socket.AF_INET, socket.SOCK_DGRAM)
    if ':' in group:
        sk.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_IF, socket.if_nametoindex('ogstunt'))
        sk.bind((source, 0, 0, socket.if_nametoindex('ogstunt')))
        sk.sendto(payload, (group, 5000, 0, 0))
    else:
        sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(source))
        sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 8)
        sk.bind((source, 0))
        sk.sendto(payload, (group, 5000))
    sk.close()


def received(peer):
    return H.GtpuPeer.packets(peer)


class Ue:
    """A PFCP session of a PDU session for IPTV: the uplink PDR for IGMP and the downlink PDR of the IP multicast flows, with the NG-RAN
    node that is a peer of the test."""
    def __init__(self, cp_seid, peer_ip, n3_teid, ul=None, dl=None, ul_apply=APPLY_IPMA, extra=(), proto=2, urr=None, predefined=()):
        self.peer = H.GtpuPeer(peer_ip)
        self.cp_seid = cp_seid
        rules = [ul_pdr(1, 1, infos=ul or (), proto=proto, urr=urr, predefined=predefined), control_far(1, ul_apply),
                 dl_pdr(2, 2, dl if dl is not None else [mc_info(None)]), fwd_far(2, peer_ip, n3_teid)] + list(extra)
        if urr is not None:
            rules.append(ipmjl_urr(urr))
        self.r = H.U.establish(request(cp_seid, *rules))
        self.s = H.accepted(self.r, 'the PFCP session of the UE')
        self.teid = uplink_teid(self.r)

    def close(self):
        H.U.delete(self.s)
        self.peer.close()


def count(peer):
    return len(H.GtpuPeer.packets(peer))


# ---- the tests ----------------------------------------------------------------------------------------------------------------

# TS 29.244 V19.6.0 clause 5.25: “The following requirements shall apply for IPTV service if the UPF supports the IPTV feature (see clause 8.2.25).”
@test
def t_ipmc_the_association_response_has_the_iptv_feature():
    ies = dict(H.parse_ies(H.U.assoc_rsp[8:]))
    features = ies[43]                  # UP Function Features, clause 8.2.25
    assert len(features) >= 4, 'the UP Function Features have %d octets' % len(features)
    assert features[3] & 0x10, 'octet 8 of the UP Function Features is %#x: the IPTV flag (bit 5) is not set' % features[3]


# TS 29.244 V19.6.0 clause 5.25: “an associated FAR containing the Apply Action IE with the IPMA (IP Multicast Accept) or the IPMD (IP Multicast Deny) flag set in order to request the UPF to accept or deny the UE requests to join the corresponding IP multicast group(s);”
# TS 29.244 V19.6.0 clause 5.25: “The UPF shall add or remove the PDU session to/from the DL replication tree associated with an IP Multicast flow, when the UE request to join the IP Multicast flow is accepted or when the UE requests to leave the IP Multicast flow.”
@test
def t_d4f7ba6069ca_ipmc_a_join_that_ipma_accepts_adds_the_session_to_the_tree_and_a_leave_removes_it():
    a = Ue(0xb001, '127.0.0.41', 0x4101)
    b = Ue(0xb002, '127.0.0.42', 0x4201)
    try:
        from_n6()
        assert count(a.peer) == 0 and count(b.peer) == 0, 'a group nobody has joined is replicated'
        from_ue(a.teid, igmp_v2_report(GROUP))
        from_n6()
        got = H.GtpuPeer.packets(a.peer)
        assert len(got) == 1 and count(b.peer) == 0, 'copies: %d to the one that joined, the other has %d' % (len(got), 0)
        g = H.gtpu_parse(got[0])
        assert g['teid'] == 0x4101 and b'iptv-data' in g['tpdu'], 'the copy is %s' % g
        from_ue(b.teid, igmp_v2_report(GROUP))
        from_n6()
        assert count(a.peer) == 1 and count(b.peer) == 1, 'a copy for each session of the group'
        from_ue(a.teid, igmp_v2_leave(GROUP))
        from_n6()
        assert count(a.peer) == 0 and count(b.peer) == 1, 'a session that left still has the traffic'
        from_ue(b.teid, igmp_v2_leave(GROUP))
        from_n6()
        assert count(a.peer) == 0 and count(b.peer) == 0, 'the group is not left'
    finally:
        a.close()
        b.close()


# TS 29.244 V19.6.0 clause 5.25: “an associated FAR containing the Apply Action IE with the IPMA (IP Multicast Accept) or the IPMD (IP Multicast Deny) flag set in order to request the UPF to accept or deny the UE requests to join the corresponding IP multicast group(s);”
@test
def t_ipmc_a_join_that_ipmd_denies_is_not_added():
    a = Ue(0xb011, '127.0.0.41', 0x4101, ul_apply=APPLY_IPMD)
    try:
        from_ue(a.teid, igmp_v2_report(GROUP))
        from_n6()
        assert count(a.peer) == 0, 'a join that IPMD denies is replicated'
    finally:
        a.close()


# TS 29.244 V19.6.0 clause 7.5.2.2: “This IE may be present in an UL PDR controlling UL IGMP/MLD traffic (see 5.25).”
# TS 29.244 V19.6.0 clause 5.25: “this PDR may also contain IP Multicast Addressing Info IE(s) identifying (ranges of) IP multicast group(s); if no IP Multicast Addressing Info IE is included, the PDR is meant to match any IP multicast group.”
@test
def t_ipmc_the_uplink_pdr_is_for_the_groups_of_its_ip_multicast_addressing_info():
    # the first PDR accepts the range 232.9.9.0 to 232.9.9.255; the group 233.1.1.1 is for the second PDR, which denies it
    ul = [mc_info('232.9.9.0', end='232.9.9.255')]
    a = Ue(0xb021, '127.0.0.41', 0x4101, ul=ul, dl=[mc_info(None)])
    try:
        from_ue(a.teid, igmp_v2_report('233.1.1.1'))
        from_n6('233.1.1.1')
        assert count(a.peer) == 0, 'a group out of the range of the PDR is accepted'
        from_ue(a.teid, igmp_v2_report('232.9.9.200'))
        from_n6('232.9.9.200')
        assert count(a.peer) == 1, 'a group in the range is not'
    finally:
        a.close()


# TS 29.244 V19.6.0 clause 5.25: “When receiving downlink IP multicast traffic, the UPF shall replicate the traffic towards each PDU session that has joined the corresponding IP multicast group and that is provisioned with a DL PDR enabling the forwarding of the corresponding IP multicast traffic.”
@test
def t_ipmc_the_session_needs_a_dl_pdr_for_the_flow():
    a = Ue(0xb031, '127.0.0.41', 0x4101, dl=[mc_info('233.1.1.1')])
    try:
        from_ue(a.teid, igmp_v2_report(GROUP))
        from_n6()
        assert count(a.peer) == 0, 'the session has no DL PDR for the group and receives it'
        from_ue(a.teid, igmp_v2_report('233.1.1.1'))
        from_n6('233.1.1.1')
        assert count(a.peer) == 1, 'a group the DL PDR has is not replicated'
    finally:
        a.close()


# TS 29.244 V19.6.0 clause 7.5.2.2: “When present, this IE shall contain the source specific IP address of the DL multicast flow.”
@test
def t_ipmc_igmpv3_include_and_exclude_modes_select_the_sources():
    a = Ue(0xb041, '127.0.0.41', 0x4101)
    try:
        # INCLUDE {source 1}: only the traffic of the source 1
        from_ue(a.teid, igmp_v3_report((1, GROUP, [N6_SOURCE_1])))
        from_n6(source=N6_SOURCE_1)
        from_n6(source=N6_SOURCE_2)
        assert count(a.peer) == 1, 'INCLUDE of the source 1: the copies are not one'
        # ALLOW_NEW_SOURCES {source 2}
        from_ue(a.teid, igmp_v3_report((5, GROUP, [N6_SOURCE_2])))
        from_n6(source=N6_SOURCE_1)
        from_n6(source=N6_SOURCE_2)
        assert count(a.peer) == 2, 'both sources are allowed'
        # BLOCK_OLD_SOURCES {source 1}
        from_ue(a.teid, igmp_v3_report((6, GROUP, [N6_SOURCE_1])))
        from_n6(source=N6_SOURCE_1)
        from_n6(source=N6_SOURCE_2)
        assert count(a.peer) == 1, 'the source 1 is blocked'
        # TO_EXCLUDE {source 2}: every source but the 2
        from_ue(a.teid, igmp_v3_report((4, GROUP, [N6_SOURCE_2])))
        from_n6(source=N6_SOURCE_1)
        from_n6(source=N6_SOURCE_2)
        assert count(a.peer) == 1, 'EXCLUDE of the source 2: the copies are not one'
        # TO_INCLUDE {}: the leave
        from_ue(a.teid, igmp_v3_report((3, GROUP, [])))
        from_n6(source=N6_SOURCE_1)
        assert count(a.peer) == 0, 'the group is not left'
    finally:
        a.close()


# TS 29.244 V19.6.0 clause 5.25: “This requires the UPF (PSA) to support:” “terminating and managing IGMP or MLD messages received from the UE;”
@test
def t_ipmc_a_message_that_is_not_valid_is_not_taken():
    a = Ue(0xb051, '127.0.0.41', 0x4101)
    try:
        bad = bytearray(igmp_v2_report(GROUP))
        bad[-1] ^= 0xff     # the checksum of the IGMP message no longer holds
        from_ue(a.teid, bytes(bad))
        from_n6()
        assert count(a.peer) == 0, 'a message with a wrong checksum is taken'
        from_ue(a.teid, igmp_v2_report('224.0.0.251'))      # a group of the local network control is not routed
        from_n6('224.0.0.251')
        assert count(a.peer) == 0, 'a group of the local network control is replicated'
    finally:
        a.close()


# TS 29.244 V19.6.0 clause 5.25: “- with a pre-defined PDR matching traffic with IPv6 Next Header type value 58 and ICMP Field Type value 131 or 143, for MLD traffic.”
@test
def t_ipmc_mld_v1_and_v2_join_and_leave():
    g6 = 'ff3e::1234'
    a = Ue(0xb061, '127.0.0.41', 0x4101, proto=58, dl=[mc_info(None), mc_info('ff3e::1234')])
    try:
        from_ue(a.teid, mld_v1(131, g6))
        from_n6(g6, source='fd46::1')
        assert count(a.peer) == 1, 'an MLDv1 report does not join the group'
        from_ue(a.teid, mld_v1(132, g6))
        from_n6(g6, source='fd46::1')
        assert count(a.peer) == 0, 'an MLDv1 done does not leave it'
        from_ue(a.teid, mld_v2_report((1, g6, ['fd46::2'])))
        from_n6(g6, source='fd46::1')
        from_n6(g6, source='fd46::2')
        assert count(a.peer) == 1, 'an MLDv2 report of the source fd46::2: the copies are not one'
        from_ue(a.teid, mld_v2_report((3, g6, [])))
        from_n6(g6, source='fd46::2')
        assert count(a.peer) == 0, 'an MLDv2 TO_INCLUDE with no source does not leave it'
    finally:
        a.close()


# TS 29.244 V19.6.0 clause 5.25: “The UPF shall add or remove the PDU session to/from the DL replication tree associated with an IP Multicast flow, when the UE request to join the IP Multicast flow is accepted or when the UE requests to leave the IP Multicast flow.”
@test
def t_ipmc_the_session_that_is_deleted_leaves_the_groups():
    a = Ue(0xb071, '127.0.0.41', 0x4101)
    b = Ue(0xb072, '127.0.0.42', 0x4201)
    try:
        from_ue(a.teid, igmp_v2_report(GROUP))
        from_ue(b.teid, igmp_v2_report(GROUP))
        a.close()
        from_n6()
        assert count(b.peer) == 1, 'the other session lost the traffic'
        assert H.U.alive(), 'the UPF stopped at the deletion of a session that is in a group'
        a = Ue(0xb073, '127.0.0.41', 0x4101)
        from_n6()
        assert count(a.peer) == 0, 'a new session has the groups of the one that was deleted'
    finally:
        a.close()
        b.close()


def flows_of(info):
    """The IP Multicast Address and the Source IP Addresses of a Join or Leave IP Multicast Information IE, as text."""
    out = []
    for t, v in H.parse_ies(info):
        if t == T_IPMC_ADDR:
            out.append(('group', socket.inet_ntop(socket.AF_INET6 if v[0] & 1 else socket.AF_INET, v[1:])))
        elif t == T_SRC_IP:
            out.append(('source', socket.inet_ntop(socket.AF_INET6 if v[0] & 1 else socket.AF_INET, v[1:])))
    return out


def next_usage_report(ue, timeout=3):
    """The Usage Report of the next Session Report Request of the session, or None: the Usage Report Trigger octets, the flows joined
    and the flows left (each as the list of its IP Multicast Address and its Source IP Addresses)."""
    got = H.session_report(ue.s, timeout)
    if got is None:
        return None
    seid, ies = got
    assert seid == ue.cp_seid, 'the report is for the SEID %x' % seid
    reports = [H.parse_ies(v) for t, v in ies if t == T_USAGE_REPORT]
    assert len(reports) == 1, '%d Usage Reports' % len(reports)
    trigger = [v for t, v in reports[0] if t == T_UR_TRIGGER][0]
    return trigger, [flows_of(v) for t, v in reports[0] if t == T_JOIN_INFO], [flows_of(v) for t, v in reports[0] if t == T_LEAVE_INFO]


# TS 29.244 V19.6.0 clause 5.25: “Additionally, the SMF may provision a URR, associated with the UL PDR controlling the IGMP or MLD traffic, with a Reporting trigger set to "IP multicast join/leave" to request the UPF to report to the SMF when it adds or remove the PDU session to/from the DL replication tree associated with an IP Multicast flow. Corresponding reports shall contain the Multicast IP address of the DL multicast flow and, if available, the Source specific IP address(es) of the DL IP multicast flow.”
@test
def t_49d57d11f8eb_ipmc_a_urr_with_the_ipmjl_trigger_reports_the_flows_joined_and_left():
    a = Ue(0xb081, '127.0.0.41', 0x4101, urr=1)
    plain = Ue(0xb082, '127.0.0.42', 0x4201)
    s1, s2 = [('source', N6_SOURCE_1), ('source', N6_SOURCE_2)]
    try:
        from_ue(a.teid, igmp_v3_report((3, GROUP, [N6_SOURCE_1, N6_SOURCE_2])))
        got = next_usage_report(a)
        assert got is not None, 'no report of the join'
        trigger, joins, leaves = got
        assert trigger[2] & 0x04, 'the Usage Report Trigger %s has not IPMJL' % trigger.hex()
        assert joins == [[('group', GROUP), s1, s2]] and not leaves, 'joins %s leaves %s' % (joins, leaves)
        # the same flows again: the replication tree is as it was, nothing is reported
        from_ue(a.teid, igmp_v3_report((3, GROUP, [N6_SOURCE_1, N6_SOURCE_2])))
        assert next_usage_report(a, 1) is None, 'a join of the flows that the session has is reported'
        # the leave
        from_ue(a.teid, igmp_v3_report((3, GROUP, [])))
        got = next_usage_report(a)
        assert got is not None, 'no report of the leave'
        assert got[2] == [[('group', GROUP), s1, s2]] and not got[1], 'joins %s leaves %s' % (got[1], got[2])
        # a join of any source has the group and no source
        from_ue(a.teid, igmp_v2_report(GROUP))
        got = next_usage_report(a)
        assert got is not None and got[1] == [[('group', GROUP)]] and not got[2], 'any source: %s' % (got,)
        # the session whose uplink PDR has no such URR is not reported
        from_ue(plain.teid, igmp_v2_report(GROUP))
        assert next_usage_report(plain, 1) is None, 'a session with no URR sends a report'
    finally:
        a.close()
        plain.close()


# TS 29.244 V19.6.0 clause 8.2.19: “- Bit 7 – IPMJL (IP Multicast Join/Leave): when set to "1", this indicates a request for reporting when the UPF adds or removes the PDU session to/from the DL replication tree associated with an IP multicast flow.”
# Octet 6 of the Reporting Triggers: with bit 7 set the join is reported; with every other bit of the octet set and bit 7 clear it is not.
@test
def t_1e5beeb6a5c5_ipmc_the_reporting_trigger_is_bit_7_of_octet_6():
    original = ipmjl_urr
    globals()['ipmjl_urr'] = lambda n, triggers=0xbf: original(n, 0xbf)
    try:
        other = Ue(0xb091, '127.0.0.43', 0x4301, urr=1)
    finally:
        globals()['ipmjl_urr'] = original
    ue = Ue(0xb092, '127.0.0.44', 0x4401, urr=1)
    try:
        from_ue(other.teid, igmp_v2_report(GROUP))
        assert next_usage_report(other, 1) is None, 'a URR without bit 7 of octet 6 reports a join'
        from_ue(ue.teid, igmp_v2_report(GROUP))
        got = next_usage_report(ue)
        assert got is not None and got[1] == [[('group', GROUP)]], 'a URR with bit 7 of octet 6 does not report the join: %s' % (got,)
    finally:
        other.close()
        ue.close()


# ---- the pre-defined PDRs (clause 5.19) that the IGMP and MLD PDRs of clause 5.25 use ------------------------------------------------

# TS 29.244 V19.6.0 clause 8.2.25: “The UP function supports the Activation and Deactivation of Pre-defined PDRs (see clause 5.19).”
@test
def t_ipmc_the_association_response_has_the_adpdp_feature():
    ies = dict(H.parse_ies(H.U.assoc_rsp[8:]))
    features = ies[43]                  # UP Function Features, clause 8.2.25
    assert len(features) >= 3, 'the UP Function Features have %d octets' % len(features)
    assert features[2] & 0x02, 'octet 7 of the UP Function Features is %#x: the ADPDP flag (bit 2) is not set' % features[2]


# TS 29.244 V19.6.0 clause 5.25: “- with a pre-defined PDR matching traffic with IPv6 Next Header type value 58 and ICMP Field Type value 131 or 143, for MLD traffic.”
@test
def t_ipmc_a_pdr_with_the_predefined_mld_pdr_takes_the_mld_messages_and_not_the_igmp_ones():
    g6 = 'ff3e::1234'
    a = Ue(0xb101, '127.0.0.41', 0x4101, predefined=['mld'], dl=[mc_info(None), mc_info(g6)])
    try:
        from_ue(a.teid, igmp_v2_report(GROUP))
        from_n6()
        assert count(a.peer) == 0, 'an IGMP report joins through a PDR that has the pre-defined PDR of MLD'
        from_ue(a.teid, mld_v1(131, g6))
        from_n6(g6, source='fd46::1')
        assert count(a.peer) == 1, 'an MLDv1 report (type 131) does not join through the pre-defined PDR of MLD'
        from_ue(a.teid, mld_v2_report((3, g6, [])))
        from_n6(g6, source='fd46::1')
        assert count(a.peer) == 0, 'an MLDv2 report (type 143) is not taken through the pre-defined PDR of MLD'
        from_ue(a.teid, mld_v2_report((2, g6, [])))
        from_n6(g6, source='fd46::1')
        assert count(a.peer) == 1, 'an MLDv2 report (type 143) does not join through the pre-defined PDR of MLD'
    finally:
        a.close()


# TS 29.244 V19.6.0 clause 5.25: “- with a PDI containing an SDF filter with a Flow Description identifying packets with IP Protocol number of 2, or with a pre-defined PDR matching the same, for IGMP traffic;”
@test
def t_ipmc_a_pdr_with_the_predefined_igmp_pdr_takes_the_igmp_messages():
    a = Ue(0xb111, '127.0.0.41', 0x4101, predefined=['igmp'])
    try:
        from_ue(a.teid, igmp_v2_report(GROUP))
        from_n6()
        assert count(a.peer) == 1, 'an IGMP report does not join through the pre-defined PDR of IGMP'
        from_ue(a.teid, mld_v1(131, 'ff3e::1234'))
        from_n6('ff3e::1234', source='fd46::1')
        assert count(a.peer) == 0, 'an MLD report is taken by the pre-defined PDR of IGMP'
    finally:
        a.close()


# TS 29.244 V19.6.0 clause 5.19: “A pre-defined PDR shall be configured in the UP function before it can be activated in a PFCP session.”
@test
def t_ipmc_a_predefined_pdr_that_is_not_configured_is_refused():
    peer = H.GtpuPeer('127.0.0.41')
    try:
        rules = [ul_pdr(1, 1, predefined=['not-configured']), control_far(1, APPLY_IPMA)]
        r = H.U.establish(request(0xb121, *rules))
        assert H.cause(r) == 73, 'the cause is %s, not 73 (Rule creation/modification Failure)' % H.cause(r)
        assert H.offending(r) == T_ACTIVATE_PREDEFINED, 'the offending IE is %s, not 106' % H.offending(r)
    finally:
        peer.close()


def main():
    H.U = H.Upf()
    setup_routes()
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
