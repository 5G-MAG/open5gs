"""PFCP and N6 tests of the IP multicast signalling that the UPF exchanges on N6 (case 2ece36a9c461): when the first IGMP or MLD request for
an IP multicast flow comes from a PDU session, the UPF sends PIM to connect to the N6 distribution tree of the flow; when the last
PDU session that receives the flow has left, it sends PIM to leave it.

Runs on the harness of n4mb_test.py and iptv_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh. The N6
interface of the router is the veth end v0 (10.99.0.1/24), the PIM neighbor of the test is the other end v1 (10.99.0.2/24), where the test
reads the PIM messages (protocol 103) with a raw socket.

TS 23.316 V19.3.0 clause 7.7.1.1.3: the protocol used on N6 is defined by local policies on the UPF; the configuration upf.ip_multicast.n6
(dev, protocol, upstream, rp, hello_interval, join_prune_interval) is that policy, and the messages are the ones of PIM-SM (RFC 7761).
"""
import importlib.util
import os
import socket
import subprocess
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

FILTER = sys.argv[2:]
TESTS = []

GROUP = '232.9.9.9'
GROUP6 = 'ff3e::9:9'
SOURCE_1, SOURCE_2 = '10.46.0.1', '10.46.0.2'
SOURCE6 = 'fd46::1'
NEIGHBOR = '10.99.0.2'
RP = '10.99.0.3'
ALL_PIM_ROUTERS = '224.0.0.13'
ALL_PIM_ROUTERS6 = 'ff02::d'
HELLO, JOIN_PRUNE = 0, 3

BASE = "  ip_multicast:\n    n6:\n      dev: v0\n      upstream: %s\n" % NEIGHBOR


def n6_config(upstream, rp=None):
    text = "  ip_multicast:\n    n6:\n      dev: v0\n      upstream: %s\n" % upstream
    return text + ("      rp: %s\n" % rp if rp else "")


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


class Pim:
    """The PIM neighbor of the UPF on v1: reads the messages that the UPF sends on N6 and sends its own."""
    def __init__(self, v6=False):
        self.v6 = v6
        if v6:
            self.sk = socket.socket(socket.AF_INET6, socket.SOCK_RAW, 103)
            self.sk.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b'v1')
            self.sk.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_JOIN_GROUP,
                               socket.inet_pton(socket.AF_INET6, ALL_PIM_ROUTERS6) + struct.pack('@I', socket.if_nametoindex('v1')))
        else:
            self.sk = socket.socket(socket.AF_INET, socket.SOCK_RAW, 103)
            self.sk.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b'v1')
            self.sk.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(ALL_PIM_ROUTERS) + socket.inet_aton(NEIGHBOR))
            self.sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(NEIGHBOR))
            self.sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
            self.sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 0)

    def close(self):
        self.sk.close()

    def receive(self, kind, timeout=3.0):
        """The next PIM message of the type \\p kind: a dict with the checks of the header, or None when none comes in \\p timeout."""
        end = time.time() + timeout
        while time.time() < end:
            self.sk.settimeout(max(0.05, end - time.time()))
            try:
                data, addr = self.sk.recvfrom(2048)
            except socket.timeout:
                return None
            if self.v6:
                src, dst, ttl, pim = addr[0].split('%')[0], ALL_PIM_ROUTERS6, 1, data
                pseudo = socket.inet_pton(socket.AF_INET6, src) + socket.inet_pton(socket.AF_INET6, dst) + struct.pack('>IBBBB', len(pim), 0, 0, 0, 103)
                sum_ok = inet_sum(pseudo + pim) == 0xffff
            else:
                ihl = (data[0] & 15) * 4
                ttl, src, dst, pim = data[8], socket.inet_ntoa(data[12:16]), socket.inet_ntoa(data[16:20]), data[ihl:]
                sum_ok = inet_sum(pim) == 0xffff
            if len(pim) < 4 or pim[0] >> 4 != 2 or pim[0] & 15 != kind:
                continue
            return {'src': src, 'dst': dst, 'ttl': ttl, 'pim': pim, 'sum_ok': sum_ok}
        return None

    def send_hello(self, holdtime=105, generation=None):
        options = struct.pack('>HHH', 1, 2, holdtime)
        if generation is not None:
            options += struct.pack('>HHI', 20, 4, generation)
        msg = bytes([0x20, 0, 0, 0]) + options
        msg = msg[:2] + struct.pack('>H', 0xffff - inet_sum(msg)) + msg[4:]
        # a raw socket of protocol 103 sends the PIM message, the kernel builds the IP header
        self.sk.sendto(msg, (ALL_PIM_ROUTERS, 0))


def hello_options(pim):
    options, off = {}, 4
    while off + 4 <= len(pim):
        code, length = struct.unpack('>HH', pim[off:off + 4])
        options[code] = pim[off + 4:off + 4 + length]
        off += 4 + length
    return options


