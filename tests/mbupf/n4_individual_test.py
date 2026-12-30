"""PFCP-level tests of the UPF for 5GC Individual MBS traffic delivery over N19mb (TS 29.244 V19.6.0 clauses 5.34.3.2 and 7.5).

Runs on the harness of n4mb_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the SMF side played
by this script, the NG-RAN nodes and the MB-UPF as UDP sockets. A PFCP session of a PDU session is associated with an MBS session
by a downlink PDR whose PDI carries the MBS Session Identifier and the MBS Session N4 Control Information IE; the UPF allocates
one N19mb DL tunnel for the MBS session, whatever the number of PFCP sessions, and tells the SMF in the MBS Session N4 Information IE.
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

ie = H.ie
CAUSE_ACCEPTED = H.CAUSE_ACCEPTED
T_FTEID, T_REMOVE_PDR, T_REMOVE_FAR, T_UPDATE_PDR = 21, 15, 16, 9
T_FWD_PARAMS, T_UPDATE_FAR = 4, 10
T_N4_CTRL, T_N4_INFO, T_N4_FLAGS, T_AREA, T_MBS_ID = 310, 311, 312, 314, 305
T_CREATED_PDR, T_OUTER_HEADER_REMOVAL = 8, 95
APPLY_FORW, APPLY_DROP = 0x0200, 0x0100
NN19DT, JMTI, N19DTR = 0x01, 0x02, 0x04
FILTER = sys.argv[2:]
TESTS = []


def test(f):
    TESTS.append(f)
    return f


# ---- requests -----------------------------------------------------------------------------------------------------------

def mbs(service=1):
    return H.tmgi_id(service.to_bytes(3, 'big'))


def dl_pdr(n, mbs_id, f_teid='choose', area=None, qfi=None, qer_id=None, far_id=None, precedence=100, ohr=None, src_if=1):
    """A DL PDR for the data of an MBS session: the PDI has the MBS Session Identifier and the Local F-TEID, which the UPF
    allocates (CHOOSE) or the SMF has from an earlier response. src_if is the Source Interface (1: Core; 0: Access, for the PDR
    of a data forwarding tunnel)."""
    pdi = [ie(H.T_SRC_IF, bytes([src_if]))]
    if f_teid == 'choose':
        pdi.append(ie(T_FTEID, b'\x05'))
    elif f_teid is not None:
        pdi.append(ie(T_FTEID, b'\x01' + struct.pack('>I', f_teid) + socket.inet_aton('127.0.0.31')))
    if qfi is not None:
        pdi.append(ie(H.T_QFI, bytes([qfi])))
    if mbs_id is not None:
        pdi.append(mbs_id)
    if area is not None:
        pdi.append(ie(T_AREA, struct.pack('>H', area)))
    parts = [ie(H.T_PDR_ID, struct.pack('>H', n)), ie(H.T_PRECEDENCE, struct.pack('>I', precedence)), ie(H.T_PDI, pdi),
             ie(H.T_FAR_ID, struct.pack('>I', far_id or n))]
    if qer_id is not None:
        parts.append(ie(H.T_QER_ID, struct.pack('>I', qer_id)))
    if ohr is not None:
        parts.append(ie(T_OUTER_HEADER_REMOVAL, ohr))
    return ie(H.T_CREATE_PDR, parts)


def fwd_far(n, peer, teid, apply=APPLY_FORW):
    """The FAR that forwards the downlink packets to the NG-RAN node of the PDU session over its N3 tunnel."""
    ohc = b'\x01\x00' + struct.pack('>I', teid) + socket.inet_aton(peer)
    parts = [ie(H.T_FAR_ID, struct.pack('>I', n)), ie(H.T_APPLY, struct.pack('>H', apply)),
             ie(T_FWD_PARAMS, [ie(H.T_DST_IF, b'\x00'), ie(H.T_OHC, ohc)])]
    return ie(H.T_CREATE_FAR, parts)


def ctrl(mbs_id, area=None, extra=()):
    parts = [mbs_id] + ([ie(T_AREA, struct.pack('>H', area))] if area is not None else []) + list(extra)
    return ie(T_N4_CTRL, parts)


def smf_request(cp_seid, *rules):
    return [H.node_id(), H.fseid(cp_seid)] + list(rules)


def remove_flow(n):
    return [ie(T_REMOVE_PDR, [ie(H.T_PDR_ID, struct.pack('>H', n))])]


# ---- responses ----------------------------------------------------------------------------------------------------------

def n4_infos(r):
    """The MBS Session N4 Information IEs of a response: for each, the MBS Session Identifier, the Area Session ID, the N19mb DL
    Tunnel ID as (TEID, address) and the MBSN4Resp-Flags."""
    out = []
    for t, v in r['ies']:
        if t != T_N4_INFO:
            continue
        d = dict(H.parse_ies(v))
        tunnel = None
        if T_FTEID in d:
            f = d[T_FTEID]
            assert f[0] & 0x04 == 0, 'CHOOSE flag in the N19mb DL Tunnel ID'
            tunnel = (struct.unpack('>I', f[1:5])[0], socket.inet_ntoa(f[5:9]))
        flags = d[T_N4_FLAGS][0] if T_N4_FLAGS in d else None
        if T_N4_FLAGS in d:
            assert len(d[T_N4_FLAGS]) == 1, 'MBSN4Resp-Flags is %d octets' % len(d[T_N4_FLAGS])
        area = struct.unpack('>H', d[T_AREA])[0] if T_AREA in d else None
        out.append(dict(id=d.get(T_MBS_ID), area=area, tunnel=tunnel, flags=flags))
    return out


def info_for(r, mbs_id, area=None):
    want = mbs_id[4:]
    for i in n4_infos(r):
        if i['id'] == want and i['area'] == area:
            return i
    return None


def created_pdr_f_teids(r):
    out = []
    for t, v in r['ies']:
        if t == T_CREATED_PDR and T_FTEID in dict(H.parse_ies(v)):
            out.append(v)
    return out


# ---- the data path ------------------------------------------------------------------------------------------------------

def n19mb_packet(teid, qfi=5, sn=None, payload=b'mbs-data'):
    """A G-PDU of the MB-UPF for the N19mb DL tunnel: the PDU Session Container of the DL PDU SESSION INFORMATION frame with the QFI
    and, if given, the DL MBS QFI Sequence Number (TS 38.415 clause 5.5.2.1)."""
    pkt = H.ip_packet(payload=payload)
    if sn is None:
        ext = bytes([1, 0x00, qfi, 0x00])
    else:
        ext = bytes([2, 0x02, qfi]) + struct.pack('>I', sn) + b'\x00'
    body = struct.pack('>HBB', 0, 0, 0x85) + ext + pkt
    return bytes([0x34, 255]) + struct.pack('>HI', len(body), teid) + body


def send_to_tunnel(teid, **kw):
    sk = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sk.bind(('127.0.0.60', 0))
    sk.sendto(n19mb_packet(teid, **kw), ('127.0.0.31', 2152))
    sk.close()


def container_of(pkt):
    """QFI and DL MBS QFI Sequence Number (None if absent) of the PDU Session Container of a G-PDU the UPF sent."""
    g = H.gtpu_parse(pkt)
    assert len(g['ext']) == 1 and g['ext'][0][0] == 0x85, 'extension headers %s' % g['ext']
    c = g['ext'][0][1]
    if len(c) == 2:
        return c[1] & 0x3f, None, g
    assert len(c) == 6 and c[0] & 0x02, 'container %s' % c.hex()
    return c[1] & 0x3f, struct.unpack('>I', c[2:6])[0], g


def peers(*ips):
    return [H.GtpuPeer(ip) for ip in ips]


def drain(peer):
    return peer.packets()


# ---- the tests ----------------------------------------------------------------------------------------------------------

# TS 29.244 V19.6.0 clause 5.34.3.2: “The UPF shall respond with a PFCP Session Establishment or Modification Response message to the SMF, and the UPF shall include an MBS Session N4 Information IE if any of the following information needs to be reported:”
# TS 29.244 V19.6.0 clause 5.34.3.2: “the allocated "N19mb DL Tunnel ID" if it was requested;”
# TS 29.244 V19.6.0 clause 5.34.3.2: “an NN19DT (New N19mb Downlink Tunnel) indication in the MBSN4Resp-Flags IE indicating if the N19mb DL F-TEID has been newly allocated by the UPF”
# TS 29.244 V19.6.0 table 7.5.3.1-5: “The UPF need not include Created PDR or Created Traffic Endpoint to return the newly allocated N19mb DL TEID.”
@test
def t_482e06ba898d_8dc75bcb4f43_N19mb_tunnel_allocated_for_the_first_pfcp_session_and_reported():
    m = mbs(1)
    r = H.U.establish(smf_request(0xa001, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m)))
    s = H.accepted(r, 'the PFCP session associated with the MBS session')
    try:
        infos = n4_infos(r)
        assert len(infos) == 1, 'MBS Session N4 Information IEs: %d' % len(infos)
        i = infos[0]
        assert i['id'] == m[4:], 'MBS Session Identifier %s' % i['id']
        assert i['tunnel'] is not None, 'no N19mb DL Tunnel ID'
        assert i['tunnel'][1] == '127.0.0.31', 'address of the tunnel %s' % (i['tunnel'],)
        assert i['tunnel'][0] != 0, 'TEID 0'
        assert i['flags'] is not None and i['flags'] == NN19DT, 'MBSN4Resp-Flags %s, only NN19DT is expected' % i['flags']
        assert not created_pdr_f_teids(r), 'the F-TEID is also in a Created PDR'
    finally:
        H.U.delete(s)


# TS 29.244 V19.6.0 clause 5.34.3.1: “The UPF shall allocate only one N19mb downlink tunnel to receive the MBS session data for the MBS session”
# TS 29.244 V19.6.0 clause 5.34.3.2: “the UPF shall allocate the same N19mb DL Tunnel ID when the SMF requests the UPF to allocate a DL F-TEID for N19mb and multiple UE/PDU sessions are already associated with the MBS session”
# TS 29.244 V19.6.0 clause 5.34.3.2: “if the MBSN4Resp-Flags IE is present and the NN19DT indication is not set, or if the MBSN4Resp-Flags IE is absent), the SMF shall assume that the UPF had already allocated the N19mb DL TEID”
@test
def t_8212484682fe_N19mb_one_tunnel_for_all_the_pfcp_sessions_of_an_mbs_session():
    m = mbs(2)
    r1 = H.U.establish(smf_request(0xa011, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m)))
    s1 = H.accepted(r1, 'first session')
    r2 = H.U.establish(smf_request(0xa012, dl_pdr(1, m), fwd_far(1, '127.0.0.42', 0x2222), ctrl(m)))
    s2 = H.accepted(r2, 'second session, CHOOSE again')
    r3 = H.U.establish(smf_request(0xa013, dl_pdr(1, m, f_teid=n4_infos(r1)[0]['tunnel'][0]), fwd_far(1, '127.0.0.43', 0x3333), ctrl(m)))
    s3 = H.accepted(r3, 'third session, the F-TEID the SMF knows')
    try:
        t1 = n4_infos(r1)[0]['tunnel']
        i2 = info_for(r2, m)
        assert i2 and i2['tunnel'] == t1, 'second session got %s, the tunnel is %s' % (i2 and i2['tunnel'], t1)
        assert not (i2['flags'] or 0) & NN19DT, 'NN19DT for a tunnel that exists: %s' % i2['flags']
        # the third session did not ask for a tunnel: nothing to report
        assert not n4_infos(r3), 'MBS Session N4 Information for a request without a tunnel to allocate: %s' % n4_infos(r3)
    finally:
        for s in (s1, s2, s3):
            H.U.delete(s)


# TS 29.244 V19.6.0 clause 5.34.3.1: “for a given multicast MBS session and MBS Service Area for a location dependent MBS service, only a single copy of MBS Session data is delivered from the MB-UPF to the UPF.”
@test
def t_d621ff9520d4_044238258876_186db8aca6dc_bb591a9d0b3f_N19mb_other_mbs_sessions_and_service_areas_have_their_own_tunnel():
    a, b = mbs(3), mbs(4)
    r = H.U.establish(smf_request(0xa021, dl_pdr(1, a), dl_pdr(2, b), dl_pdr(3, a, area=7), dl_pdr(4, a, area=8),
                                  fwd_far(1, '127.0.0.41', 0x1111), fwd_far(2, '127.0.0.41', 0x1112),
                                  fwd_far(3, '127.0.0.41', 0x1113), fwd_far(4, '127.0.0.41', 0x1114),
                                  ctrl(a), ctrl(b), ctrl(a, area=7), ctrl(a, area=8)))
    s = H.accepted(r, 'four MBS sessions')
    try:
        infos = n4_infos(r)
        assert len(infos) == 4, 'MBS Session N4 Information IEs: %d' % len(infos)
        teids = set(i['tunnel'][0] for i in infos)
        assert len(teids) == 4, 'TEIDs %s, one for each MBS session and Area Session ID' % sorted(teids)
        assert all(i['flags'] == NN19DT for i in infos), 'flags %s' % [i['flags'] for i in infos]
        assert info_for(r, a, 7)['area'] == 7 and info_for(r, a, 8)['area'] == 8, 'Area Session ID not returned'
        assert info_for(r, a)['area'] is None, 'Area Session ID of an MBS session that has none'
    finally:
        H.U.delete(s)


# TS 29.244 V19.6.0 clause 5.34.3.2: “the UPF shall replicate the MBS Session data to all PFCP sessions which are associated with the MBS Session”
# TS 29.244 V19.6.0 clause 5.34.3.2: “The UPF shall forward the MBS DL QFI Sequence Number in the PDU Session Container (see TS 38.415 [34]) of MBS data packets received from the MB-UPF unmodified.”
# TS 29.244 V19.6.0 clause 5.34.3.2: “the SMF may instruct the UPF to modify the QFI of downlink packets of the multicast QoS flow (received from the MB-UPF) to the QFI assigned by the SMF for the Associated (unicast) QoS flow”
@test
def t_05ff793c3650_1a50608a5ece_c1b72e761385_6b70ab973a76_0728fe00f902_808b5a6c3680_e45e7c944835_a8ad21a9a6a5_N19mb_data_is_replicated_to_all_associated_pfcp_sessions():
    m, other = mbs(5), mbs(6)
    p1, p2, p3 = peers('127.0.0.41', '127.0.0.42', '127.0.0.43')
    try:
        r1 = H.U.establish(smf_request(0xa031, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m)))
        s1 = H.accepted(r1, 'first')
        # the second session maps the QFI of the multicast flow (5) to the QFI of the associated flow (9)
        r2 = H.U.establish(smf_request(0xa032, dl_pdr(1, m, qfi=5, qer_id=1), fwd_far(1, '127.0.0.42', 0x2222),
                                       H.qer(qer_id=1, qfi=9), ctrl(m)))
        s2 = H.accepted(r2, 'second')
        # the third is associated with another MBS session
        r3 = H.U.establish(smf_request(0xa033, dl_pdr(1, other), fwd_far(1, '127.0.0.43', 0x3333), ctrl(other)))
        s3 = H.accepted(r3, 'third')
        try:
            teid = n4_infos(r1)[0]['tunnel'][0]
            send_to_tunnel(teid, qfi=5, sn=0x01020304)
            g1, g2, g3 = drain(p1), drain(p2), drain(p3)
            assert len(g1) == 1 and len(g2) == 1 and not g3, 'copies %d/%d/%d, the third is for another MBS session' % (len(g1), len(g2), len(g3))
            qfi1, sn1, h1 = container_of(g1[0])
            qfi2, sn2, h2 = container_of(g2[0])
            assert h1['teid'] == 0x1111 and h2['teid'] == 0x2222, 'N3 TEIDs %x/%x' % (h1['teid'], h2['teid'])
            assert qfi1 == 5, 'the QFI of the flow was changed to %d' % qfi1
            assert qfi2 == 9, 'the QER names the QFI 9, the packet has %d' % qfi2
            assert sn1 == 0x01020304 and sn2 == 0x01020304, 'DL MBS QFI Sequence Number %s/%s, it is forwarded unmodified' % (sn1, sn2)
            assert b'mbs-data' in h1['tpdu'] and b'mbs-data' in h2['tpdu'], 'the T-PDU is not the one that was sent'
            # a packet of a flow that no DL PDR of the second session has the QFI of is not forwarded to it
            send_to_tunnel(teid, qfi=6)
            g1, g2 = drain(p1), drain(p2)
            assert len(g1) == 1 and not g2, 'QFI 6: copies %d/%d, only the PDR without QFI takes it' % (len(g1), len(g2))
            # without the number the frame has none
            send_to_tunnel(teid, qfi=5)
            g1 = drain(p1)
            assert len(g1) == 1 and container_of(g1[0])[1] is None, 'a number came from nowhere'
        finally:
            for s in (s1, s2, s3):
                H.U.delete(s)
    finally:
        for p in (p1, p2, p3):
            p.close()


# Case 46390eddc9d8.
# TS 23.247 V19.3.0 clause 7.2.3.5: “When the UPF forwards the received MBS data packet, the sequence number shall not be changed.”
# TS 38.300 V19.5.0 clause 16.10.5.3.3: “Minimization of data loss and duplication avoidance may be applied by means of identical MBS QFI SNs received over the shared NG-U tunnel against those received over unicast NG-U tunnels or forwarding tunnels.”
# A packet that the UPF forwards from one data forwarding tunnel to the next (the PDR has the Access as source and the FAR the Access
# as destination) has the DL MBS QFI Sequence Number of the packet it received, as the packet of the individual delivery has it.
@test
def t_8ace1c90c4a7_6e1a524bd29e_a_data_forwarding_tunnel_keeps_the_dl_mbs_qfi_sequence_number():
    peer, = peers('127.0.0.44')
    try:
        r = H.U.establish(smf_request(0xa0f1, dl_pdr(1, None, src_if=0), fwd_far(1, '127.0.0.44', 0x4444)))
        s = H.accepted(r, 'forwarding session')
        try:
            created = dict(H.parse_ies(created_pdr_f_teids(r)[0]))
            f = created[T_FTEID]
            teid = struct.unpack('>I', f[1:5])[0]
            send_to_tunnel(teid, qfi=9, sn=0x0a0b0c0d)
            got = drain(peer)
            assert len(got) == 1, 'forwarded packets %d' % len(got)
            qfi, sn, g = container_of(got[0])
            assert g['teid'] == 0x4444 and qfi == 9, 'TEID %x, QFI %s' % (g['teid'], qfi)
            assert sn == 0x0a0b0c0d, 'DL MBS QFI Sequence Number %s, the packet had 0x0a0b0c0d' % sn
            # a packet without the number is forwarded without one
            send_to_tunnel(teid, qfi=9)
            got = drain(peer)
            assert len(got) == 1 and container_of(got[0])[1] is None, 'a number came from nowhere'
        finally:
            H.U.delete(s)
    finally:
        peer.close()


# Case 2e78c0964714.
# TS 29.244 V19.6.0 clause 8.2.64: “the GTP-U Extension Header Deletion field (octet 6) shall be present to delete GTP-U extension header(s) from incoming GTP-PDUs.”
# TS 29.244 V19.6.0 clause 8.2.64: “The PSA UPF shall store GTP-U extension header(s) required to be forwarded and that are not requested to be deleted by the GTP-U Extension Header Deletion field”
# The PDU Session Container of the MBS data (the QFI and the DL MBS QFI Sequence Number) is deleted when the Outer Header Removal of
# the PDR asks for it, and it is stored for the packet that goes on when the field is absent or does not ask for it.
@test
def t_N19mb_the_pdu_session_container_is_deleted_when_the_outer_header_removal_says_so():
    m = mbs(8)
    p1, p2, p3, p4 = peers('127.0.0.41', '127.0.0.42', '127.0.0.43', '127.0.0.44')
    ohr_delete, ohr_keep, ohr_absent = b'\x06\x01', b'\x06\x00', b'\x06'
    try:
        # the first PDR deletes the container, the others keep it (the field says no, or the IE ends with the description)
        r1 = H.U.establish(smf_request(0xa051, dl_pdr(1, m, ohr=ohr_delete), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m)))
        s1 = H.accepted(r1, 'delete')
        r2 = H.U.establish(smf_request(0xa052, dl_pdr(1, m, ohr=ohr_keep), fwd_far(1, '127.0.0.42', 0x2222), ctrl(m)))
        s2 = H.accepted(r2, 'keep')
        r3 = H.U.establish(smf_request(0xa053, dl_pdr(1, m, ohr=ohr_absent), fwd_far(1, '127.0.0.43', 0x3333), ctrl(m)))
        s3 = H.accepted(r3, 'absent')
        # the container is deleted, and the QFI that the QER names is the one of the packet that goes on
        r4 = H.U.establish(smf_request(0xa054, dl_pdr(1, m, qer_id=1, ohr=ohr_delete), fwd_far(1, '127.0.0.44', 0x4444),
                                       H.qer(qer_id=1, qfi=9), ctrl(m)))
        s4 = H.accepted(r4, 'delete with a QER')
        try:
            teid = n4_infos(r1)[0]['tunnel'][0]
            send_to_tunnel(teid, qfi=5, sn=0x01020304)
            g1, g2, g3, g4 = drain(p1), drain(p2), drain(p3), drain(p4)
            assert len(g1) == 1 and len(g2) == 1 and len(g3) == 1 and len(g4) == 1, \
                'copies %d/%d/%d/%d' % (len(g1), len(g2), len(g3), len(g4))
            h1 = H.gtpu_parse(g1[0])
            assert h1['ext'] == [], 'the container was not deleted: %s' % h1['ext']
            assert b'mbs-data' in h1['tpdu'], 'the T-PDU is not the one that was sent'
            for g, name in ((g2[0], 'the field says no'), (g3[0], 'the field is absent')):
                qfi, sn, _ = container_of(g)
                assert qfi == 5 and sn == 0x01020304, '%s: QFI %s, number %s' % (name, qfi, sn)
            qfi4, sn4, _ = container_of(g4[0])
            assert qfi4 == 9 and sn4 is None, 'with the QER: QFI %s, number %s' % (qfi4, sn4)
        finally:
            for s in (s1, s2, s3, s4):
                H.U.delete(s)
    finally:
        for p in (p1, p2, p3, p4):
            p.close()


# TS 29.244 V19.6.0 clause 5.34.3.2: “or with a new Forwarding Action Rule with the Apply Action set to "Drop" if the SMF wishes to maintain the MBS data reception over N19mb but suspends the delivery of the data to the UE's PDU session”
# TS 29.244 V19.6.0 clause 5.34.3.2: “associating the DL PDR(s) of the MBS QoS flows with the FAR provisioned with the N3 DL F-TEID to forward packets”
@test
def t_438802d3e9fc_N19mb_drop_keeps_the_reception_and_stops_the_delivery():
    m = mbs(7)
    p1, = peers('127.0.0.41')
    try:
        r = H.U.establish(smf_request(0xa041, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111, apply=APPLY_DROP), ctrl(m)))
        s = H.accepted(r, 'DROP')
        try:
            teid = n4_infos(r)[0]['tunnel'][0]
            send_to_tunnel(teid)
            assert not drain(p1), 'delivered with DROP'
            u = H.modify(s, H.update_far(1, apply=APPLY_FORW))
            assert u and H.cause(u) == CAUSE_ACCEPTED, 'Update FAR: %s' % (u and H.cause(u))
            assert not n4_infos(u), 'the tunnel is reported again: %s' % n4_infos(u)
            send_to_tunnel(teid)
            assert len(drain(p1)) == 1, 'not delivered after FORW'
        finally:
            H.U.delete(s)
    finally:
        p1.close()


# TS 29.244 V19.6.0 clause 5.34.3.2: “In the PFCP Session Modification Response message, the UPF shall include the indication "N19DTR" (N19mb Downlink Tunnel Removal) in the MBSN4Resp-Flags IE indicating the N19mb DL Tunnel is to be removed if the UPF was requested to remove the DL PDRs of the MBS session for the PFCP session and this was the last PFCP session associated with the N19mb DL Tunnel in the UPF.”
# TS 29.244 V19.6.0 clause 5.34.3.2: “In the former case, when all the DL PDR(s) that were created to receive the MBS session data have been removed, the UPF shall consider that the PFCP session (PDU session) is no longer associated with the MBS session”
@test
def t_8ca2716462b3_c6b91b3766a6_N19mb_tunnel_removal_is_reported_with_the_last_pfcp_session():
    m = mbs(8)
    p1, p2 = peers('127.0.0.41', '127.0.0.42')
    try:
        r1 = H.U.establish(smf_request(0xa051, dl_pdr(1, m), dl_pdr(2, m, qfi=6), fwd_far(1, '127.0.0.41', 0x1111),
                                       fwd_far(2, '127.0.0.41', 0x1112), ctrl(m)))
        s1 = H.accepted(r1, 'first')
        r2 = H.U.establish(smf_request(0xa052, dl_pdr(1, m), fwd_far(1, '127.0.0.42', 0x2222), ctrl(m)))
        s2 = H.accepted(r2, 'second')
        try:
            teid = n4_infos(r1)[0]['tunnel'][0]
            # one of the two DL PDRs of the first session goes: it is still associated
            u = H.modify(s1, *remove_flow(2))
            assert u and H.cause(u) == CAUSE_ACCEPTED
            assert not n4_infos(u), 'N4 Information for a session that is still associated: %s' % n4_infos(u)
            # the last DL PDR of the first session goes: the second is still associated, the tunnel stays
            u = H.modify(s1, *remove_flow(1))
            assert u and H.cause(u) == CAUSE_ACCEPTED
            assert not n4_infos(u), 'N19DTR while the second session is associated: %s' % n4_infos(u)
            send_to_tunnel(teid)
            assert not drain(p1) and len(drain(p2)) == 1, 'the data goes to the sessions that are associated'
            # the last DL PDR of the last session goes
            u = H.modify(s2, *remove_flow(1))
            assert u and H.cause(u) == CAUSE_ACCEPTED
            infos = n4_infos(u)
            assert len(infos) == 1 and infos[0]['id'] == m[4:], 'N4 Information %s' % infos
            assert infos[0]['flags'] == N19DTR, 'MBSN4Resp-Flags %s, N19DTR expected' % infos[0]['flags']
            send_to_tunnel(teid)
            assert not drain(p1) and not drain(p2), 'data of a removed tunnel was forwarded'
        finally:
            H.U.delete(s1)
            H.U.delete(s2)
        # a new association gets a new tunnel
        r3 = H.U.establish(smf_request(0xa053, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m)))
        s3 = H.accepted(r3, 'association after the removal')
        try:
            assert n4_infos(r3)[0]['flags'] == NN19DT, 'NN19DT %s' % n4_infos(r3)[0]['flags']
        finally:
            H.U.delete(s3)
    finally:
        p1.close()
        p2.close()


# TS 29.244 V19.6.0 clause 5.34.3.2: “The UPF shall also set the indication "N19DTR" (N19mb Downlink Tunnel Removal) in the MBSN4Resp-Flags IE indicating the N19mb DL Tunnel is to be removed in the PFCP Session Deletion Response message when the SMF deleted the last PFCP session who was associated with the N19mb DL Tunnel in the UPF.”
@test
def t_f3b45b0b6ae2_N19mb_deletion_of_the_last_pfcp_session_reports_the_removal():
    m = mbs(9)
    r1 = H.U.establish(smf_request(0xa061, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m)))
    s1 = H.accepted(r1, 'first')
    r2 = H.U.establish(smf_request(0xa062, dl_pdr(1, m), fwd_far(1, '127.0.0.42', 0x2222), ctrl(m)))
    s2 = H.accepted(r2, 'second')
    d = H.U.delete(s1)
    assert d and H.cause(d) == CAUSE_ACCEPTED
    assert not n4_infos(d), 'N19DTR with a session still associated: %s' % n4_infos(d)
    d = H.U.delete(s2)
    assert d and H.cause(d) == CAUSE_ACCEPTED
    infos = n4_infos(d)
    assert len(infos) == 1 and infos[0]['flags'] == N19DTR and infos[0]['id'] == m[4:], 'Deletion Response N4 Information %s' % infos


# TS 29.244 V19.6.0 table 7.5.2.1-1: “This IE shall be included if the correspond PDU session shall be associated with an MBS session, or with an MBS session and Area Session ID for a location dependent MBS service.”
@test
def t_N19mb_association_needs_the_control_information():
    m = mbs(10)
    r = H.U.establish(smf_request(0xa071, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111)))
    assert r and H.cause(r) == H.CAUSE_CONDITIONAL_MISSING, 'cause %s' % (r and H.cause(r))
    assert H.offending(r) == T_N4_CTRL, 'offending IE %s' % (r and H.offending(r))
    # the IE names an MBS session that no DL PDR receives
    r = H.U.establish(smf_request(0xa072, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m), ctrl(mbs(11))))
    assert r and H.cause(r) == H.CAUSE_CONDITIONAL_MISSING, 'cause %s' % (r and H.cause(r))
    # a malformed MBS Session Identifier
    r = H.U.establish(smf_request(0xa073, dl_pdr(1, ie(T_MBS_ID, b'')), fwd_far(1, '127.0.0.41', 0x1111), ctrl(ie(T_MBS_ID, b''))))
    assert r and H.cause(r) == H.CAUSE_MANDATORY_INCORRECT, 'cause %s' % (r and H.cause(r))
    assert H.offending(r) == T_MBS_ID, 'offending IE %s' % (r and H.offending(r))


# TS 29.244 V19.6.0 clause 5.34.3.2: “the Local F-TEID set to the "N19mb DL F-TEID" for the MBS Session (or for the MBS session and Area Session ID for a location dependent MBS service) which is known by the SMF.”
@test
def t_N19mb_local_f_teid_that_is_not_the_tunnel_is_refused():
    m = mbs(12)
    r = H.U.establish(smf_request(0xa081, dl_pdr(1, m, f_teid=0x0badbeef), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m)))
    assert r is not None, 'no response'
    assert H.cause(r) == 71, 'cause %s, Invalid F-TEID allocation option (71) expected' % H.cause(r)
    assert H.offending(r) == T_FTEID, 'offending IE %s' % H.offending(r)


# TS 29.244 V19.6.0 clause 5.34.3.2: “the SMF shall associate the PDU session with the multicast MBS session by sending a PFCP Session Establishment or Modification Request message to the UPF”
@test
def t_N19mb_modification_associates_a_session_that_exists():
    m = mbs(13)
    p1, = peers('127.0.0.41')
    try:
        # an ordinary PDU session first (a DL PDR that receives no MBS session), then the association
        r = H.U.establish(smf_request(0xa091, dl_pdr(9, None, f_teid=None), fwd_far(9, '127.0.0.41', 0x9999)))
        s = H.accepted(r, 'session that is not associated')
        try:
            assert not n4_infos(r), 'N4 Information without an association'
            u = H.modify(s, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m))
            assert u and H.cause(u) == CAUSE_ACCEPTED, 'cause %s' % (u and H.cause(u))
            infos = n4_infos(u)
            assert len(infos) == 1 and infos[0]['flags'] == NN19DT and infos[0]['tunnel'], 'Modification Response N4 Information %s' % infos
            send_to_tunnel(infos[0]['tunnel'][0])
            assert len(drain(p1)) == 1, 'MBS data not delivered after the association'
        finally:
            H.U.delete(s)
    finally:
        p1.close()


# TS 29.244 V19.6.0 clause 8.2.25: “UPF supports sending MBS multicast session data to associated PDU sessions using 5GC individual delivery.”
@test
def t_a179b97f24d8_MBSN4_is_advertised_by_the_upf():
    feat = dict(H.parse_ies(H.U.assoc_rsp[8:]))[43]
    assert len(feat) >= 7 and feat[11 - 5] & 0x02, 'MBSN4 (octet 11 bit 2) is not set in the UP Function Features: %s' % feat.hex()


# TS 29.244 V19.6.0 Table 7.5.3.1-5: “MBSN4Resp-Flags | C | This IE shall be included if at least one of the flags is set to "1". NOTE 2. - NN19DT (New N19mb Downlink Tunnel): the UPF shall set this flag if it has allocated a new N19mb DL TEID for the MBS session; - JMTI (Joined N19mb Multicast Tree Indication): the UPF shall set this flag if it has joined the multicast tree from the MB-UPF; - N19DTR (N19mb Downlink Tunnel Removal): the UPF shall set this flag if it is about to remove the N19mb DL Tunnel for receiving the MBS session data. | - | - | - | X | - | MBSN4Resp-Flags”
# Each flag is set for what the UPF did and for nothing else: NN19DT when it allocated the TEID (not for the second session, which finds it),
# JMTI when it joined the group (and then no tunnel is allocated), N19DTR when it removes the tunnel.
@test
def t_79bdd841b251_the_upf_sets_nn19dt_jmti_and_n19dtr_for_what_it_did():
    m, mc = mbs(30), mbs(31)
    group = '239.77.0.40'
    r1 = H.U.establish(smf_request(0xa201, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m)))
    s1 = H.accepted(r1, 'allocation of the tunnel')
    r2 = H.U.establish(smf_request(0xa202, dl_pdr(1, m), fwd_far(1, '127.0.0.42', 0x2222), ctrl(m)))
    s2 = H.accepted(r2, 'the tunnel exists')
    r3 = H.U.establish(smf_request(0xa203, dl_pdr(1, mc, f_teid=None), fwd_far(1, '127.0.0.43', 0x3333), ctrl(mc, extra=[group_ie(group, 0x00cafe01)])))
    s3 = H.accepted(r3, 'the group is joined')
    try:
        assert n4_infos(r1)[0]['flags'] == NN19DT, 'new tunnel: flags %s' % n4_infos(r1)[0]['flags']
        i2 = info_for(r2, m)
        assert i2 is not None and not (i2['flags'] or 0) & (NN19DT | JMTI | N19DTR), 'the tunnel existed: flags %s' % i2['flags']
        i3 = info_for(r3, mc)
        assert i3 is not None and i3['flags'] == JMTI and i3['tunnel'] is None, 'group joined: %s' % i3
        # the sessions leave one after the other: only the last one's removal sets N19DTR
        u = H.modify(s1, *remove_flow(1))
        assert u and H.cause(u) == CAUSE_ACCEPTED and not n4_infos(u), 'first removal: %s' % n4_infos(u)
        u = H.modify(s2, *remove_flow(1))
        assert u and H.cause(u) == CAUSE_ACCEPTED, 'second removal'
        assert [i['flags'] for i in n4_infos(u)] == [N19DTR], 'last removal: %s' % n4_infos(u)
    finally:
        for s in (s1, s2, s3):
            H.U.delete(s)


# ---- multicast transport over N19mb -------------------------------------------------------------------------------------

def lo_groups():
    """The IPv4 groups joined on lo, which the route of the group gives, as dotted strings, from /proc/net/igmp."""
    out, dev = set(), None
    for line in open('/proc/net/igmp').read().splitlines()[1:]:
        if not line.startswith('\t'):
            dev = line.split()[1].rstrip(':')
        elif dev == 'lo':
            out.add(socket.inet_ntoa(bytes.fromhex(line.split()[0])[::-1]))
    return out


def lo_sources():
    """(group, source) pairs of the source filters on lo, from /proc/net/mcfilter."""
    out = set()
    for line in open('/proc/net/mcfilter').read().splitlines()[1:]:
        f = line.split()
        if len(f) > 3 and f[1] == 'lo':
            out.add((socket.inet_ntoa(struct.pack('>I', int(f[2], 16))), socket.inet_ntoa(struct.pack('>I', int(f[3], 16)))))
    return out


def group_ie(group, c_teid, source='127.0.0.1'):
    """The Multicast Transport Information of the MBS Session N4 Control Information: the low layer SSM and the C-TEID the
    MB-UPF allocated (TS 29.244 clause 8.2.207)."""
    return H.mti(c_teid, socket.inet_aton(group), socket.inet_aton(source))


def send_to_group(group, c_teid, qfi=5, sn=None, source='127.0.0.1'):
    """What the MB-UPF sends over multicast: the G-PDU with the C-TEID to the group, port 2152."""
    sk = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sk.bind((source, 0))
    sk.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(source))
    sk.sendto(n19mb_packet(c_teid, qfi=qfi, sn=sn), (group, 2152))
    sk.close()


# TS 29.244 V19.6.0 clause 5.34.3.1: “the UPF shall join the multicast group to receive MBS session data if multicast transport applies over N19mb.”
# TS 29.244 V19.6.0 clause 5.34.3.2: “an indication "JMTI"(Joined N19mb Multicast Tree Indication) in the MBSN4Resp-Flags IE indicating if the UPF has joined the multicast tree from MB-UPF, if the Multicast Transport Information was included in the request message.”
# TS 29.244 V19.6.0 clause 5.34.3.2: “from the low layer Multicast transport address (where the packets shall be identified by the low layer Multicast transport address) when multicast transport is used”
@test
def t_0791f538ab9b_1a50608a5ece_808b5a6c3680_e45e7c944835_N19mb_multicast_group_is_joined_and_the_data_replicated():
    m = mbs(20)
    group, c_teid = '239.77.0.1', 0x00abcdef
    p1, p2 = peers('127.0.0.41', '127.0.0.42')
    try:
        r1 = H.U.establish(smf_request(0xa101, dl_pdr(1, m, f_teid=None), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m, extra=[group_ie(group, c_teid)])))
        s1 = H.accepted(r1, 'multicast transport')
        r2 = H.U.establish(smf_request(0xa102, dl_pdr(1, m, f_teid=None, qfi=5, qer_id=1), fwd_far(1, '127.0.0.42', 0x2222), H.qer(qer_id=1, qfi=9),
                                       ctrl(m, extra=[group_ie(group, c_teid)])))
        s2 = H.accepted(r2, 'second session, the group is joined')
        try:
            for r in (r1, r2):
                infos = n4_infos(r)
                assert len(infos) == 1 and infos[0]['flags'] == JMTI, 'N4 Information %s, JMTI only is expected' % infos
                assert infos[0]['tunnel'] is None, 'N19mb DL Tunnel ID although it was not asked for'
            assert H.settled(lambda: group in lo_groups()), 'group %s not joined: %s' % (group, lo_groups())
            assert (group, '127.0.0.1') in lo_sources(), 'the join is not source specific: %s' % lo_sources()
            send_to_group(group, c_teid, qfi=5, sn=77)
            g1, g2 = drain(p1), drain(p2)
            assert len(g1) == 1 and len(g2) == 1, 'copies %d/%d' % (len(g1), len(g2))
            q1, n1, h1 = container_of(g1[0])
            q2, n2, h2 = container_of(g2[0])
            assert (q1, n1, h1['teid']) == (5, 77, 0x1111) and (q2, n2, h2['teid']) == (9, 77, 0x2222), 'QFI/SN/TEID %s %s' % ((q1, n1, h1['teid']), (q2, n2, h2['teid']))
            # a packet with another TEID is not the MBS session's
            send_to_group(group, c_teid + 1)
            assert not drain(p1) and not drain(p2), 'a packet of another TEID was forwarded'
            # one session leaves: the group stays for the other
            H.U.delete(s1)
            assert group in lo_groups(), 'the group was left with a session still associated'
            send_to_group(group, c_teid)
            assert not drain(p1) and len(drain(p2)) == 1, 'after the first session was deleted'
            s1 = None
        finally:
            if s1:
                H.U.delete(s1)
            H.U.delete(s2)
        assert H.settled(lambda: group not in lo_groups()), 'the last session left the group joined: %s' % lo_groups()
    finally:
        p1.close()
        p2.close()


# TS 29.244 V19.6.0 clause 5.34.3.2: “upon receipt of such a request, the UPF shall send an IGMP JOIN request to join the multicast tree to receive the MBS session data from the new MB-UPF and it shall leave delivery from the previous multicast address that was in use for the MBS session.”
# TS 29.244 V19.6.0 clause 5.34.3.2: “The UPF shall set the indication "JMTI"(Joined N19mb Multicast Tree Indication) in the MBSN4Resp-Flags IE in the PFCP Session Modification Response to indicate that the UPF has joined the multicast tree from MB-UPF.”
@test
def t_26f994ef16b7_N19mb_multicast_address_changes_after_an_mb_upf_failure():
    m = mbs(21)
    old, new = '239.77.0.2', '239.77.0.3'
    p1, = peers('127.0.0.41')
    try:
        r = H.U.establish(smf_request(0xa111, dl_pdr(1, m, f_teid=None), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m, extra=[group_ie(old, 0x111111)])))
        s = H.accepted(r, 'the old group')
        try:
            assert H.settled(lambda: old in lo_groups()), 'old group not joined'
            u = H.modify(s, ctrl(m, extra=[group_ie(new, 0x222222)]))
            assert u and H.cause(u) == CAUSE_ACCEPTED, 'Modification: %s' % (u and H.cause(u))
            infos = n4_infos(u)
            assert len(infos) == 1 and infos[0]['flags'] == JMTI, 'Modification Response N4 Information %s' % infos
            assert H.settled(lambda: new in lo_groups() and old not in lo_groups()), 'groups %s' % lo_groups()
            send_to_group(old, 0x111111)
            assert not drain(p1), 'data of the old group'
            send_to_group(new, 0x222222)
            assert len(drain(p1)) == 1, 'data of the new group not forwarded'
        finally:
            H.U.delete(s)
        assert H.settled(lambda: new not in lo_groups()), 'the group was not left with the session'
    finally:
        p1.close()


# TS 29.244 V19.6.0 clause 7.5.2.1: “This IE shall be present to include a low layer source specific multicast address information (i.e. multicast destination address and related source IP address) and a GTP-U Common Tunnel EndPoint Identifier (C-TEID) which was allocated by the MB-UPF, if IP multicast transport is used over N19mb.”
@test
def t_N19mb_multicast_transport_information_that_is_not_valid():
    m = mbs(22)
    rules = lambda info: smf_request(0xa121, dl_pdr(1, m, f_teid=None), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m, extra=[info]))
    r = H.U.establish(rules(group_ie('10.1.1.9', 1)))
    assert r and H.cause(r) == H.CAUSE_MANDATORY_INCORRECT and H.offending(r) == 306, 'a group that is not multicast: cause %s offending %s' % (r and H.cause(r), r and H.offending(r))
    r = H.U.establish(rules(H.ie(306, b'\x00' + struct.pack('>I', 1) + b'\x04' + socket.inet_aton('239.77.0.4') + b'\x44' + b'\x00' * 16)))
    assert r and H.cause(r) == H.CAUSE_MANDATORY_INCORRECT, 'a source of another family: cause %s' % (r and H.cause(r))
    r = H.U.establish(rules(H.ie(306, b'\x00\x00')))
    assert r and H.cause(r) == H.CAUSE_MANDATORY_INCORRECT, 'a truncated IE: cause %s' % (r and H.cause(r))
    assert '239.77.0.4' not in lo_groups(), 'a request that failed joined a group'


# TS 29.244 V19.6.0 clause 5.34.3.2: “The indications "JMTI" and "NN19DT" are defined to help the SMF to determine if it needs to communicate with the MB-SMF”
@test
def t_N19mb_multicast_and_tunnel_may_be_asked_together():
    m = mbs(23)
    p1, = peers('127.0.0.41')
    try:
        r = H.U.establish(smf_request(0xa131, dl_pdr(1, m), fwd_far(1, '127.0.0.41', 0x1111), ctrl(m, extra=[group_ie('239.77.0.5', 0x333333)])))
        s = H.accepted(r, 'both')
        try:
            infos = n4_infos(r)
            assert len(infos) == 1 and infos[0]['flags'] == NN19DT | JMTI and infos[0]['tunnel'], 'N4 Information %s' % infos
            send_to_tunnel(infos[0]['tunnel'][0])
            assert len(drain(p1)) == 1, 'data of the tunnel'
            send_to_group('239.77.0.5', 0x333333)
            assert len(drain(p1)) == 1, 'data of the group'
        finally:
            H.U.delete(s)
    finally:
        p1.close()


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
