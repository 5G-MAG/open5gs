"""PFCP-level tests of the transport protocol of the PTP instance of the NW-TT of the UPF (case 8d4ebd368a00). The TSN AF or TSCTSF configures the
NW-TT with a User Plane Node Management Information Container (UMIC, TS 29.244 V19.6.0 clause 5.26.3.1) that the SMF puts in the TSC
Management Information IE of a PFCP Session Modification Request; the content is the MANAGE USER PLANE NODE COMMAND message of TS 24.539 V19.3.0,
and the answer, the MANAGE USER PLANE NODE COMPLETE message, goes in the UMIC of the PFCP Session Modification Response.

Runs on the harness of n4mb_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the SMF side played by this script.
"""
import importlib.util
import os
import socket
import struct
import sys

sys.dont_write_bytecode = True
here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('n4mb_test', os.path.join(here, 'n4mb_test.py'))
H = importlib.util.module_from_spec(_spec)
sys.modules['n4mb_test'] = H
_spec.loader.exec_module(H)

ie = H.ie
T_TSC_MGMT_REQ, T_TSC_MGMT_RSP, T_UMIC, T_FTEID, T_PDN_TYPE = 199, 200, 266, 21, 113
FILTER = sys.argv[2:]
TESTS = []

NW_TT = "  nw_tt:\n    ptp:\n      transport_types: [ethernet, udp_ipv4]\n"
NW_TT_ALL = "  nw_tt:\n    ptp: {}\n"

# the message identities, the operation codes and the parameter names of TS 24.539
COMMAND, COMPLETE = 0x01, 0x02
GET_CAPABILITIES, READ, SET = 0x01, 0x02, 0x03
SUPPORTED_TRANSPORT_TYPES, PTP_INSTANCE_SPECIFICATION, USER_PLANE_NODE_ADDRESS = 0x0075, 0x007c, 0x0001
CAPABILITY_IEI, STATUS_IEI, UPDATE_RESULT_IEI = 0x70, 0x71, 0x72
TRANSPORT_TYPE, GRANDMASTER_ENABLED = 0x0002, 0x0003
IPV4, IPV6, ETHERNET = 0, 1, 2
CAUSE_NOT_SUPPORTED, CAUSE_INVALID_VALUE = 1, 2


def test(f):
    TESTS.append(f)
    return f


def command(*operations):
    body = b''.join(operations)
    return bytes([COMMAND]) + struct.pack('>H', len(body)) + body


def op_get_capabilities():
    return bytes([GET_CAPABILITIES])


def op_read(name):
    return bytes([READ]) + struct.pack('>H', name)


def op_set(name, value):
    return bytes([SET]) + struct.pack('>HH', name, len(value)) + value


def ptp_instance(instance_id, *parameters):
    """A PTP instance of the PTP instance list (clause 9.15): the length, the instance ID and the parameters (name, length of one octet, value)."""
    body = struct.pack('>H', instance_id) + b''.join(struct.pack('>HB', name, len(value)) + value for name, value in parameters)
    return struct.pack('>H', len(body)) + body


def complete_of(message):
    """The IEs of a MANAGE USER PLANE NODE COMPLETE message: {iei: contents}."""
    assert message[0] == COMPLETE, 'message identity %#x' % message[0]
    ies, off = {}, 1
    while off < len(message):
        iei, length = message[off], struct.unpack('>H', message[off + 1:off + 3])[0]
        ies[iei] = message[off + 3:off + 3 + length]
        off += 3 + length
    return ies


def status_of(contents):
    """The IE of the parameters that were read: ({name: value}, {name: cause})."""
    count, off, values, errors = contents[0], 1, {}, {}
    for _ in range(count):
        name, length = struct.unpack('>HH', contents[off:off + 4])
        values[name] = contents[off + 4:off + 4 + length]
        off += 4 + length
    while off < len(contents):
        errors[struct.unpack('>H', contents[off:off + 2])[0]] = contents[off + 2]
        off += 3
    return values, errors