def join_prune(pim, v6=False):
    """The fields of a Join/Prune message (RFC 7761 clause 4.9.5.1)."""
    alen = 16 if v6 else 4
    off = 4
    family, enc = pim[off], pim[off + 1]
    neighbor = socket.inet_ntop(socket.AF_INET6 if v6 else socket.AF_INET, pim[off + 2:off + 2 + alen])
    off += 2 + alen
    _, num_groups, hold = struct.unpack('>BBH', pim[off:off + 4])
    off += 4
    groups = []
    for _ in range(num_groups):
        gfam, genc, gflags, mask = pim[off:off + 4]
        group = socket.inet_ntop(socket.AF_INET6 if v6 else socket.AF_INET, pim[off + 4:off + 4 + alen])
        off += 4 + alen
        num_join, num_prune = struct.unpack('>HH', pim[off:off + 4])
        off += 4
        lists = []
        for count in (num_join, num_prune):
            entries = []
            for _ in range(count):
                sfam, senc, sflags, smask = pim[off:off + 4]
                entries.append((socket.inet_ntop(socket.AF_INET6 if v6 else socket.AF_INET, pim[off + 4:off + 4 + alen]), sflags & 7, smask))
                off += 4 + alen
            lists.append(entries)
        groups.append({'group': group, 'mask': mask, 'join': lists[0], 'prune': lists[1]})
    return {'family': family, 'enc': enc, 'neighbor': neighbor, 'hold': hold, 'groups': groups}


S_FLAG, SWR_FLAGS = 4, 7        # the S bit of an (S,G) entry, and the S, W and R bits of a (*,G) entry


def join_prune_of(pim_socket, v6=False, timeout=3.0):
    m = pim_socket.receive(JOIN_PRUNE, timeout)
    if m is None:
        return None
    m['jp'] = join_prune(m['pim'], v6)
    return m


def with_config(extra, v6=False):
    pim = Pim(v6)
    H.U.restart(extra_upf=extra)
    pim.receive(HELLO, 3.0)         # the Hello that the UPF sends when it starts is not what the test is about
    return pim


def ssm_report(source=SOURCE_1, group=GROUP):
    return I.igmp_v3_report((1, group, [source]))


# TS 23.316 V19.3.0 clause 7.7.1.1.3: “The IP multicast related signalling protocol used on N6 (e.g. Sparse Mode PIM-SM) to be supported over N6 is defined by local policies on the UPF.”
@test
def t_pim_the_upf_sends_a_hello_on_the_n6_interface_when_it_starts():
    pim = Pim()
    try:
        H.U.restart(extra_upf=BASE)
        m = pim.receive(HELLO, 4.0)
        assert m is not None, 'no PIM Hello on the N6 interface'
        assert m['dst'] == ALL_PIM_ROUTERS and m['ttl'] == 1 and m['src'] == '10.99.0.1', 'IP header: %s' % {k: m[k] for k in ('src', 'dst', 'ttl')}
        assert m['sum_ok'], 'the checksum of the Hello is not valid'
        options = hello_options(m['pim'])
        assert struct.unpack('>H', options[1])[0] == 105, 'Holdtime option: %r' % options.get(1)
        assert 20 in options and len(options[20]) == 4, 'no Generation ID option'
    finally:
        pim.close()


# TS 23.316 V19.3.0 clause 7.7.1.1.3: “if the IGMP or MLD Join message is the first IGMP or MLD request the UPF has received about the target IP multicast traffic: the UPF exchanges N6 signalling such as PIM (Protocol-Independent Multicast) in order to connect to the N6 multicast distribution tree related with this IP multicast traffic;”
# TS 23.316 V19.3.0 clause 7.7.1.1.3: “the UPF may exchange N6 signalling such as PIM (Protocol-Independent Multicast) in order to leave a IP multicast Group if no other 5G-RG are connected to the same IP multicast Group;”
@test
def t_de93c2523a63_pim_the_first_join_of_a_source_specific_flow_is_joined_on_n6_and_the_last_leave_is_pruned():
    pim = with_config(BASE)
    a = I.Ue(0xc001, '127.0.0.41', 0x4101)
    b = I.Ue(0xc002, '127.0.0.42', 0x4201)
    try:
        I.from_ue(a.teid, ssm_report())
        m = join_prune_of(pim)
        assert m is not None, 'the first request for the flow gives no Join'
        jp = m['jp']
        assert m['sum_ok'] and m['dst'] == ALL_PIM_ROUTERS and m['ttl'] == 1, 'IP header or checksum: %s' % {k: m[k] for k in ('dst', 'ttl', 'sum_ok')}
        assert jp['neighbor'] == NEIGHBOR and jp['family'] == 1 and jp['enc'] == 0, 'upstream neighbor %s' % jp
        assert jp['hold'] == 210, 'holdtime %d' % jp['hold']
        assert len(jp['groups']) == 1 and jp['groups'][0]['group'] == GROUP and jp['groups'][0]['mask'] == 32, jp
        assert jp['groups'][0]['join'] == [(SOURCE_1, S_FLAG, 32)] and not jp['groups'][0]['prune'], 'join list: %s' % jp['groups']
        I.from_ue(b.teid, ssm_report())
        assert join_prune_of(pim, timeout=1.5) is None, 'the second session that joined the flow gives a message'
        I.from_ue(a.teid, I.igmp_v3_report((3, GROUP, [])))
        assert join_prune_of(pim, timeout=1.5) is None, 'a session left, the other one has still the flow'
        I.from_ue(b.teid, I.igmp_v3_report((3, GROUP, [])))
        m = join_prune_of(pim)
        assert m is not None, 'the last leave gives no Prune'
        g = m['jp']['groups'][0]
        assert g['group'] == GROUP and g['prune'] == [(SOURCE_1, S_FLAG, 32)] and not g['join'], 'prune list: %s' % m['jp']['groups']
    finally:
        a.close()
        b.close()
        pim.close()


