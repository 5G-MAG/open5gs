"""PFCP-level tests of the UPF in front of an SMF set with one PFCP association for the set (the SSET feature, TS 29.244 V19.6.0 clause 5.22.2):
the association whose Node ID is the FQDN of the set, the requests that any SMF of the set sends, the sessions that the UPF moves to an
alternative PFCP entity, and the redirection that an SMF answers.

Cases of board 84: f4e4819d6d48 and 4363529bb324 (the requirements of clause 5.22 apply to the MB-SMF and the MB-UPF as well, which the UPF
treats as one with the SMF and the UPF: the PFCP associations and the PFCP sessions are the same objects).

Runs on the harness of n4mb_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the SMFs played by this script
(each with its own address and socket). The FQDN of the set is a name that never resolves (the .invalid top-level domain): the UPF takes the
address of the association request as the address of the SMF that sent it.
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

_spec = importlib.util.spec_from_file_location('vn_group_test', os.path.join(here, 'vn_group_test.py'))
V = importlib.util.module_from_spec(_spec)
sys.argv, _argv = sys.argv[:2], sys.argv
_spec.loader.exec_module(V)
sys.argv = _argv

ie = H.ie
FILTER = sys.argv[2:]
TESTS = []

CP_FUNCTION_SSET = 0x08       # octet 5 bit 4 of the CP Function Features (clause 8.2.58)
T_ALT_SMF = 178
T_NODE_ID_FQDN = 2            # the type of the Node ID with an FQDN (clause 8.2.38)
SESSION_REPORT_REQ, SESSION_REPORT_RSP = 56, 57
T_OLD_CP_F_SEID, T_SMF_CHANGE_REASON = 57, 382
CAUSE_REDIRECTION_REQUESTED = 78
UISR = 0x40


def test(f):
    TESTS.append(f)
    return f


def alternative(addr, ppe=False):
    """An Alternative SMF IP Address IE (clause 8.2.129): the V4 flag (bit 2) and the PPE flag (bit 3), the address."""
    return ie(T_ALT_SMF, bytes([0x02 | (0x04 if ppe else 0)]) + socket.inet_aton(addr))


def set_node_id(name):
    return ie(H.T_NODE_ID, bytes([T_NODE_ID_FQDN]) + H.fqdn(name))


class Smf:
    """An SMF of the set: its own address and socket. Only the first one has the PFCP association."""
    def __init__(self, addr):
        self.addr = addr
        self.seq = 800
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((addr, 8805))
        self.sock.settimeout(2.0)

    def nextseq(self):
        self.seq += 1
        return self.seq

    def associate(self, name, alternatives=(), sset=True):
        body = set_node_id(name) + ie(96, struct.pack('>I', 3900000000))
        if sset:
            body += ie(H.T_CP_FUNCTION_FEATURES, bytes([CP_FUNCTION_SSET]))
        body += b''.join(alternatives)
        r = H.Cp.xchg(self, H.msg(5, self.nextseq(), body))
        assert r, 'no response to the Association Setup Request'
        return dict(type=r[0][1], ies=H.parse_ies(r[0][8:]))

    xchg = H.Cp.xchg
    request = H.Cp.request
    report = H.Cp.report

    def session(self, name, cp_seid):
        """A PFCP session (an MBS session, with the UP inactivity timer to give it a report) that this SMF establishes; returns the UPF SEID."""
        ies = [set_node_id(name), H.fseid_at(cp_seid, self.addr)] + H.mc_request(cp_seid, b'\x02' + H.V4G, None)[2:]
        r = self.request(50, ies)
        assert r and H.cause(r) == H.CAUSE_ACCEPTED, 'the session of %s: %s' % (self.addr, r and H.cause(r))
        return H.upf_seid(r)

    def close(self):
        self.sock.close()


def move_received(smf, timeout):
    """Waits for the Session Report Request that moves a session to the SMF; returns (header SEID, IEs, datagram, source address), or None.
    The request is not answered: the caller does."""
    end = time.time() + timeout
    smf.sock.settimeout(0.3)
    try:
        while time.time() < end:
            try:
                d, addr = smf.sock.recvfrom(65535)
            except socket.timeout:
                continue
            if d[1] == 1:
                smf.sock.sendto(H.msg(2, int.from_bytes(d[4:7], 'big'), ie(96, struct.pack('>I', 3900000000))), addr)
                continue
            if d[1] != SESSION_REPORT_REQ:
                continue
            return struct.unpack('>Q', d[4:12])[0], H.parse_ies(d[16:]), d, addr
        return None
    finally:
        smf.sock.settimeout(2.0)


def answer_move(smf, received, upf_seid, new_cp_seid=None, redirect_to=None):
    """The SMF takes the session over with the CP F-SEID it assigns, or redirects the request to the entity at redirect_to."""
    seid_h, ies, d, addr = received
    if redirect_to:
        body = ie(H.T_CAUSE, bytes([CAUSE_REDIRECTION_REQUESTED])) + alternative(redirect_to)
    else:
        body = ie(H.T_CAUSE, b'\x01') + H.fseid_at(new_cp_seid, smf.addr)
    smf.sock.sendto(H.msg(SESSION_REPORT_RSP, int.from_bytes(d[12:15], 'big'), body, seid=upf_seid), addr)


def old_cp_f_seid(ies):
    v = dict(ies)[T_OLD_CP_F_SEID]
    return struct.unpack('>Q', v[1:9])[0], socket.inet_ntoa(v[9:13])


# ---- the tests ----------------------------------------------------------------------------------------------------------------

# TS 29.244 V19.6.0 clause 5.22.2: “The SMF shall indicate that it supports the SSET feature in the CP Function Features IE (see clause 8.2.58); this indicates to the UPF that the PFCP sessions established with this PFCP association can be successively controlled by different SMFs of an SMF set according to the procedure defined in this clause.”
# TS 29.244 V19.6.0 clause 5.22.2: “the Node ID in the PFCP Association Setup Request shall be set to an FQDN representing the SMF set.”
# TS 29.244 V19.6.0 clause 5.21.1: “A UPF supporting the SSET feature (see clause 5.22.2) or the MPAS feature (see clause 5.22.3) shall support UE IP address/prefix allocation in the UP function.”
@test
def t_sset_the_association_with_the_fqdn_of_the_set_is_accepted_and_the_features_are_advertised_when_configured():
    a = Smf('127.0.0.91')
    try:
        r = a.associate('sset1.smf-set.invalid')
        assert r['type'] == 6 and H.cause({'ies': r['ies']}) == H.CAUSE_ACCEPTED, 'the association of the FQDN of the set: %s' % r
        feats = dict(r['ies'])[43]
        assert not (feats[2] & 0x08) and not (feats[3] & 0x01), 'the UPF advertises SSET or MPAS without the configuration: %s' % feats.hex()
    finally:
        a.close()
    # the UPF has no UE IP address allocation (clause 5.21.1), so SSET and MPAS are advertised only when the configuration says so
    H.U.restart(extra_upf='  smf_set:\n    advertise: [sset, mpas]\n')
    a = Smf('127.0.0.91')
    try:
        r = a.associate('sset1.smf-set.invalid')
        feats = dict(r['ies'])[43]
        # 8.2.25: octet 7 bit 4 is SSET, octet 8 bit 1 is MPAS
        assert feats[2] & 0x08, 'no SSET in the UP Function Features: %s' % feats.hex()
        assert feats[3] & 0x01, 'no MPAS in the UP Function Features: %s' % feats.hex()
    finally:
        a.close()
        H.U.restart()


# TS 29.244 V19.6.0 clause 5.22.2: “Any SMF in the SMF set may issue requests to modify or delete the PFCP session, or to update or release the PFCP association. The UPF shall allow the related PFCP request to come from any other SMF from the same SMF set.”
@test
def t_sset_a_request_of_another_smf_of_the_set_is_served_and_answered_to_that_smf():
    name = 'sset2.smf-set.invalid'
    a, b, x = Smf('127.0.0.92'), Smf('127.0.0.93'), Smf('127.0.0.99')
    try:
        assert H.cause({'ies': a.associate(name, [alternative('127.0.0.93')])['ies']}) == H.CAUSE_ACCEPTED
        s = a.session(name, 0xe101)
        # an address that is not of the set gets no answer and changes nothing
        d = x.request(54, [], seid=s)
        assert d is None, 'an SMF that is not of the set got an answer: %s' % d
        m = b.request(H.MODIFICATION_REQUEST, [ie(H.T_UP_INACT, struct.pack('>I', 60))], seid=s)
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'a modification from the other SMF of the set: %s' % m
        d = b.request(54, [], seid=s)
        assert d and H.cause(d) == H.CAUSE_ACCEPTED, 'a deletion from the other SMF of the set: %s' % d
        gone = a.request(54, [], seid=s)
        assert gone and H.cause(gone) == H.CAUSE_CONTEXT_NOT_FOUND, 'the session is still there: %s' % gone
    finally:
        for p in (a, b, x):
            p.close()


# TS 29.244 V19.6.0 clause 5.22.2: “An SMF may also update, at any time, a PFCP session by including the CP F-SEID with the IPv4 or IPv6 address of a new SMF and/or a new SEID assigned by the new SMF in a PFCP Session Modification Request.”
@test
def t_sset_the_smf_that_gives_its_cp_f_seid_in_a_modification_controls_the_session():
    name = 'sset3.smf-set.invalid'
    a, b = Smf('127.0.0.94'), Smf('127.0.0.95')
    try:
        assert H.cause({'ies': a.associate(name, [alternative('127.0.0.95')])['ies']}) == H.CAUSE_ACCEPTED
        s = a.session(name, 0xe201)
        m = b.request(H.MODIFICATION_REQUEST, [set_node_id(name), H.fseid_at(0xe202, '127.0.0.95'), ie(H.T_UP_INACT, struct.pack('>I', 1))],
                      seid=s)
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'the takeover by a modification: %s' % m
        rep = b.report(s, 8)
        assert rep is not None, 'the report of the session did not go to the SMF that took it over'
        assert rep[0] == 0xe202, 'the report has the SEID 0x%x, the new CP F-SEID is 0xe202' % rep[0]
        assert a.request(54, [], seid=s) is not None
    finally:
        a.close()
        b.close()


# TS 29.244 V19.6.0 clause 5.22.2: “The UPF shall firstly use the IP addresses included in those Alternative SMF IP Address IE(s) with the PPE flag set to "1" (if available) whenever possible, then it may use the IP addresses included in the Alternative SMF IP Address IE(s) without the PPE flag set to "1", to contact an alternative PFCP entity.”
# TS 29.244 V19.6.0 clause 5.22.2: “When sending the request to another PFCP entity pertaining to the same SMF or to the new SMF, the UPF shall set the SEID field to zero in the PFCP header of the PFCP request and include the CP F-SEID assigned by the previous SMF in the request.”
# TS 29.244 V19.6.0 clause 5.22.2: “An SMF may redirect a UPF initiated PFCP session related request to another PFCP entity pertaining to the same SMF or to a different SMF in the SMF set by rejecting the request with the cause "Redirection Requested" and with the IP address of the new entity to contact.”
# TS 29.244 V19.6.0 clause 5.22.2: “When sending the redirected request to the new entity, the UPF shall set the SEID field to zero in the header of the PFCP request and include the CP F-SEID assigned by the previous SMF in the request.”
@test
def t_sset_an_smf_that_does_not_answer_has_its_sessions_moved_to_the_preferred_entity_and_a_redirection_is_followed():
    name = 'sset4.smf-set.invalid'
    a, b, c = Smf('127.0.0.96'), Smf('127.0.0.97'), Smf('127.0.0.98')
    try:
        # c is listed first and is not preferred: b has the PPE flag
        r = a.associate(name, [alternative('127.0.0.98'), alternative('127.0.0.97', ppe=True)])
        assert H.cause({'ies': r['ies']}) == H.CAUSE_ACCEPTED
        s = a.session(name, 0xe301)                   # from now on a does not answer
        got = move_received(b, 40)
        assert got is not None, 'no Session Report Request at the alternative entity with the PPE flag'
        seid_h, ies, d, addr = got
        assert seid_h == 0, 'the SEID of the header is 0x%x, not zero' % seid_h
        assert dict(ies)[H.T_REPORT_TYPE] == bytes([UISR]), 'the Report Type is %s, not UISR' % dict(ies)[H.T_REPORT_TYPE].hex()
        assert old_cp_f_seid(ies) == (0xe301, '127.0.0.96'), 'the Old CP F-SEID is %s' % (old_cp_f_seid(ies),)
        assert dict(ies)[T_SMF_CHANGE_REASON] == b'\x01', 'the SMF Change Reason is %s, not MPSNR' % dict(ies).get(T_SMF_CHANGE_REASON)
        assert move_received(c, 0.5) is None, 'the alternative without the PPE flag got the request first'
        answer_move(b, got, s, redirect_to='127.0.0.98')
        got = move_received(c, 5)
        assert got is not None, 'the redirected request did not come to the entity of the Alternative SMF IP Address'
        seid_h, ies, d, addr = got
        assert seid_h == 0, 'the SEID of the redirected request is 0x%x, not zero' % seid_h
        assert old_cp_f_seid(ies) == (0xe301, '127.0.0.96'), 'the Old CP F-SEID of the redirected request is %s' % (old_cp_f_seid(ies),)
        answer_move(c, got, s, new_cp_seid=0xe302)
        time.sleep(0.3)
        m = c.request(H.MODIFICATION_REQUEST, [ie(H.T_UP_INACT, struct.pack('>I', 1))], seid=s)
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'modification: %s' % m
        rep = c.report(s, 8)
        assert rep is not None and rep[0] == 0xe302, 'the report does not go to the entity that took the session over: %s' % (rep,)
        assert c.request(54, [], seid=s) is not None
    finally:
        for p in (a, b, c):
            p.close()


# TS 29.244 V19.6.0 clause 5.22.2: “The UPF shall initiate PFCP session related requests (e.g. PFCP Session Report Request) towards another PFCP entity pertaining to the same SMF or another SMF of the SMF Set, if the IP address included in the CP F-SEID assigned to the PFCP session is not responsive,”
@test
def t_sset_an_alternative_entity_that_does_not_answer_is_followed_by_the_next_one():
    name = 'sset5.smf-set.invalid'
    a, b, c = Smf('127.0.0.100'), Smf('127.0.0.101'), Smf('127.0.0.102')
    try:
        r = a.associate(name, [alternative('127.0.0.101', ppe=True), alternative('127.0.0.102')])
        assert H.cause({'ies': r['ies']}) == H.CAUSE_ACCEPTED
        s = a.session(name, 0xe401)                   # from now on a does not answer
        got = move_received(b, 40)
        assert got is not None, 'no Session Report Request at the alternative entity with the PPE flag'
        # b does not answer the request: the UPF takes the next alternative entity, after the retransmissions
        got = move_received(c, 30)
        assert got is not None, 'the request did not go to the next alternative entity when the first did not answer'
        seid_h, ies, d, addr = got
        assert seid_h == 0 and old_cp_f_seid(ies) == (0xe401, '127.0.0.100'), 'SEID 0x%x, Old CP F-SEID %s' % (seid_h, old_cp_f_seid(ies))
        answer_move(c, got, s, new_cp_seid=0xe402)
        time.sleep(0.3)
        assert c.request(54, [], seid=s) is not None
    finally:
        for p in (a, b, c):
            p.close()


# TS 29.244 V19.6.0 clause 5.22.2: “An SMF may also update, at any time, a PFCP session by including the CP F-SEID with the IPv4 or IPv6 address of a new SMF and/or a new SEID assigned by the new SMF in a PFCP Session Modification Request.”
@test
def t_sset_the_cp_f_seid_of_a_modification_of_a_pdu_session_is_the_one_it_is_moved_from_afterwards():
    name = 'sset6.smf-set.invalid'
    a, b, c = Smf('127.0.0.103'), Smf('127.0.0.104'), Smf('127.0.0.105')
    try:
        r = a.associate(name, [alternative('127.0.0.105', ppe=True), alternative('127.0.0.104')])
        assert H.cause({'ies': r['ies']}) == H.CAUSE_ACCEPTED
        rules = [V.pdr(1, 1, V.SRC_ACCESS, precedence=1000, f_teid=True), V.far(1, V.DST_CORE), ie(V.T_PDN_TYPE, b'\x01')]
        r = a.request(50, [set_node_id(name), H.fseid_at(0xe501, a.addr)] + rules)
        s = H.upf_seid(r)
        assert H.cause(r) == H.CAUSE_ACCEPTED, 'the PDU session of the SMF that has the association: %s' % H.cause(r)
        m = b.request(H.MODIFICATION_REQUEST, [set_node_id(name), H.fseid_at(0xe502, b.addr)], seid=s)
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'the modification with the CP F-SEID of the other SMF: %s' % m
        # from now on the SMFs do not answer: the session is moved from the SMF that gave its CP F-SEID last
        got = move_received(c, 50)
        assert got is not None, 'no Session Report Request at the alternative entity'
        seid_h, ies, d, addr = got
        assert old_cp_f_seid(ies) == (0xe502, '127.0.0.104'), 'the Old CP F-SEID is %s, the last CP F-SEID is (0xe502, 127.0.0.104)' % (old_cp_f_seid(ies),)
        answer_move(c, got, s, new_cp_seid=0xe503)
        time.sleep(0.3)
        assert c.request(54, [], seid=s) is not None
    finally:
        for p in (a, b, c):
            p.close()


# TS 29.244 V19.6.0 clause 5.22.2: “Any SMF in the SMF set may issue requests to modify or delete the PFCP session, or to update or release the PFCP association.”
# TS 29.244 V19.6.0 clause 6.2.8.3: “shall delete all the PFCP sessions related to that PFCP association locally, unless the MPAS feature (clause 5.22.3) is used and there is at least another PFCP association remaining established between the UPF and any SMF of the SMF set;”
@test
def t_sset_another_smf_of_the_set_updates_and_releases_the_association():
    name = 'sset7.smf-set.invalid'
    a, b = Smf('127.0.0.106'), Smf('127.0.0.107')
    try:
        assert H.cause({'ies': a.associate(name, [alternative('127.0.0.107')])['ies']}) == H.CAUSE_ACCEPTED
        s = a.session(name, 0xe601)
        r = b.xchg(H.msg(7, b.nextseq(), set_node_id(name) + alternative('127.0.0.108')))
        assert r and r[0][1] == 8 and H.cause({'ies': H.parse_ies(r[0][8:])}) == H.CAUSE_ACCEPTED, 'the Association Update Request of the other SMF: %s' % r
        r = b.xchg(H.msg(9, b.nextseq(), set_node_id(name)))
        assert r and r[0][1] == 10 and H.cause({'ies': H.parse_ies(r[0][8:])}) == H.CAUSE_ACCEPTED, 'the Association Release Request of the other SMF: %s' % r
        gone = H.U.delete(s)
        assert gone and H.cause(gone) == H.CAUSE_CONTEXT_NOT_FOUND, 'the session of the released association is still there: %s' % gone
    finally:
        a.close()
        b.close()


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
                # the UPF gives up a PFCP association whose heartbeats are not answered; the tests above wait for long without the answers of this one
                H.U.restart()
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