def update_of(contents):
    """The IE of the parameters that were set: ({name: value}, {name: cause})."""
    count, off, values, errors = contents[0], 1, {}, {}
    for _ in range(count):
        name, length = struct.unpack('>HB', contents[off:off + 3])
        values[name] = contents[off + 3:off + 3 + length]
        off += 3 + length
    while off < len(contents):
        errors[struct.unpack('>H', contents[off:off + 2])[0]] = contents[off + 2]
        off += 3
    return values, errors


def establish(cp_seid):
    ul = [ie(H.T_PDR_ID, struct.pack('>H', 1)), ie(H.T_PRECEDENCE, struct.pack('>I', 100)),
          ie(H.T_PDI, [ie(H.T_SRC_IF, b'\x00'), ie(T_FTEID, b'\x05')]), ie(H.T_FAR_ID, struct.pack('>I', 1))]
    far = ie(H.T_CREATE_FAR, [ie(H.T_FAR_ID, struct.pack('>I', 1)), ie(H.T_APPLY, struct.pack('>H', 0x0200)),
                              ie(4, [ie(H.T_DST_IF, b'\x01')])])
    return H.U.establish([H.node_id(), H.fseid(cp_seid), ie(H.T_CREATE_PDR, ul), far, ie(T_PDN_TYPE, b'\x01')])


def manage(s, message):
    """The UMIC of the Session Modification Response to a MANAGE USER PLANE NODE COMMAND, or None when there is none."""
    m = H.modify(s, ie(T_TSC_MGMT_REQ, ie(T_UMIC, message)))
    assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'modification: %s' % (H.cause(m) if m else None)
    for t, v in m['ies']:
        if t == T_TSC_MGMT_RSP:
            for t2, v2 in H.parse_ies(v):
                if t2 == T_UMIC:
                    return v2
    return None


class Nwtt:
    def __init__(self, config):
        H.U.restart(extra_upf=config)
        self.s = H.accepted(establish(0xe101), 'the session')

    def close(self):
        H.U.delete(self.s)


# ---- the tests ----------------------------------------------------------------------------------------------------------------

@test
def t_ptp_a_upf_without_the_nw_tt_has_no_tscu_feature_and_does_not_answer():
    H.U.restart()
    assert not (dict(H.parse_ies(H.U.assoc_rsp[8:]))[43][3] & 0x40), 'TSCU is set with no NW-TT'
    s = H.accepted(establish(0xe100), 'the session')
    try:
        assert manage(s, command(op_get_capabilities())) is None, 'an answer without the NW-TT'
    finally:
        H.U.delete(s)


@test
def t_ptp_the_upf_with_the_nw_tt_has_the_tscu_feature():
    n = Nwtt(NW_TT)
    try:
        assert dict(H.parse_ies(H.U.assoc_rsp[8:]))[43][3] & 0x40, 'octet 8 of the UP Function Features: TSCU (bit 7) is not set'
    finally:
        n.close()


# TS 24.539 V19.3.0 clause 6.3.1.3: “if the operation code is "get capabilities", include the list of User plane node management parameters supported by the NW-TT in the User plane node management capability IE of the MANAGE USER PLANE NODE COMPLETE message;”
@test
def t_ptp_get_capabilities_lists_the_transport_types_and_the_ptp_instance_specification():
    n = Nwtt(NW_TT)
    try:
        ies = complete_of(manage(n.s, command(op_get_capabilities())))
        names = [struct.unpack('>H', ies[CAPABILITY_IEI][i:i + 2])[0] for i in range(0, len(ies[CAPABILITY_IEI]), 2)]
        assert SUPPORTED_TRANSPORT_TYPES in names and PTP_INSTANCE_SPECIFICATION in names, 'capability names: %s' % names
    finally:
        n.close()