@test
def t_pim_a_group_with_other_sources_keeps_them_when_one_source_is_left():
    pim = with_config(BASE)
    a = I.Ue(0xc003, '127.0.0.41', 0x4101)
    try:
        I.from_ue(a.teid, I.igmp_v3_report((1, GROUP, [SOURCE_1, SOURCE_2])))
        g = join_prune_of(pim)['jp']['groups'][0]
        assert sorted(s[0] for s in g['join']) == [SOURCE_1, SOURCE_2], 'join list: %s' % g
        I.from_ue(a.teid, I.igmp_v3_report((6, GROUP, [SOURCE_1])))
        g = join_prune_of(pim)['jp']['groups'][0]
        assert g['prune'] == [(SOURCE_1, S_FLAG, 32)] and not g['join'], 'only the source that is blocked is pruned: %s' % g
    finally:
        a.close()
        pim.close()


# TS 23.501 V19.9.0 clause 5.8.2.13.3.1: “In the case of IGMP / MLD signalling not related with Source Specific Multicast no PIM signalling is sent towards any PDU Session”
# TS 23.316 V19.3.0 clause 7.7.1.1.3: “The IP multicast related signalling protocol used on N6 (e.g. Sparse Mode PIM-SM) to be supported over N6 is defined by local policies on the UPF.”
@test
def t_pim_a_request_for_any_source_is_joined_as_star_g_at_the_rendezvous_point_that_is_configured():
    pim = with_config(BASE + "      rp: %s\n" % RP)
    a = I.Ue(0xc004, '127.0.0.41', 0x4101)
    try:
        I.from_ue(a.teid, I.igmp_v2_report(GROUP))
        m = join_prune_of(pim)
        assert m is not None, 'a request for any source gives no Join at the rendezvous point'
        g = m['jp']['groups'][0]
        assert g['group'] == GROUP and g['join'] == [(RP, SWR_FLAGS, 32)], 'the (*,G) entry is the RP with the S, W and R bits: %s' % g
        I.from_ue(a.teid, I.igmp_v2_leave(GROUP))
        g = join_prune_of(pim)['jp']['groups'][0]
        assert g['prune'] == [(RP, SWR_FLAGS, 32)], 'the leave prunes the (*,G) entry: %s' % g
    finally:
        a.close()
        pim.close()


@test
def t_pim_a_request_for_any_source_without_a_rendezvous_point_sends_no_message():
    pim = with_config(BASE)
    a = I.Ue(0xc005, '127.0.0.41', 0x4101)
    try:
        I.from_ue(a.teid, I.igmp_v2_report(GROUP))
        assert join_prune_of(pim, timeout=1.5) is None, 'a Join without a rendezvous point'
    finally:
        a.close()
        pim.close()


@test
def t_pim_the_pdu_session_that_is_released_leaves_the_flows_it_had():
    pim = with_config(BASE)
    a = I.Ue(0xc006, '127.0.0.41', 0x4101)
    try:
        I.from_ue(a.teid, ssm_report())
        assert join_prune_of(pim) is not None, 'no Join'
    finally:
        a.close()
    m = join_prune_of(pim)
    pim.close()
    assert m is not None and m['jp']['groups'][0]['prune'] == [(SOURCE_1, S_FLAG, 32)], 'no Prune at the release of the session: %s' % m


@test
def t_pim_the_joins_are_refreshed_every_join_prune_interval():
    pim = with_config(BASE + "      join_prune_interval: 2\n")
    a = I.Ue(0xc007, '127.0.0.41', 0x4101)
    try:
        I.from_ue(a.teid, ssm_report())
        assert join_prune_of(pim) is not None, 'no Join'
        m = join_prune_of(pim, timeout=3.5)
        assert m is not None, 'the Join is not repeated'
        assert m['jp']['groups'][0]['join'] == [(SOURCE_1, S_FLAG, 32)], m['jp']['groups']
        assert m['jp']['hold'] == 7, 'holdtime of an interval of 2 s: %d' % m['jp']['hold']
    finally:
        a.close()
        pim.close()


