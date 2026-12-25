"""PFCP-level tests of the stop and the resume of the usage measurement for the pause of charging in the UPF (TS 29.244 V19.6.0 clause 5.30):
the SUMPC and RUMUC flags of the PFCPSMReq-Flags IE, the SUMPC flag of the PFCPSEReq-Flags IE, and the CIAM and INAM flags of the Measurement
Information IE stop and resume the usage measurement of the URRs that have the ASPOC flag.

Cases of board 84: 80ca162fb2a4 (the SMF sets RUMUC, tested in tests/unit/smf-charging-pause-test.c, which sends what this test receives).

Runs on the harness of n4mb_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the SMF side played by this script,
the UEs as the source of the GTP-U packets that the test sends. The uplink packets of the PDU session leave by the TUN device (N6), and the
volume that the URR measures is read with a Query URR.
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
_spec = importlib.util.spec_from_file_location('iptv_test', os.path.join(here, 'iptv_test.py'))
I = importlib.util.module_from_spec(_spec)
sys.modules['iptv_test'] = I
_spec.loader.exec_module(I)
I.H = H                 # one harness for both: the helpers of iptv_test use the UPF that this script starts
sys.modules['n4mb_test'] = H

ie = H.ie
T_FTEID, T_UE_IP, T_PDN_TYPE, T_URR_ID, T_UPDATE_URR, T_MEAS_INFO, T_DST_IF_TYPE = 21, 93, 113, 81, 13, 100, 160   # the 3GPP Interface Type IE
T_SMREQ_FLAGS, T_SEREQ_FLAGS = 49, 186
SRC_ACCESS, SRC_CORE = 0, 1
DST_CORE = 1
N6 = 17                         # the Destination Interface Type N6
N3 = 11                         # the Source Interface Type N3 3GPP Access: the UPF takes the subnet of the UE address for the packet
ASPOC, INAM, CIAM = 0x40, 0x02, 0x80
SUMPC_SM, RUMUC_SM = 0x08, 0x10     # PFCPSMReq-Flags
SUMPC_SE = 0x02                     # PFCPSEReq-Flags
APPLY_FORW = 0x0200
FILTER = sys.argv[2:]
TESTS = []

UE_IP = '10.46.0.21'
PKT = 36                        # the IP packet of packet(): 20 octets of IP header, 8 of UDP header, 8 of payload


def test(f):
    TESTS.append(f)
    return f


def urr(n, meas_info=0):
    extra = [ie(T_MEAS_INFO, bytes([meas_info]))] if meas_info else []
    return H.create_urr(n, extra=extra)


def packet():
    return I.ipv4(17, UE_IP, '203.0.113.5', struct.pack('>HHHH', 4000, 5000, 16, 0) + b'pause-ok')


class Session:
    """A PFCP session of a PDU session: the uplink PDR with the URRs, its FAR to N6, and the downlink PDR that gives the session its address."""
    def __init__(self, cp_seid, urrs, uplink_urr_ids, flags=None):
        ul = [ie(H.T_PDR_ID, struct.pack('>H', 1)), ie(H.T_PRECEDENCE, struct.pack('>I', 100)),
              ie(H.T_PDI, [ie(H.T_SRC_IF, bytes([SRC_ACCESS])), ie(T_FTEID, b'\x05'), ie(T_DST_IF_TYPE, bytes([N3]))]),
              ie(H.T_FAR_ID, struct.pack('>I', 1))]
        ul += [ie(T_URR_ID, struct.pack('>I', n)) for n in uplink_urr_ids]
        dl = [ie(H.T_PDR_ID, struct.pack('>H', 2)), ie(H.T_PRECEDENCE, struct.pack('>I', 100)),
              ie(H.T_PDI, [ie(H.T_SRC_IF, bytes([SRC_CORE])), ie(T_UE_IP, b'\x02' + socket.inet_aton(UE_IP))]), ie(H.T_FAR_ID, struct.pack('>I', 2))]
        far_ul = ie(H.T_CREATE_FAR, [ie(H.T_FAR_ID, struct.pack('>I', 1)), ie(H.T_APPLY, struct.pack('>H', APPLY_FORW)),
                                     ie(I.T_FWD_PARAMS, [ie(H.T_DST_IF, bytes([DST_CORE])), ie(T_DST_IF_TYPE, bytes([N6]))])])
        far_dl = I.fwd_far(2, '127.0.0.41', 0x4101)
        rules = [ie(H.T_CREATE_PDR, ul), ie(H.T_CREATE_PDR, dl), far_ul, far_dl, ie(T_PDN_TYPE, b'\x01')] + list(urrs)
        if flags is not None:
            rules.append(ie(T_SEREQ_FLAGS, bytes([flags])))
        self.r = H.U.establish(I.request(cp_seid, *rules))
        self.s = H.accepted(self.r, 'the PFCP session')
        self.teid = I.uplink_teid(self.r)

    def send(self, n):
        for _ in range(n):
            I.from_ue(self.teid, packet())

    def volume(self, urr_id):
        """The volume that the URR measured since the last Query URR."""
        m = H.modify(self.s, H.query_urr(urr_id))
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'Query URR: cause %s' % (H.cause(m) if m else None)
        found = []
        for t, v in m['ies']:
            if t != 78:                                     # a Usage Report of the Session Modification Response
                continue
            d = dict(H.parse_ies(v))
            if struct.unpack('>I', d[T_URR_ID])[0] != urr_id:
                continue
            vm = d[66]                                      # Volume Measurement: the flags, then the total, the uplink and the downlink volume
            assert vm[0] & 0x07 == 0x07, 'volume measurement flags %02x' % vm[0]
            found.append(struct.unpack('>Q', vm[9:17])[0])
        assert len(found) == 1, 'a Query URR gave %d reports for URR %d' % (len(found), urr_id)
        return found[0]

    def close(self):
        H.U.delete(self.s)


# ---- the tests ----------------------------------------------------------------------------------------------------------------

# TS 29.244 V19.6.0 clause 5.30: “When both the CP function and the UP function support the NSPOC feature, the CP function (PGW-C, or (H-)SMF) may set the ASPOC bit to "1" in the Measurement Information included in the URR if the URR is intended for charging, to request the UP function to stop the usage measurement for the URR when receiving Start Pause of Charging indication from the peer downstream GTP-U entity”
@test
def t_pc_the_association_response_has_the_nspoc_feature():
    ies = dict(H.parse_ies(H.U.assoc_rsp[8:]))
    features = ies[43]                  # UP Function Features, clause 8.2.25
    assert len(features) >= 6, 'the UP Function Features have %d octets' % len(features)
    assert features[5] & 0x04, 'octet 10 of the UP Function Features is %#x: the NSPOC flag (bit 3) is not set' % features[5]


# TS 29.244 V19.6.0 clause 5.30: “The UP function shall stop or resume the usage measurement for all the URRs with the "ASPOC" flag set to "1" upon receipt of a PFCP Session Establishment Request or PFCP Session Modification Request with the "SUMPC" or "RUMUC" flag set respectively, regardless the current value of the Inactive Measurement flag for a given URR.”
@test
def t_pc_sumpc_stops_the_measurement_of_an_aspoc_urr_and_rumuc_resumes_it():
    s = Session(0xd001, [urr(1, ASPOC)], [1])
    try:
        s.send(2)
        v = s.volume(1)
        assert v == 2 * PKT, 'the URR measures %d octets of two packets' % v
        m = H.modify(s.s, ie(T_SMREQ_FLAGS, bytes([SUMPC_SM])))
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'SUMPC: cause %s' % (H.cause(m) if m else None)
        s.send(2)
        assert s.volume(1) == 0, 'the URR measures after SUMPC'
        m = H.modify(s.s, ie(T_SMREQ_FLAGS, bytes([RUMUC_SM])))
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'RUMUC: cause %s' % (H.cause(m) if m else None)
        s.send(2)
        assert s.volume(1) == 2 * PKT, 'the URR does not measure after RUMUC'
    finally:
        s.close()


# TS 29.244 V19.6.0 clause 5.30: “NOTE 4: The UP function resumes the usage measurement for all URRs with the "ASPOC" flag set to "1" regardless if the usage measurement was stopped by the CP function using the "SUMPC" flag or using the Inactive Measurement flag per URR, or upon being notified by the downstream GTP-U entity using Tunnel Status message.”
@test
def t_pc_a_urr_without_aspoc_is_not_stopped():
    s = Session(0xd011, [urr(1, ASPOC), urr(2)], [1, 2])
    try:
        assert H.modify(s.s, ie(T_SMREQ_FLAGS, bytes([SUMPC_SM])))
        s.send(2)
        assert s.volume(1) == 0, 'the URR with ASPOC measures after SUMPC'
        assert s.volume(2) == 2 * PKT, 'the URR without ASPOC does not measure after SUMPC'
    finally:
        s.close()


# TS 29.244 V19.6.0 clause 5.30: “Only the "SUMPC" flag can be set in the PFCP Session Establishment Request message, e.g. during a restoration procedure for a UPF failure.”
# TS 29.244 V19.6.0 clause 5.30: “The UP function shall start the usage measurement for a URR with the "ASPOC" flag set to "1" unless both the "CIAM" and "INAM" flags are set to "1" or unless the "SUMPC" flag is set to 1 in the same message, when the URR is provisioned in a Create URR IE.”
@test
def t_pc_sumpc_in_the_establishment_starts_the_aspoc_urr_stopped():
    s = Session(0xd021, [urr(1, ASPOC)], [1], flags=SUMPC_SE)
    try:
        s.send(2)
        assert s.volume(1) == 0, 'the URR measures although the establishment has SUMPC'
        assert H.modify(s.s, ie(T_SMREQ_FLAGS, bytes([RUMUC_SM])))
        s.send(1)
        assert s.volume(1) == PKT, 'the URR does not measure after RUMUC'
    finally:
        s.close()


# TS 29.244 V19.6.0 clause 5.30: “The UP function shall stop or resume the usage measurement for a specific URR with the "ASPOC" flag set to "1" upon receipt of a PFCP Session Modification Request including an Update URR IE with the Measurement Information IE, according to the value of the "INAM" flag, if the "CIAM" flag is set to 1. If the "CIAM" flag is set to 0, the UP function shall ignore the "INAM" flag received in the Measurement Information for a URR with the "ASPOC" flag set to "1".”
@test
def t_pc_ciam_and_inam_stop_and_resume_one_aspoc_urr():
    s = Session(0xd031, [urr(1, ASPOC | CIAM | INAM)], [1])
    try:
        s.send(1)
        assert s.volume(1) == 0, 'the URR with CIAM and INAM measures from the start'
        m = H.modify(s.s, ie(T_UPDATE_URR, [ie(T_URR_ID, struct.pack('>I', 1)), ie(T_MEAS_INFO, bytes([ASPOC | INAM]))]))
        assert m and H.cause(m) == H.CAUSE_ACCEPTED
        s.send(1)
        assert s.volume(1) == 0, 'INAM without CIAM resumed the measurement'
        m = H.modify(s.s, ie(T_UPDATE_URR, [ie(T_URR_ID, struct.pack('>I', 1)), ie(T_MEAS_INFO, bytes([ASPOC | CIAM]))]))
        assert m and H.cause(m) == H.CAUSE_ACCEPTED
        s.send(1)
        assert s.volume(1) == PKT, 'CIAM with INAM at 0 did not resume the measurement'
    finally:
        s.close()


# TS 29.244 V19.6.0 clause 8.2.31: “Bits 4 and 5 shall not be set both to "1".”
@test
def t_pc_sumpc_and_rumuc_together_are_refused():
    s = Session(0xd041, [urr(1, ASPOC)], [1])
    try:
        m = H.modify(s.s, ie(T_SMREQ_FLAGS, bytes([SUMPC_SM | RUMUC_SM])))
        assert m and H.cause(m) == 69, 'the cause is %s, not 69 (Mandatory IE incorrect)' % (H.cause(m) if m else None)
        assert H.offending(m) == T_SMREQ_FLAGS, 'the offending IE is %s' % H.offending(m)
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