# TS 24.539 V19.3.0 clause 9.5B: “the User plane node parameter value field contains an enumeration of supported transport types as defined in IEEE Std 1588-2019 [11] Annexes C, D and E, with transport type "IPv4" encoded as "00000000", transport type "IPv6" encoded as "00000001" and transport type "Ethernet" encoded as "00000010".”
@test
def t_ptp_the_supported_transport_types_are_the_three_of_the_clause_or_the_ones_configured():
    n = Nwtt(NW_TT_ALL)
    try:
        values, errors = status_of(complete_of(manage(n.s, command(op_read(SUPPORTED_TRANSPORT_TYPES))))[STATUS_IEI])
        assert not errors and sorted(values[SUPPORTED_TRANSPORT_TYPES]) == [IPV4, IPV6, ETHERNET], 'default: %s %s' % (values, errors)
    finally:
        n.close()
    n = Nwtt(NW_TT)
    try:
        values, errors = status_of(complete_of(manage(n.s, command(op_read(SUPPORTED_TRANSPORT_TYPES))))[STATUS_IEI])
        assert not errors and sorted(values[SUPPORTED_TRANSPORT_TYPES]) == [IPV4, ETHERNET], 'configured: %s %s' % (values, errors)
    finally:
        n.close()


# TS 23.501 V19.9.0 clause K.2.2.6: “The PTP instance shall be configured to use one of the following transport protocols:”
# TS 24.539 V19.3.0 clause 9.15: “the PTP instance parameter value field indicates the transport type to use as defined in 3GPP TS 23.501 [2] clause 5.28.3.1, with transport type "IPv4" encoded as "00000000", transport type "IPv6" encoded as "00000001" and transport type "Ethernet" encoded as "00000010".”
@test
def t_ptp_a_ptp_instance_is_configured_with_a_transport_type_and_reads_it_back():
    n = Nwtt(NW_TT_ALL)
    try:
        for kind in (ETHERNET, IPV6, IPV4):
            spec = ptp_instance(1, (TRANSPORT_TYPE, bytes([kind])))
            values, errors = update_of(complete_of(manage(n.s, command(op_set(PTP_INSTANCE_SPECIFICATION, spec))))[UPDATE_RESULT_IEI])
            assert not errors and values == {PTP_INSTANCE_SPECIFICATION: spec}, 'set %d: %s %s' % (kind, values, errors)
            values, errors = status_of(complete_of(manage(n.s, command(op_read(PTP_INSTANCE_SPECIFICATION))))[STATUS_IEI])
            assert not errors and values[PTP_INSTANCE_SPECIFICATION] == spec, 'read back %d: %s %s' % (kind, values, errors)
        # a second instance, kept apart
        two = ptp_instance(2, (TRANSPORT_TYPE, bytes([ETHERNET])))
        manage(n.s, command(op_set(PTP_INSTANCE_SPECIFICATION, two)))
        values, errors = status_of(complete_of(manage(n.s, command(op_read(PTP_INSTANCE_SPECIFICATION))))[STATUS_IEI])
        assert values[PTP_INSTANCE_SPECIFICATION] == ptp_instance(1, (TRANSPORT_TYPE, bytes([IPV4]))) + two, 'two instances: %s' % values
    finally:
        n.close()


@test
def t_ptp_a_transport_type_that_is_not_one_of_the_three_or_not_supported_is_refused_and_nothing_changes():
    n = Nwtt(NW_TT)
    try:
        good = ptp_instance(1, (TRANSPORT_TYPE, bytes([ETHERNET])))
        manage(n.s, command(op_set(PTP_INSTANCE_SPECIFICATION, good)))
        for bad, why in ((5, 'a value that is none of the three'), (IPV6, 'a transport type that the NW-TT does not support')):
            values, errors = update_of(complete_of(manage(n.s, command(op_set(PTP_INSTANCE_SPECIFICATION, ptp_instance(1, (TRANSPORT_TYPE, bytes([bad]))))))) [UPDATE_RESULT_IEI])
            assert not values and errors == {PTP_INSTANCE_SPECIFICATION: CAUSE_INVALID_VALUE}, '%s: %s %s' % (why, values, errors)
        values, errors = status_of(complete_of(manage(n.s, command(op_read(PTP_INSTANCE_SPECIFICATION))))[STATUS_IEI])
        assert values[PTP_INSTANCE_SPECIFICATION] == good, 'the instance changed: %s' % values
    finally:
        n.close()