@test
def t_pim_the_neighbor_of_the_hello_is_the_upstream_neighbor_when_none_is_configured():
    pim = with_config("  ip_multicast:\n    n6:\n      dev: v0\n")
    a = I.Ue(0xc008, '127.0.0.41', 0x4101)
    try:
        I.from_ue(a.teid, ssm_report())
        assert join_prune_of(pim, timeout=1.5) is None, 'a Join with no neighbor to address it to'
        pim.send_hello()
        time.sleep(0.5)
        I.from_ue(a.teid, I.igmp_v3_report((1, GROUP, [SOURCE_2])))
        m = join_prune_of(pim)
        assert m is not None and m['jp']['neighbor'] == NEIGHBOR, 'the Join is not for the neighbor that said Hello: %s' % m
    finally:
        a.close()
        pim.close()


@test
def t_pim_an_mld_request_for_a_source_specific_flow_is_joined_on_n6_with_pim_for_ipv6():
    pim = Pim(v6=True)
    time.sleep(1.5)                 # the link-local addresses of the veth pair leave the tentative state
    nb = None
    for line in os.popen('ip -6 -o addr show dev v1 scope link').read().splitlines():
        nb = line.split()[3].split('/')[0]
    assert nb, 'no link-local address on v1'
    H.U.restart(extra_upf=n6_config(nb))
    a = I.Ue(0xc009, '127.0.0.41', 0x4101, proto=58)
    try:
        I.from_ue(a.teid, I.mld_v2_report((1, GROUP6, [SOURCE6])))
        m = join_prune_of(pim, v6=True)
        assert m is not None, 'no PIM Join for the IPv6 flow'
        assert m['sum_ok'], 'the checksum with the pseudo-header of IPv6 is not valid'
        g = m['jp']['groups'][0]
        assert m['jp']['family'] == 2 and m['jp']['neighbor'] == nb, 'upstream neighbor: %s' % m['jp']
        assert g['group'] == GROUP6 and g['mask'] == 128 and g['join'] == [(SOURCE6, S_FLAG, 128)], g
    finally:
        a.close()
        pim.close()

# ---- the traffic of the flows that are joined, and the neighbors ---------------------------------------------------------------

N6_SENDER = NEIGHBOR            # the host on the N6 link (the veth end v1): the source of the IP multicast traffic that the router receives
N6_OTHER = '10.99.0.4'          # another host of that link, whose traffic the flow of the test does not name
N6_SENDER6 = 'fd99::2'
PAYLOAD = b'iptv-n6'


def n6_send(group=GROUP, src=N6_SENDER, payload=PAYLOAD):
    """An IP multicast packet that comes from the N6 link: sent out of v1, it is received on v0, the N6 interface of the UPF."""
    sk = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 8)
    sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(src))
    sk.bind((src, 0))
    sk.sendto(payload, (group, 5000))
    sk.close()
    time.sleep(0.2)


def n6_send6(group=GROUP6, src=N6_SENDER6, payload=PAYLOAD):
    sk = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
    sk.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_HOPS, 8)
    sk.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_IF, socket.if_nametoindex('v1'))
    sk.bind((src, 0))
    sk.sendto(payload, (group, 5000))
    sk.close()
    time.sleep(0.2)


def seen(peer, payload=PAYLOAD):
    return any(payload in p for p in H.GtpuPeer.packets(peer))


def other_host():
    os.system('ip addr add %s/24 dev v1 > /dev/null 2>&1' % N6_OTHER)


# TS 29.561 V19.7.0 clause 15.2: “UPF acts as the PIM router which is closest to UE and receives multicast packets originated from multicast source via perform PIM function.”
@test
def t_bfa20e3622ec_the_traffic_of_a_joined_flow_from_n6_reaches_the_pdu_session():
    pim = with_config(BASE)
    other_host()
    a = I.Ue(0xc101, '127.0.0.41', 0x4101)
    try:
        n6_send()
        assert not seen(a.peer), 'the flow is not joined yet and the PDU session receives its traffic'
        I.from_ue(a.teid, ssm_report(N6_SENDER))
        m = join_prune_of(pim)
        assert m is not None and m['jp']['groups'][0]['join'] == [(N6_SENDER, S_FLAG, 32)], 'no Join of the flow: %s' % m
        n6_send()
        assert seen(a.peer), 'the traffic of the flow that is joined, received on the N6 interface, does not reach the PDU session'
        n6_send(src=N6_OTHER)
        assert not seen(a.peer), 'the traffic of a source that the Join does not name reaches the PDU session'
        I.from_ue(a.teid, I.igmp_v3_report((3, GROUP, [])))
        assert join_prune_of(pim) is not None, 'no Prune of the flow'
        n6_send()
        assert not seen(a.peer), 'the flow is left and its traffic still reaches the PDU session'
    finally:
        a.close()
        pim.close()


