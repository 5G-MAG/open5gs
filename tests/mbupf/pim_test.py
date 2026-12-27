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

    def send_hello(self):
        options = struct.pack('>HHH', 1, 2, 105)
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
def t_pim_the_first_join_of_a_source_specific_flow_is_joined_on_n6_and_the_last_leave_is_pruned():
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
    H.U.restart(extra_upf="  ip_multicast:\n    n6:\n      dev: v0\n      upstream: %s\n" % nb)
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