@test
def t_ptp_a_parameter_that_the_nw_tt_does_not_have_gets_the_cause_not_supported():
    n = Nwtt(NW_TT)
    try:
        values, errors = status_of(complete_of(manage(n.s, command(op_read(USER_PLANE_NODE_ADDRESS))))[STATUS_IEI])
        assert not values and errors == {USER_PLANE_NODE_ADDRESS: CAUSE_NOT_SUPPORTED}, 'read: %s %s' % (values, errors)
        spec = ptp_instance(3, (GRANDMASTER_ENABLED, b'\x01'))
        values, errors = update_of(complete_of(manage(n.s, command(op_set(PTP_INSTANCE_SPECIFICATION, spec))))[UPDATE_RESULT_IEI])
        assert not values and errors == {PTP_INSTANCE_SPECIFICATION: CAUSE_NOT_SUPPORTED}, 'set of an instance parameter that is not held: %s %s' % (values, errors)
    finally:
        n.close()


# ---- the PTP instance against a simulated grandmaster ------------------------------------------------------------------------------
#
# The PTP port of the NW-TT is the veth end v0 (upf.nw_tt.ptp.interface); the simulated grandmaster is the other end v1. Its clock is
# the clock of the host plus GM_OFFSET, so that the offset the UPF computes from the master is known: -GM_OFFSET, and the path delay is the
# one of the veth pair (a few tens of microseconds).

import re
import time

GM_OFFSET = 5_250_000_000       # ns: the grandmaster is 5.25 s ahead of the clock of the UPF
SYNC, DELAY_REQ, FOLLOW_UP, DELAY_RESP, ANNOUNCE = 0x0, 0x1, 0x8, 0x9, 0xB
PTP_MAC = bytes.fromhex('011b19000000')
GROUP4, GROUP6, EVENT_PORT, GENERAL_PORT = '224.0.1.129', 'ff0e::181', 319, 320
NW_TT_PTP = ("  nw_tt:\n    ptp:\n      transport_types: [ethernet, udp_ipv4, udp_ipv6]\n      interface: v0\n"
             "      delay_req_interval_ms: 100\n")
GM_A = bytes.fromhex('0a0000fffe000001') + b'\x00\x01'      # the port identity of a simulated grandmaster
GM_B = bytes.fromhex('0b0000fffe000002') + b'\x00\x01'


def mac_of(dev):
    """The MAC address of the device in this network namespace (/sys shows the one of the host)."""
    import fcntl
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sk:
        return fcntl.ioctl(sk.fileno(), 0x8927, struct.pack('256s', dev.encode()))[18:24]     # SIOCGIFHWADDR


def ptp_timestamp(ns):
    sec, nsec = divmod(ns, 1_000_000_000)
    return struct.pack('>HII', sec >> 32, sec & 0xffffffff, nsec)


def ptp_header(kind, length, domain, seq, port, flags=0, control=5, log=0x7f):
    return (bytes([kind, 2]) + struct.pack('>HBBH', length, domain, 0, flags) + bytes(8) + bytes(4) + port +
            struct.pack('>HBb', seq, control, log))


def announce_msg(port, domain=0, seq=0, priority1=128, log=0):
    body = bytes(10) + struct.pack('>HBBBBHB', 37, 0, priority1, 248, 0xfe, 0xffff, 128) + port[:8] + struct.pack('>HB', 0, 0xa0)
    return ptp_header(ANNOUNCE, 34 + len(body), domain, seq, port, flags=0, control=5, log=log) + body


def sync_msg(port, domain, seq):
    return ptp_header(SYNC, 44, domain, seq, port, flags=0x0200, control=0, log=-3) + bytes(10)


def follow_up_msg(port, domain, seq, t1):
    return ptp_header(FOLLOW_UP, 44, domain, seq, port, control=2, log=-3) + ptp_timestamp(t1)


def delay_resp_msg(port, domain, seq, t4, requesting):
    return ptp_header(DELAY_RESP, 54, domain, seq, port, control=3, log=0) + ptp_timestamp(t4) + requesting