# TS 29.561 V19.7.0 clause 15.2: “UPF acts as the PIM router which is closest to UE and receives multicast packets originated from multicast source via perform PIM function.”
@test
def t_bfa20e3622ec_the_traffic_of_a_flow_for_any_source_reaches_the_pdu_session():
    pim = with_config(BASE + "      rp: %s\n" % RP)
    other_host()
    a = I.Ue(0xc102, '127.0.0.41', 0x4101)
    try:
        n6_send()
        assert not seen(a.peer), 'the flow is not joined yet and the PDU session receives its traffic'
        I.from_ue(a.teid, I.igmp_v2_report(GROUP))
        assert join_prune_of(pim) is not None, 'no Join of the flow at the rendezvous point'
        n6_send()
        n6_send(src=N6_OTHER)
        assert len([p for p in H.GtpuPeer.packets(a.peer) if PAYLOAD in p]) >= 1, 'the traffic of the (*,G) flow does not reach the PDU session'
        I.from_ue(a.teid, I.igmp_v2_leave(GROUP))
        assert join_prune_of(pim) is not None, 'no Prune of the flow'
        n6_send()
        assert not seen(a.peer), 'the flow is left and its traffic still reaches the PDU session'
    finally:
        a.close()
        pim.close()


# TS 29.561 V19.7.0 clause 15.2: “UPF acts as the PIM router which is closest to UE and receives multicast packets originated from multicast source via perform PIM function.”
@test
def t_bfa20e3622ec_the_traffic_of_an_ipv6_flow_from_n6_reaches_the_pdu_session():
    pim = Pim(v6=True)
    for cmd in (['ip', 'addr', 'add', 'fd99::1/64', 'dev', 'v0', 'nodad'], ['ip', 'addr', 'add', 'fd99::2/64', 'dev', 'v1', 'nodad'],
                ['ip', 'route', 'add', 'ff3e::/16', 'dev', 'v1'],
                ['sysctl', '-q', '-w', 'net.ipv6.conf.all.accept_local=1', 'net.ipv6.conf.v0.accept_local=1',
                 'net.ipv6.conf.all.forwarding=1']):
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.5)                 # the link-local addresses of the veth pair leave the tentative state
    nb = None
    for line in os.popen('ip -6 -o addr show dev v1 scope link').read().splitlines():
        nb = line.split()[3].split('/')[0]
    assert nb, 'no link-local address on v1'
    H.U.restart(extra_upf=n6_config(nb))
    a = I.Ue(0xc103, '127.0.0.41', 0x4101, proto=58)
    try:
        I.from_ue(a.teid, I.mld_v2_report((1, GROUP6, [N6_SENDER6])))
        assert join_prune_of(pim, v6=True) is not None, 'no PIM Join for the IPv6 flow'
        n6_send6()
        assert seen(a.peer), 'the traffic of the IPv6 flow that is joined does not reach the PDU session'
        I.from_ue(a.teid, I.mld_v2_report((3, GROUP6, [])))
        assert join_prune_of(pim, v6=True) is not None, 'no PIM Prune for the IPv6 flow'
        n6_send6()
        assert not seen(a.peer), 'the IPv6 flow is left and its traffic still reaches the PDU session'
    finally:
        a.close()
        pim.close()


NO_UPSTREAM = "  ip_multicast:\n    n6:\n      dev: v0\n"


# TS 29.561 V19.7.0 clause 15.2: “PIM function in UPF shall interacts with PIM routers in IP network.”
@test
def t_fca9111d93c5_a_neighbor_whose_holdtime_has_ended_is_not_sent_the_joins():
    pim = with_config(NO_UPSTREAM)
    a = I.Ue(0xc111, '127.0.0.41', 0x4101)
    try:
        pim.send_hello(holdtime=3)
        time.sleep(0.5)
        I.from_ue(a.teid, ssm_report(SOURCE_1))
        m = join_prune_of(pim)
        assert m is not None and m['jp']['neighbor'] == NEIGHBOR, 'the neighbor that said Hello gets no Join: %s' % m
        time.sleep(3.5)             # the holdtime of the neighbor ends, no Hello has come since
        I.from_ue(a.teid, I.igmp_v3_report((5, GROUP, [SOURCE_2])))     # a source is allowed in addition
        assert join_prune_of(pim, timeout=1.5) is None, 'a Join goes to a neighbor whose holdtime has ended'
        pim.send_hello(holdtime=105)
        m = join_prune_of(pim)
        assert m is not None, 'the neighbor is back and the Joins that are held do not go to it'
        assert sorted(e[0] for e in m['jp']['groups'][0]['join']) == [SOURCE_1, SOURCE_2], m['jp']['groups']
    finally:
        a.close()
        pim.close()


# TS 29.561 V19.7.0 clause 15.2: “PIM function in UPF shall interacts with PIM routers in IP network.”
@test
def t_fca9111d93c5_a_hello_with_a_holdtime_of_zero_removes_the_neighbor():
    pim = with_config(NO_UPSTREAM)
    a = I.Ue(0xc112, '127.0.0.41', 0x4101)
    try:
        pim.send_hello(holdtime=105)
        time.sleep(0.5)
        pim.send_hello(holdtime=0)
        time.sleep(0.5)
        I.from_ue(a.teid, ssm_report(SOURCE_1))
        assert join_prune_of(pim, timeout=1.5) is None, 'a Join goes to a neighbor that said that it is gone'
    finally:
        a.close()
        pim.close()


