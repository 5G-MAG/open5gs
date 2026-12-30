"""PFCP-level tests of the UPF and the MB-UPF in front of an (MB-)SMF set with one PFCP association per (MB-)SMF (the MPAS feature, TS 29.244
V19.6.0 clause 5.22.3): the PFCP Association Update Request that moves the SMF Set ID and gives the alternative PFCP entities, and the PFCP
sessions that go to another (MB-)SMF of the set when an association is released or its (MB-)SMF is lost.

Cases of board 84: f4e4819d6d48 and 4363529bb324 (the requirements of clause 5.22 apply to the MB-SMF and the MB-UPF, and to the combined
SMF/MB-SMF and UPF/MB-UPF, which the UPF treats as one: the PFCP associations and the PFCP sessions of the SMF and of the MB-SMF are the same
objects).

Runs on the harness of n4mb_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the (MB-)SMFs played by this script
(the first one is the harness's own, at 127.0.0.77, the others are Cp objects with their own address and socket).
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
FILTER = sys.argv[2:]
TESTS = []

SET_A = H.SET_ID
SET_B = 'otherset.example.org'
# one set for each test: the associations of an earlier test stay in the UPF, and they would be taken for other (MB-)SMFs of a set that is shared
SET_SOLO, SET_MOVE, SET_PREF, SET_LOST, SET_LOSTREL = ('solo.example.org', 'move.example.org', 'pref.example.org', 'lost.example.org', 'lostrel.example.org')
T_ALT_SMF = 178
ASSOC_UPDATE_REQ, ASSOC_UPDATE_RSP, ASSOC_RELEASE_REQ, ASSOC_RELEASE_RSP = 7, 8, 9, 10
SESSION_REPORT_REQ, SESSION_REPORT_RSP = 56, 57
T_OLD_CP_F_SEID, T_SMF_CHANGE_REASON = 57, 382        # the Old CP F-SEID is an F-SEID IE (clause 8.2.37) of the request
UISR = 0x40


def test(f):
    TESTS.append(f)
    return f


def alternative(addr, ppe=False):
    """An Alternative SMF IP Address IE (clause 8.2.129): the V4 flag (bit 2) and the PPE flag (bit 3), the address."""
    return ie(T_ALT_SMF, bytes([0x02 | (0x04 if ppe else 0)]) + socket.inet_aton(addr))


def association_update(cp, set_id=None, alternatives=()):
    """A PFCP Association Update Request of the (MB-)SMF cp: the SMF Set ID and the Alternative SMF IP Address IEs it gives."""
    body = H.node_id_at(cp.addr)
    if set_id:
        body += ie(H.T_SMF_SET_ID, b'\x00' + H.fqdn(set_id))
    body += b''.join(alternatives)
    r = cp.xchg(H.msg(ASSOC_UPDATE_REQ, cp.nextseq(), body))
    assert r, 'no response to the Association Update Request'
    return dict(type=r[0][1], ies=H.parse_ies(r[0][8:]))


def association_release(cp):
    body = H.node_id_at(cp.addr)
    r = cp.xchg(H.msg(ASSOC_RELEASE_REQ, cp.nextseq(), body))
    assert r, 'no response to the Association Release Request'
    return dict(type=r[0][1], ies=H.parse_ies(r[0][8:]))


class Owner:
    """An (MB-)SMF with its own association (a Cp) that controls an MBS session: the Node ID and the CP F-SEID are its own."""
    def __init__(self, addr, cp_seid, set_id=SET_A):
        self.cp = H.Cp(addr, set_id)
        self.addr = addr
        self.cp_seid = cp_seid
        ies = [H.node_id_at(addr), H.fseid_at(cp_seid, addr)] + H.mc_request(cp_seid, b'\x02' + H.V4G, None)[2:]
        r = self.cp.request(50, ies)
        assert r and H.cause(r) == H.CAUSE_ACCEPTED, 'the session of %s: %s' % (addr, r and H.cause(r))
        self.upf_seid = H.upf_seid(r)


def move_received(cp, timeout):
    """Waits for the Session Report Request that moves a session to the (MB-)SMF cp, answers it with the CP F-SEID that the (MB-)SMF assigns
    (its address, the SEID given), and returns the header SEID and the IEs. None if none came."""
    end = time.time() + timeout
    cp.sock.settimeout(0.3)
    try:
        while time.time() < end:
            try:
                d, addr = cp.sock.recvfrom(65535)
            except socket.timeout:
                continue
            if d[1] == 1:
                cp.sock.sendto(H.msg(2, int.from_bytes(d[4:7], 'big'), ie(96, struct.pack('>I', 3900000000))), addr)
                continue
            if d[1] != SESSION_REPORT_REQ:
                continue
            seid_h = struct.unpack('>Q', d[4:12])[0]
            ies = H.parse_ies(d[16:])
            return seid_h, ies, d, addr
        return None
    finally:
        cp.sock.settimeout(2.0)


def answer_move(cp, received, upf_seid, new_cp_seid):
    seid_h, ies, d, addr = received
    body = ie(H.T_CAUSE, b'\x01') + H.fseid_at(new_cp_seid, cp.addr)
    cp.sock.sendto(H.msg(SESSION_REPORT_RSP, int.from_bytes(d[12:15], 'big'), body, seid=upf_seid), addr)


def old_cp_f_seid(ies):
    v = dict(ies)[T_OLD_CP_F_SEID]
    return struct.unpack('>Q', v[1:9])[0], v


# ---- the tests ----------------------------------------------------------------------------------------------------------------

# TS 29.244 V19.6.0 clause 5.22.3: “When the UPF receives a PFCP Association Update Request message containing a new SMF Set ID, the UPF shall maintain the existing PFCP sessions served by this SMF and use the new SMF Set ID of the SMF if the UPF needs to later reselect a different SMF instance for these PFCP sessions (as defined in step 6).”
@test
def t_ss_an_association_update_moves_the_smf_set_id_and_keeps_the_sessions():
    H.set_association(SET_A)
    r = H.U.establish(H.mc_request(0xd501, b'\x02' + H.V4G, None))
    s = H.accepted(r, 'the session of the first (MB-)SMF')
    cp2 = H.Cp('127.0.0.78', SET_A)
    try:
        takeover = [H.node_id_at('127.0.0.78'), H.fseid_at(0xd502, '127.0.0.78')]
        u = association_update(cp2, set_id=SET_B)
        assert u['type'] == ASSOC_UPDATE_RSP and H.cause({'ies': u['ies']}) == H.CAUSE_ACCEPTED, 'update: %s' % u
        assert 43 in dict(u['ies']), 'the Association Update Response has no UP Function Features'
        # cp2 is in another set now: it cannot take the session over
        m = cp2.request(H.MODIFICATION_REQUEST, takeover, seid=s)
        assert m and H.cause(m) == H.CAUSE_REJECTED and H.offending(m) == H.T_NODE_ID, 'a takeover from another set: %s' % m
        # the session is still there, for the first (MB-)SMF
        assert H.U.delete(s) is not None
        r = H.U.establish(H.mc_request(0xd503, b'\x02' + H.V4G, None))
        s = H.accepted(r, 'the session of the first (MB-)SMF again')
        u = association_update(cp2, set_id=SET_A)
        assert H.cause({'ies': u['ies']}) == H.CAUSE_ACCEPTED
        m = cp2.request(H.MODIFICATION_REQUEST, takeover, seid=s)
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'a takeover from the set it moved back to: %s' % m
    finally:
        cp2.close()
        H.set_association(None)
        H.U.delete(s)
        H.U.sock.settimeout(2.0)


# TS 29.244 V19.6.0 clause 6.2.8.3: “shall delete all the PFCP sessions related to that PFCP association locally, unless the MPAS feature (clause 5.22.3) is used and there is at least another PFCP association remaining established between the UPF and any SMF of the SMF set;”
# TS 29.244 V19.6.0 clause 6.2.8.3: “shall send a PFCP Association Release Response with a successful cause.”
@test
def t_ss_an_association_release_without_another_smf_of_the_set_deletes_the_sessions():
    a = Owner('127.0.0.81', 0xd601, SET_SOLO)
    try:
        r = association_release(a.cp)
        assert r['type'] == ASSOC_RELEASE_RSP and H.cause({'ies': r['ies']}) == H.CAUSE_ACCEPTED, 'release: %s' % r
        m = H.U.delete(a.upf_seid)
        assert m and H.cause(m) == 65, 'the session of the released association is still there: cause %s (65: session context not found)' % H.cause(m)
    finally:
        a.cp.close()


# TS 29.244 V19.6.0 clause 5.22.3: “If so, the UPF shall move such PFCP sessions towards other SMF(s) of the SMF set (as described in this clause and clause 5.22.4).”
# TS 29.244 V19.6.0 clause 5.22.3: “When sending the request to the new entity, the UPF shall set the SEID field to zero in the PFCP header of the PFCP request and include the CP F-SEID assigned by the previous SMF in the request.”
# TS 29.244 V19.6.0 clause 5.22.3: “the UPF shall set Report Type to the "UISR" if:”
@test
def t_ss_an_association_release_moves_the_sessions_to_another_smf_of_the_set():
    a = Owner('127.0.0.82', 0xd701, SET_MOVE)
    b = H.Cp('127.0.0.83', SET_MOVE)
    try:
        r = association_release(a.cp)
        assert r['type'] == ASSOC_RELEASE_RSP and H.cause({'ies': r['ies']}) == H.CAUSE_ACCEPTED
        got = move_received(b, 3)
        assert got is not None, 'no Session Report Request at the other (MB-)SMF of the set'
        seid_h, ies, d, addr = got
        assert seid_h == 0, 'the SEID of the header is 0x%x, not zero' % seid_h
        assert dict(ies)[H.T_REPORT_TYPE] == bytes([UISR]), 'the Report Type is %s, not UISR' % dict(ies)[H.T_REPORT_TYPE].hex()
        assert old_cp_f_seid(ies)[0] == 0xd701, 'the Old CP F-SEID has the SEID 0x%x' % old_cp_f_seid(ies)[0]
        assert T_SMF_CHANGE_REASON not in dict(ies), 'a release is for none of the reasons of the SMF Change Reason'
        answer_move(b, got, a.upf_seid, 0xd702)
        time.sleep(0.3)
        # the session is controlled by the other (MB-)SMF now: what the UPF reports of it goes there, with its SEID
        m = b.request(H.MODIFICATION_REQUEST, [ie(H.T_UP_INACT, struct.pack('>I', 1))], seid=a.upf_seid)
        assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'modification: %s' % m
        rep = b.report(a.upf_seid, 8)
        assert rep is not None, 'no report to the (MB-)SMF that took the session over'
        assert rep[0] == 0xd702, 'the report has the SEID 0x%x, the new CP F-SEID is 0xd702' % rep[0]
        d = b.request(54, [], seid=a.upf_seid)
        assert d and H.cause(d) == H.CAUSE_ACCEPTED, 'deletion: %s' % d
    finally:
        a.cp.close()
        b.close()


# TS 29.244 V19.6.0 clause 5.22.3: “Those Alternative SMF IP Address IE(s) with the PPE flag set to "1" are alternative PFCP entities that the UPF shall select preferably when such reselection is required as specified in the following bullet 6.”
@test
def t_ss_the_preferred_alternative_smf_gets_the_session():
    a = Owner('127.0.0.84', 0xd801, SET_PREF)
    b = H.Cp('127.0.0.85', SET_PREF)
    c = H.Cp('127.0.0.86', SET_PREF)
    try:
        u = association_update(a.cp, alternatives=[alternative('127.0.0.85'), alternative('127.0.0.86', ppe=True)])
        assert H.cause({'ies': u['ies']}) == H.CAUSE_ACCEPTED
        association_release(a.cp)
        got_c = move_received(c, 3)
        assert got_c is not None, 'the (MB-)SMF at the preferred alternative address did not get the session'
        answer_move(c, got_c, a.upf_seid, 0xd802)
        assert move_received(b, 1) is None, 'the other alternative got the session as well'
        assert b.request(54, [], seid=a.upf_seid) is not None
    finally:
        a.cp.close()
        b.close()
        c.close()


# TS 29.244 V19.6.0 clause 5.22.3: “The UPF may also include the SMF Change Reason IE to indicate the reason for SMF change, e.g. "move the PFCP session due to the SMF not responding", "move the PFCP session due to the SMF failure", "move the PFCP session instructed by the SMF in a PFCP Session Set Modification Request".”
# TS 29.244 V19.6.0 clause 5.22.3: “The UPF shall trigger the SMF restoration procedures for an SMF in a SMF set specified in clause 4.4 of TS 23.527 [40] for a PFCP session that can be controlled by different SMFs of an SMF set when a heartbeat failure is detected.”
@test
def t_ss_an_smf_that_does_not_answer_its_heartbeats_has_its_sessions_moved():
    a = Owner('127.0.0.87', 0xd901, SET_LOST)          # from now on it does not answer
    b = H.Cp('127.0.0.88', SET_LOST)
    try:
        got = move_received(b, 40)
        assert got is not None, 'no Session Report Request after the heartbeats of the (MB-)SMF failed'
        seid_h, ies, d, addr = got
        assert seid_h == 0 and dict(ies)[H.T_REPORT_TYPE] == bytes([UISR])
        assert old_cp_f_seid(ies)[0] == 0xd901
        assert dict(ies)[T_SMF_CHANGE_REASON] == b'\x01', 'the SMF Change Reason is %s, not MPSNR' % dict(ies).get(T_SMF_CHANGE_REASON)
        answer_move(b, got, a.upf_seid, 0xd902)
        assert b.request(54, [], seid=a.upf_seid) is not None
    finally:
        a.cp.close()
        b.close()


# TS 29.244 V19.6.0 clause 6.2.8.3: “The UP function always accepts a PFCP Association Release Request.”
# TS 29.244 V19.6.0 clause 6.2.8.3: “shall delete all the PFCP sessions related to that PFCP association locally, unless the MPAS feature (clause 5.22.3) is used and there is at least another PFCP association remaining established between the UPF and any SMF of the SMF set;”
@test
def t_ss_an_association_release_of_an_smf_whose_heartbeats_failed_deletes_the_sessions():
    a = Owner('127.0.0.89', 0xda01, SET_LOSTREL)       # the only (MB-)SMF of its set, from now on it does not answer
    try:
        time.sleep(40)                                  # the UPF has lost it by then: its sessions wait for it
        r = association_release(a.cp)
        assert r['type'] == ASSOC_RELEASE_RSP and H.cause({'ies': r['ies']}) == H.CAUSE_ACCEPTED, 'release: %s' % r
        H.set_association(None)                         # the harness's own (MB-)SMF did not answer for 40 s either
        m = H.U.delete(a.upf_seid)
        assert m and H.cause(m) == 65, 'the session of the released association is still there: cause %s (65: session context not found)' % H.cause(m)
    finally:
        a.cp.close()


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