class Grandmaster:
    """The simulated grandmaster on v1: sends Announce, Sync and Follow_Up and answers the Delay_Req of the UPF with its own clock."""
    def __init__(self, transport):
        self.transport = transport
        self.mac = mac_of('v1')
        self.requests = []          # what the UPF sent: (frame or datagram, destination)
        self.seq = 0
        if transport == ETHERNET:
            self.ev = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x88F7))
            self.ev.bind(('v1', 0x88F7))
            self.gen = self.ev
        else:
            v6 = transport == IPV6
            if not v6:
                # the address of v0 is a local one: let v1 accept it as the source of what arrives from the UPF
                import subprocess
                subprocess.run(['sysctl', '-q', '-w', 'net.ipv4.conf.v1.rp_filter=0', 'net.ipv4.conf.v1.accept_local=1'], check=True)
            self.ev, self.gen = [socket.socket(socket.AF_INET6 if v6 else socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2)]
            for sk, port in ((self.ev, EVENT_PORT), (self.gen, GENERAL_PORT)):
                sk.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                sk.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b'v1')
                if v6:
                    ifindex = socket.if_nametoindex('v1')
                    sk.bind((GROUP6, port, 0, ifindex))
                    sk.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_JOIN_GROUP, socket.inet_pton(socket.AF_INET6, GROUP6) + struct.pack('@I', ifindex))
                    sk.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_IF, ifindex)
                    sk.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_LOOP, 0)
                else:
                    sk.bind((GROUP4, port))
                    sk.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(GROUP4) + socket.inet_aton(NEIGHBOR))
                    sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(NEIGHBOR))
                    sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
                    sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 0)

    def close(self):
        self.ev.close()
        if self.gen is not self.ev:
            self.gen.close()

    def send(self, msg, event):
        if self.transport == ETHERNET:
            self.ev.send(PTP_MAC + self.mac + b'\x88\xf7' + msg)
        else:
            sk, port = (self.ev, EVENT_PORT) if event else (self.gen, GENERAL_PORT)
            if self.transport == IPV6:
                sk.sendto(msg, (GROUP6, port, 0, socket.if_nametoindex('v1')))
            else:
                sk.sendto(msg, (GROUP4, port))

    def receive_delay_req(self, port, domain, offset, answer=True, timeout=0.05, extra=0, stray=False):
        """The Delay_Req that the UPF sent, answered with the clock of this grandmaster; None when there is none."""
        import select
        socks = [self.ev] if self.gen is self.ev else [self.ev]
        ready, _, _ = select.select(socks, [], [], timeout)
        if not ready:
            return None
        if self.transport == ETHERNET:
            frame, addr = self.ev.recvfrom(2048)
            if addr[2] == socket.PACKET_OUTGOING:
                return None
            msg, where = frame[14:], (frame[:6], frame[6:12], frame[12:14])
        else:
            msg, addr = self.ev.recvfrom(2048)
            where = addr
        t4 = time.time_ns() + offset + extra
        if len(msg) < 44 or msg[0] & 15 != DELAY_REQ:
            return None
        self.requests.append((msg, where))
        seq = struct.unpack('>H', msg[30:32])[0]
        if answer:
            if stray:
                # an answer to a request of another port, with the same sequence id and a time that is a second off: not for this port
                self.send(delay_resp_msg(port, domain, seq, t4 + 1_000_000_000, bytes.fromhex('0c0000fffe0000030001')), False)
            self.send(delay_resp_msg(port, domain, seq, t4, msg[20:30]), False)
        return msg, where

    def run(self, seconds, port=GM_A, domain=0, offset=GM_OFFSET, announces=True, priority1=128, announce_log=0, answer=True, extra=0,
            stray=False):
        """Announce, Sync and Follow_Up every 100 ms for \\p seconds, and the answers to the Delay_Req of the UPF."""
        end, next_msg = time.time() + seconds, 0
        while time.time() < end:
            if time.time() >= next_msg:
                if announces and self.seq % 4 == 0:
                    self.send(announce_msg(port, domain, self.seq // 4, priority1, announce_log), False)
                t1 = time.time_ns() + offset
                self.send(sync_msg(port, domain, self.seq), True)
                if stray:
                    # a Follow_Up of another Sync, a second off: not the one of this Sync
                    self.send(follow_up_msg(port, domain, (self.seq + 1000) & 0xffff, t1 + 1_000_000_000), False)
                self.send(follow_up_msg(port, domain, self.seq, t1), False)
                self.seq += 1
                next_msg = time.time() + 0.1
            self.receive_delay_req(port, domain, offset, answer, extra=extra, stray=stray)


def offsets_in(log):
    """(offset, mean path delay) of the lines the UPF logs for the PTP instance."""
    return [(int(a), int(b)) for a, b in re.findall(r'offsetFromMaster (-?\d+) ns, meanPathDelay (-?\d+) ns', log)]


class PtpUpf:
    def __init__(self, transport, config=NW_TT_PTP, instance=1):
        H.U.restart(extra_upf=config)
        self.start = len(H.U.log_text())            # the log of an earlier run of the UPF is in the file as well
        self.s = H.accepted(establish(0xe102), 'the session')
        time.sleep(1.5 if transport == IPV6 else 0.2)       # the link-local address of an IPv6 interface leaves the tentative state
        spec = ptp_instance(instance, (TRANSPORT_TYPE, bytes([transport])))
        values, errors = update_of(complete_of(manage(self.s, command(op_set(PTP_INSTANCE_SPECIFICATION, spec))))[UPDATE_RESULT_IEI])
        assert not errors, 'set: %s' % errors

    def log(self):
        return H.U.log_text()[self.start:]

    def close(self):
        H.U.delete(self.s)


NEIGHBOR = '10.99.0.2'


# TS 23.501 V19.9.0 clause K.2.2.6: “1) Ethernet as described in Annex E of IEEE Std 1588 [126]. The Ethertype as defined for PTP shall be used. The related Ethernet frames carry the PTP multicast Ethernet destination MAC address.”
@test
def t_8d4ebd368a00_a_ptp_instance_with_the_ethernet_transport_sends_frames_of_the_ptp_ethertype_to_the_ptp_multicast_address():
    n = PtpUpf(ETHERNET)
    gm = Grandmaster(ETHERNET)
    try:
        gm.run(1.5)
        sent = [r for r in gm.requests if r[1][0] == PTP_MAC]
        assert gm.requests and len(sent) == len(gm.requests), 'Delay_Req frames: %s' % [r[1] for r in gm.requests]
        msg, (dst, src, ethertype) = gm.requests[0]
        assert ethertype == b'\x88\xf7' and dst == PTP_MAC, 'ethertype %s destination %s' % (ethertype.hex(), dst.hex())
        v0 = mac_of('v0')
        assert src == v0, 'source %s, the MAC of the PTP port is %s' % (src.hex(), v0.hex())
        assert msg[1] & 15 == 2 and msg[4] == 0 and struct.unpack('>H', msg[2:4])[0] == 44, 'header: %s' % msg[:34].hex()
        assert msg[20:30] == v0[:3] + b'\xff\xfe' + v0[3:] + b'\x00\x01', 'source port identity %s' % msg[20:30].hex()
        seqs = [struct.unpack('>H', r[0][30:32])[0] for r in gm.requests]
        assert len(seqs) >= 3 and seqs == list(range(seqs[0], seqs[0] + len(seqs))), 'sequence ids: %s' % seqs
    finally:
        gm.close()
        n.close()


# TS 23.501 V19.9.0 clause K.2.2.6: “The PTP instance shall be configured to use one of the following transport protocols:”
# TS 23.501 V19.9.0 clause K.2.2.6: “2) UDP over IPv4 as described in Annex C of IEEE Std 1588 [126],”
# TS 23.501 V19.9.0 clause K.2.2.6: “3) UDP over IPv6 as described in Annex D of IEEE Std 1588 [126].”
def check_synchronized(transport):
    n = PtpUpf(transport)
    gm = Grandmaster(transport)
    extra = 20_000_000          # the grandmaster answers 20 ms late: the path is asymmetric, so the offset is off by half and the delay is half of it
    try:
        gm.run(2.0, extra=extra, stray=True)
        log = n.log()
        found = offsets_in(log)
        assert found, 'the UPF logged no offset from the master; Delay_Req received: %d' % len(gm.requests)
        offset, delay = found[-1]
        assert abs(offset + GM_OFFSET + extra // 2) < 2_500_000, 'offsetFromMaster %d ns, expected %d' % (offset, -GM_OFFSET - extra // 2)
        assert extra // 2 - 500_000 < delay < extra // 2 + 2_500_000, 'meanPathDelay %d ns, expected about %d' % (delay, extra // 2)
        assert 'the master is the port [0a0000fffe0000010001] of the grandmaster [0a0000fffe000001]' in log, 'no master selected'
        return gm
    finally:
        gm.close()
        n.close()


@test
def t_8d4ebd368a00_an_instance_with_the_ethernet_transport_computes_the_offset_from_the_grandmaster():
    check_synchronized(ETHERNET)


@test
def t_8d4ebd368a00_an_instance_with_the_udp_ipv4_transport_uses_the_ptp_group_and_computes_the_offset():
    gm = check_synchronized(IPV4)
    assert gm.requests and all(r[1] == ('10.99.0.1', EVENT_PORT) for r in gm.requests), 'sources: %s' % {r[1] for r in gm.requests}


@test
def t_8d4ebd368a00_an_instance_with_the_udp_ipv6_transport_uses_the_ptp_group_and_computes_the_offset():
    gm = check_synchronized(IPV6)
    assert gm.requests and all(r[1][1] == EVENT_PORT for r in gm.requests), 'sources: %s' % {r[1] for r in gm.requests}


# The selection of the master is that of IEEE Std 1588-2019 clause 9.3 (the data set comparison), the domain number that of clause 7.1.
@test
def t_8d4ebd368a00_the_better_grandmaster_becomes_the_master_and_a_worse_one_and_another_domain_are_ignored():
    n = PtpUpf(ETHERNET)
    gm = Grandmaster(ETHERNET)
    try:
        gm.run(1.0, port=GM_A, priority1=128)
        gm.run(1.5, port=GM_B, priority1=100, offset=GM_OFFSET + 1_000_000_000)
        log = n.log()
        assert 'the master is the port [0b0000fffe0000020001]' in log, 'the better grandmaster was not selected'
        # the worse grandmaster is heard again and the other domain: neither changes what is followed
        before = len(offsets_in(log))
        gm.run(1.0, port=GM_A, priority1=128)
        gm.run(1.0, port=GM_A, domain=7, priority1=1)
        log = n.log()
        assert log.count('the master is the port') == 2, 'the master changed: %s' % re.findall(r'the master is the port \[\w+\]', log)
        last = offsets_in(log)[-1][0]
        assert abs(last + GM_OFFSET + 1_000_000_000) < 20_000_000, 'offsetFromMaster %d ns of the master B' % last
    finally:
        gm.close()
        n.close()


# The announce receipt timeout is that of IEEE Std 1588-2019 clause 8.2.15.3.2: three announce intervals.
@test
def t_8d4ebd368a00_the_master_is_lost_when_its_announce_messages_stop():
    n = PtpUpf(ETHERNET)
    gm = Grandmaster(ETHERNET)
    try:
        gm.run(1.2, announce_log=-2)
        gm.run(2.0, announces=False)
        assert 'no Announce from the master' in n.log(), 'the master was not given up'
        count = len(offsets_in(n.log()))
        gm.run(1.0, announces=False)
        assert len(offsets_in(n.log())) == count, 'the Sync messages of a lost master were followed'
    finally:
        gm.close()
        n.close()


# TS 23.501 V19.9.0 clause K.2.2.6: “The TSN AF or TSCTSF may use the element "Transport type" (per PTP instance) in UMIC to configure the transport protocol in use for the PTP instance in NW-TT.”
@test
def t_8d4ebd368a00_a_ptp_instance_without_a_ptp_port_is_configured_and_does_not_run():
    n = PtpUpf(ETHERNET, config=NW_TT_ALL)
    try:
        assert 'upf.nw_tt.ptp.interface is not set' in n.log()
        spec = ptp_instance(1, (TRANSPORT_TYPE, bytes([ETHERNET])))
        values, errors = status_of(complete_of(manage(n.s, command(op_read(PTP_INSTANCE_SPECIFICATION))))[STATUS_IEI])
        assert not errors and values[PTP_INSTANCE_SPECIFICATION] == spec, 'the instance is not held: %s %s' % (values, errors)
    finally:
        n.close()


def main():
    H.U = H.Upf()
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