# TS 29.561 V19.7.0 clause 15.2: “PIM function in UPF shall interacts with PIM routers in IP network.”
@test
def t_fca9111d93c5_a_neighbor_with_a_new_generation_id_gets_the_joins_again():
    pim = with_config(BASE)
    a = I.Ue(0xc113, '127.0.0.41', 0x4101)
    try:
        pim.send_hello(generation=7)
        time.sleep(0.5)
        I.from_ue(a.teid, ssm_report(SOURCE_1))
        assert join_prune_of(pim) is not None, 'no Join'
        pim.send_hello(generation=7)
        assert join_prune_of(pim, timeout=1.5) is None, 'the same Generation ID makes the Joins go again'
        pim.send_hello(generation=8)
        m = join_prune_of(pim, timeout=2.0)
        assert m is not None, 'the neighbor restarted (a new Generation ID) and the Joins that are held do not go to it'
        assert m['jp']['groups'][0]['join'] == [(SOURCE_1, S_FLAG, 32)], m['jp']['groups']
    finally:
        a.close()
        pim.close()

# ---- the Register messages of the designated router ----------------------------------------------------------------------------

REGISTER, REGISTER_STOP = 1, 2
UE_ADDR, UE_ADDR6 = '10.46.0.31', 'fd46::31'
ASM_GROUP, ASM_GROUP6 = '239.5.5.5', 'ff0e::5:5'
RP6 = 'fd99::3'
T_FTEID, T_UE_IP, T_PDN_TYPE, T_DST_IF_TYPE = 21, 93, 113, 160
APPLY_FORW = 0x0200
SRC_ACCESS, SRC_CORE, DST_CORE = 0, 1, 1
IFT_N3, IFT_N6 = 11, 17
# the Register-Stop timer is a random 0.5 to 1.5 times the suppression time, less the probe time: 2 to 8 seconds here, so it never ends within a second of the stop
REGISTER_CONFIG = "      register_suppression_time: 6\n      register_probe_time: 1\n"


def udp(src, dst, data):
    payload = struct.pack('>HHHH', 4000, 5000, 8 + len(data), 0) + data
    if ':' in src:
        return I.ipv6(17, src, dst, payload)
    return I.ipv4(17, src, dst, payload)


class UlSession:
    """A PFCP session of a PDU session whose uplink PDR goes to N6 (the UE is the PIM designated router's directly connected source)."""
    def __init__(self, cp_seid, v6=False):
        ue_ie = b'\x01' + socket.inet_pton(socket.AF_INET6, UE_ADDR6) if v6 else b'\x02' + socket.inet_aton(UE_ADDR)
        ie = H.ie
        ul = [ie(H.T_PDR_ID, struct.pack('>H', 1)), ie(H.T_PRECEDENCE, struct.pack('>I', 100)),
              ie(H.T_PDI, [ie(H.T_SRC_IF, bytes([SRC_ACCESS])), ie(T_FTEID, b'\x05'), ie(T_DST_IF_TYPE, bytes([IFT_N3]))]),
              ie(H.T_FAR_ID, struct.pack('>I', 1))]
        dl = [ie(H.T_PDR_ID, struct.pack('>H', 2)), ie(H.T_PRECEDENCE, struct.pack('>I', 100)),
              ie(H.T_PDI, [ie(H.T_SRC_IF, bytes([SRC_CORE])), ie(T_UE_IP, ue_ie)]), ie(H.T_FAR_ID, struct.pack('>I', 2))]
        far_ul = ie(H.T_CREATE_FAR, [ie(H.T_FAR_ID, struct.pack('>I', 1)), ie(H.T_APPLY, struct.pack('>H', APPLY_FORW)),
                                     ie(I.T_FWD_PARAMS, [ie(H.T_DST_IF, bytes([DST_CORE])), ie(T_DST_IF_TYPE, bytes([IFT_N6]))])])
        rules = [ie(H.T_CREATE_PDR, ul), ie(H.T_CREATE_PDR, dl), far_ul, I.fwd_far(2, '127.0.0.41', 0x4101),
                 ie(T_PDN_TYPE, b'\x02' if v6 else b'\x01')]
        self.r = H.U.establish(I.request(cp_seid, *rules))
        self.s = H.accepted(self.r, 'the PFCP session of the UE')
        self.teid = I.uplink_teid(self.r)
        self.v6 = v6

    def send(self, group, data=b'ue-multicast'):
        I.from_ue(self.teid, udp(UE_ADDR6 if self.v6 else UE_ADDR, group, data))

    def close(self):
        H.U.delete(self.s)


class Rp:
    """The rendezvous point of the test: the address RP (RP6) of the veth end v1, where the Register messages of the UPF arrive, and
    from where the Register-Stop goes back."""
    def __init__(self, v6=False):
        self.v6 = v6
        if v6:
            os.system('ip addr add %s/64 dev v1 nodad > /dev/null 2>&1' % RP6)
            self.sk = socket.socket(socket.AF_INET6, socket.SOCK_RAW, 103)
            self.sk.bind((RP6, 0))
        else:
            os.system('ip addr add %s/24 dev v1 > /dev/null 2>&1' % RP)
            self.sk = socket.socket(socket.AF_INET, socket.SOCK_RAW, 103)
            self.sk.bind((RP, 0))
        self.sk.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b'v1')

    def close(self):
        self.sk.close()

    def receive(self, timeout=3.0):
        """The next Register message: its fields, or None when none comes in \\p timeout."""
        end = time.time() + timeout
        while time.time() < end:
            self.sk.settimeout(max(0.05, end - time.time()))
            try:
                data, addr = self.sk.recvfrom(4096)
            except socket.timeout:
                return None
            if self.v6:
                src, pim = addr[0].split('%')[0], data
                pseudo = socket.inet_pton(socket.AF_INET6, src) + socket.inet_pton(socket.AF_INET6, RP6) + struct.pack('>IBBBB', 8, 0, 0, 0, 103)
                sum_ok = inet_sum(pseudo + pim[:8]) == 0xffff
            else:
                ihl = (data[0] & 15) * 4
                src, pim = socket.inet_ntoa(data[12:16]), data[ihl:]
                sum_ok = inet_sum(pim[:8]) == 0xffff
            if len(pim) < 8 or pim[0] >> 4 != 2 or pim[0] & 15 != REGISTER:
                continue
            return {'src': src, 'sum_ok': sum_ok, 'border': bool(pim[4] & 0x80), 'null': bool(pim[4] & 0x40), 'data': pim[8:]}
        return None

    def send_stop(self, group, source):
        """A Register-Stop for (source, group)"""
        fam = socket.AF_INET6 if self.v6 else socket.AF_INET
        alen = 16 if self.v6 else 4
        body = bytes([2 if self.v6 else 1, 0, 0, alen * 8]) + socket.inet_pton(fam, group) + bytes([2 if self.v6 else 1, 0]) + socket.inet_pton(fam, source)
        msg = bytes([0x22, 0, 0, 0]) + body
        if self.v6:
            pseudo = socket.inet_pton(fam, RP6) + socket.inet_pton(fam, '%s' % UPF_N6_V6) + struct.pack('>IBBBB', len(msg), 0, 0, 0, 103)
            csum = 0xffff - inet_sum(pseudo + msg)
        else:
            csum = 0xffff - inet_sum(msg)
        msg = msg[:2] + struct.pack('>H', csum) + msg[4:]
        self.sk.sendto(msg, (UPF_N6_V6 if self.v6 else '10.99.0.1', 0))
        time.sleep(0.3)


UPF_N6_V6 = 'fd99::1'


def register_setup_v6():
    for cmd in (['ip', 'addr', 'add', 'fd99::1/64', 'dev', 'v0', 'nodad'], ['ip', 'addr', 'add', 'fd99::2/64', 'dev', 'v1', 'nodad'],
                ['sysctl', '-q', '-w', 'net.ipv6.conf.all.accept_local=1', 'net.ipv6.conf.v0.accept_local=1', 'net.ipv6.conf.v1.accept_local=1',
                 'net.ipv6.conf.all.forwarding=1']):
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.0)


def restart_with_ipv6_subnet(extra):
    """The UPF with the subnet of the IPv6 PDU sessions of the test in its configuration."""
    H.U.stop()
    H.U.write_config('0', extra)
    text = open(H.U.cfg).read().replace('      dev: ogstunt\n', '      dev: ogstunt\n    - subnet: fd46::/48\n      gateway: fd46::1\n      dev: ogstunt\n', 1)
    open(H.U.cfg, 'w').write(text)
    H.U.start()


# TS 29.561 V19.7.0 clause 15.2: “In case of PIM-SM, PIM router in UPF acts as DR (Designated Router) which is closest to UE and send register message to RP (Rendezvous Point).”
@test
def t_fca9111d93c5_a_multicast_packet_of_a_ue_goes_to_the_rendezvous_point_in_a_register_message():
    pim = with_config(BASE + "      rp: %s\n" % RP)
    rp = Rp()
    ue = UlSession(0xc201)
    try:
        ue.send(ASM_GROUP, b'ue-multicast-1')
        m = rp.receive()
        assert m is not None, 'what the UE multicasts does not go to the rendezvous point'
        assert m['src'] == '10.99.0.1' and m['sum_ok'] and not m['border'] and not m['null'], 'the Register message: %s' % {k: m[k] for k in ('src', 'sum_ok', 'border', 'null')}
        pkt = m['data']
        assert socket.inet_ntoa(pkt[12:16]) == UE_ADDR and socket.inet_ntoa(pkt[16:20]) == ASM_GROUP and b'ue-multicast-1' in pkt, 'the packet in the Register message: %r' % pkt
        ue.send(ASM_GROUP, b'ue-multicast-2')
        m = rp.receive()
        assert m is not None and b'ue-multicast-2' in m['data'], 'the next packet does not go in a Register message'
    finally:
        ue.close()
        rp.close()
        pim.close()


# TS 29.561 V19.7.0 clause 15.2: “In case of PIM-SM, PIM router in UPF acts as DR (Designated Router) which is closest to UE and send register message to RP (Rendezvous Point).”
@test
def t_fca9111d93c5_the_register_of_a_group_that_has_no_rendezvous_point_is_not_sent():
    pim = with_config(BASE + "      rp: %s\n" % RP)
    rp = Rp()
    ue = UlSession(0xc202)
    try:
        ue.send('232.9.9.9')                    # a source specific group has no rendezvous point
        ue.send('224.0.0.5')                    # a link-local group is not routed
        assert rp.receive(1.5) is None, 'a Register message goes for a group that has no rendezvous point'
        ue.send(ASM_GROUP)
        assert rp.receive() is not None, 'no Register message for the group that has a rendezvous point'
    finally:
        ue.close()
        rp.close()
        pim.close()
    pim = with_config(BASE)
    rp = Rp()
    ue = UlSession(0xc203)
    try:
        ue.send(ASM_GROUP)
        assert rp.receive(1.5) is None, 'a Register message goes with no rendezvous point configured'
    finally:
        ue.close()
        rp.close()
        pim.close()


# TS 29.561 V19.7.0 clause 15.2: “In case of PIM-SM, PIM router in UPF acts as DR (Designated Router) which is closest to UE and send register message to RP (Rendezvous Point).”
@test
def t_fca9111d93c5_a_register_stop_ends_the_register_messages_and_a_null_register_probes():
    pim = with_config(BASE + "      rp: %s\n%s" % (RP, REGISTER_CONFIG))
    rp = Rp()
    ue = UlSession(0xc204)
    try:
        ue.send(ASM_GROUP, b'before-stop')
        assert rp.receive() is not None, 'no Register message'
        rp.send_stop(ASM_GROUP, UE_ADDR)
        ue.send(ASM_GROUP, b'after-stop')
        assert rp.receive(1.0) is None, 'a Register message goes after the Register-Stop'
        # the Register-Stop timer ends: a Null-Register, the dummy IP header only
        m = rp.receive(9.0)
        assert m is not None and m['null'] and m['sum_ok'], 'no Null-Register after the Register-Stop timer: %s' % m
        assert socket.inet_ntoa(m['data'][12:16]) == UE_ADDR and socket.inet_ntoa(m['data'][16:20]) == ASM_GROUP and len(m['data']) == 20, m['data']
        # the probe time: the packets go in Register messages again
        ue.send(ASM_GROUP, b'during-probe')
        m = rp.receive()
        assert m is not None and not m['null'] and b'during-probe' in m['data'], 'the packet of the probe time is not registered: %s' % m
        # a Register-Stop for another source does not end the Register messages of this one
        time.sleep(1.2)
        rp.send_stop(ASM_GROUP, '10.46.0.99')
        ue.send(ASM_GROUP, b'other-source-stopped')
        m = rp.receive()
        assert m is not None and b'other-source-stopped' in m['data'], 'the Register-Stop of another source stopped this one'
    finally:
        ue.close()
        rp.close()
        pim.close()


# TS 29.561 V19.7.0 clause 15.2: “In case of PIM-SM, PIM router in UPF acts as DR (Designated Router) which is closest to UE and send register message to RP (Rendezvous Point).”
@test
def t_fca9111d93c5_a_multicast_packet_of_an_ipv6_ue_goes_to_the_rendezvous_point_in_a_register_message():
    register_setup_v6()
    nb = None
    for line in os.popen('ip -6 -o addr show dev v1 scope link').read().splitlines():
        nb = line.split()[3].split('/')[0]
    assert nb, 'no link-local address on v1'
    pim = Pim(v6=True)
    restart_with_ipv6_subnet(n6_config(nb, RP6))
    rp = Rp(v6=True)
    time.sleep(1.0)
    ue = UlSession(0xc205, v6=True)
    try:
        ue.send(ASM_GROUP6, b'ue6-multicast')
        m = rp.receive()
        assert m is not None, 'what the IPv6 UE multicasts does not go to the rendezvous point'
        assert m['sum_ok'] and not m['null'], 'the checksum with the pseudo-header of the Register message, or its flags: %s' % m
        pkt = m['data']
        assert socket.inet_ntop(socket.AF_INET6, pkt[8:24]) == UE_ADDR6 and socket.inet_ntop(socket.AF_INET6, pkt[24:40]) == ASM_GROUP6 and b'ue6-multicast' in pkt, pkt
        rp.send_stop(ASM_GROUP6, UE_ADDR6)
        ue.send(ASM_GROUP6, b'after-stop6')
        assert rp.receive(1.0) is None, 'a Register message goes after the Register-Stop'
    finally:
        ue.close()
        rp.close()
        pim.close()


def main():
    H.U = H.Upf()
    I.setup_routes()
    # the source address of what v0 sends is a local one: let v1 accept it as the source of what arrives from v0
    os.system('sysctl -q -w net.ipv4.conf.all.rp_filter=0 net.ipv4.conf.v1.rp_filter=0 net.ipv4.conf.v1.accept_local=1 > /dev/null 2>&1')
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
