"""PFCP-level tests of the CN-TL of the UPF (TS 29.244 V19.6.0 clause 5.26A.1, TS 29.585 V19.0.0): the SMF/CUC asks for the End Station parameters with a
Get Request in the TL-Container of the PFCP Session Establishment Request and configures a TN stream with a Set Request in the TL-Container of a PFCP
Session Modification Request; the UPF answers in the TL-Container of the response.

Cases of board 84: abb3d357014c (the InterfaceConfiguration of the Status group that the SMF/CUC gives to the CN-TL, which is tested at the SMF in
tests/unit/smf-tsn-cuc-test.c; the CN-TL that takes it is this one).

Runs on the harness of n4mb_test.py: open5gs-upfd on 127.0.0.31 in the private network namespace of run.sh, the SMF/CUC side played by this script.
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
T_TL_CONTAINER, T_FTEID, T_PDN_TYPE = 336, 21, 113
FILTER = sys.argv[2:]
TESTS = []

TSN_CONFIG = ("  tsn:\n    interface:\n      - mac: 02:00:00:00:00:01\n        name: eth0\n      - mac: 02:00:00:00:00:02\n"
              "    vlan_tag_capable: true\n    buffer_ms: 5\n")
ITF1 = bytes.fromhex('020000000001')
ITF2 = bytes.fromhex('020000000002')
UNKNOWN_ITF = bytes.fromhex('02ffffffffff')
STREAM_MAC = bytes.fromhex('021122334455')


def test(f):
    TESTS.append(f)
    return f


# ---- the messages of TS 29.585 ---------------------------------------------------------------------------------------------------

def tl_ie(t, v):
    return struct.pack('>HH', t, len(v)) + v


def tl_message(mtype, seq, *ies):
    return bytes([0x20, mtype]) + seq.to_bytes(3, 'big') + b'\x00\x00\x00' + b''.join(ies)


def tl_parse(data):
    """The type, the sequence number and the IEs (type, value) of a message of the protocol."""
    assert data[0] >> 5 == 1, 'version %d' % (data[0] >> 5)
    ies, pos = [], 8
    while pos < len(data):
        t, n = struct.unpack('>HH', data[pos:pos + 4])
        ies.append((t, data[pos + 4:pos + 4 + n]))
        pos += 4 + n
    return data[1], int.from_bytes(data[2:5], 'big'), ies


def get_request(requested=0x03, seq=1):
    return tl_message(1, seq, tl_ie(2, bytes([requested])))


def add_stream(interface, unique_id=1, seq=2, vlan=True):
    stream_id = tl_ie(10, STREAM_MAC + struct.pack('>H', unique_id))
    spec = tl_ie(8, tl_ie(15, b'\x02' + socket.inet_aton('10.45.0.2')))
    itf = tl_ie(3, interface + b'\x00')
    config = tl_ie(17, tl_ie(13, bytes.fromhex('020000000003')) + (tl_ie(14, bytes([0xc0, 100])) if vlan else b'') +
                   tl_ie(9, struct.pack('>I', 5000)))
    return tl_message(3, seq, tl_ie(5, stream_id + spec + itf + config))


def delete_stream(unique_id=1, seq=3):
    return tl_message(3, seq, tl_ie(7, tl_ie(10, STREAM_MAC + struct.pack('>H', unique_id))))


def container_of(r):
    for t, v in r['ies']:
        if t == T_TL_CONTAINER:
            return v
    return None


def establish(cp_seid, container=None):
    ul = [ie(H.T_PDR_ID, struct.pack('>H', 1)), ie(H.T_PRECEDENCE, struct.pack('>I', 100)),
          ie(H.T_PDI, [ie(H.T_SRC_IF, b'\x00'), ie(T_FTEID, b'\x05')]), ie(H.T_FAR_ID, struct.pack('>I', 1))]
    far = ie(H.T_CREATE_FAR, [ie(H.T_FAR_ID, struct.pack('>I', 1)), ie(H.T_APPLY, struct.pack('>H', 0x0200)),
                              ie(4, [ie(H.T_DST_IF, b'\x01')])])
    ies = [H.node_id(), H.fseid(cp_seid), ie(H.T_CREATE_PDR, ul), far, ie(T_PDN_TYPE, b'\x01')]
    if container is not None:
        ies.append(ie(T_TL_CONTAINER, container))
    return H.U.establish(ies)


# ---- the tests ----------------------------------------------------------------------------------------------------------------

# TS 29.244 V19.6.0 clause 5.26A.1: “A UPF that supports the TSN Talker and Listener (TL) functionality (i.e. that implements the CN-TL) shall set the CN-TL flag in the UP Function Features IE (see clause 8.2.25).”
@test
def t_tl_a_upf_without_the_function_has_no_cn_tl_feature_and_does_not_answer():
    ies = dict(H.parse_ies(H.U.assoc_rsp[8:]))
    features = ies[43]
    assert len(features) >= 9 and not features[8] & 0x02, 'the UPF without upf.tsn has the CN-TL flag (octet 13 is %#x)' % features[8]
    r = establish(0xe001, get_request())
    s = H.accepted(r, 'the session')
    try:
        assert container_of(r) is None, 'a UPF that is no CN-TL answers a Get Request'
    finally:
        H.U.delete(s)


@test
def t_tl_the_upf_with_the_function_has_the_cn_tl_feature():
    H.U.restart(extra_upf=TSN_CONFIG)
    ies = dict(H.parse_ies(H.U.assoc_rsp[8:]))
    features = ies[43]
    assert features[8] & 0x02, 'octet 13 of the UP Function Features is %#x: the CN-TL flag (bit 2) is not set' % features[8]


# TS 29.585 V19.0.0 clause 5.2.1.3: “report the list of its interfaces in Interface ID IE(s) of the Get Response message, if the ITF ID bit was set to 1 in the Requested ES Parameters IE in the Get Request message;”
# TS 29.585 V19.0.0 clause 5.2.1.3: “report the network capabilities of its interfaces in the Interface Capabilities IE, if the ITF CAP bit was set to 1 in the Requested ES Parameters IE in the Get Request message; and”
@test
def t_tl_a_get_request_in_the_establishment_gets_the_interfaces_and_the_capabilities():
    r = establish(0xe011, get_request(0x03, seq=0x010203))
    s = H.accepted(r, 'the session')
    try:
        c = container_of(r)
        assert c is not None, 'no TL-Container in the Session Establishment Response'
        mtype, seq, ies = tl_parse(c)
        assert mtype == 2 and seq == 0x010203, 'the answer is type %d with the sequence number %#x' % (mtype, seq)
        d = {}
        for t, v in ies:
            d.setdefault(t, []).append(v)
        assert d[1] == [b'\x01'], 'cause %s' % d[1]
        assert len(d[3]) == 2 and d[3][0] == ITF1 + b'\x04eth0' and d[3][1] == ITF2 + b'\x00', 'Interface IDs %s' % d[3]
        assert d[4] == [b'\x03\x00\x05'], 'Interface Capabilities %s' % d[4]
        # only the Interface IDs when only they are asked
        r2 = establish(0xe012, get_request(0x01))
        s2 = H.accepted(r2, 'the second session')
        _, _, ies2 = tl_parse(container_of(r2))
        assert 4 not in [t for t, v in ies2] and 3 in [t for t, v in ies2], 'the Get Response has %s' % [t for t, v in ies2]
        H.U.delete(s2)
    finally:
        H.U.delete(s)


# TS 29.585 V19.0.0 clause 5.2.2.3: “store and attempt to apply the new TN stream configuration, for the TN stream configuration requested to be added;”
# TS 29.585 V19.0.0 clause 5.2.2.3: “delete the TN stream configuration, for the TN stream configuration requested to be deleted;”
# TS 29.585 V19.0.0 clause 8.2.2: “This cause shall be used to indicate that an Interface ID received in a Set Request to configure a new TN stream is not available at the AN-TL/CN-TL.”
@test
def t_tl_a_set_request_in_a_modification_adds_and_deletes_a_stream():
    r = establish(0xe021)
    s = H.accepted(r, 'the session')
    try:
        assert container_of(r) is None, 'a TL-Container without a Get Request'

        def set_request(message):
            m = H.modify(s, ie(T_TL_CONTAINER, message))
            assert m and H.cause(m) == H.CAUSE_ACCEPTED, 'modification: %s' % (H.cause(m) if m else None)
            c = [v for t, v in m['ies'] if t == T_TL_CONTAINER]
            assert len(c) == 1, 'no Set Response in the Session Modification Response'
            mtype, seq, ies = tl_parse(c[0])
            assert mtype == 4, 'the answer is type %d' % mtype
            return seq, dict(ies)[1][0]

        assert set_request(add_stream(ITF1, seq=0x0a0b0c)) == (0x0a0b0c, 1), 'adding a stream'
        assert set_request(add_stream(ITF1, unique_id=2, seq=5, vlan=False)) == (5, 1), 'adding a second stream'
        assert set_request(add_stream(UNKNOWN_ITF, unique_id=3, seq=6)) == (6, 72), 'a stream for an interface of no CN-TL'
        assert set_request(delete_stream(1, seq=7)) == (7, 1), 'deleting a stream'
        # a Delete followed by an Add changes a stream
        both = tl_message(3, 8, tl_ie(7, tl_ie(10, STREAM_MAC + struct.pack('>H', 2))), add_stream(ITF2, unique_id=2, seq=8)[8:])
        assert set_request(both) == (8, 1), 'a Delete and an Add'
    finally:
        H.U.delete(s)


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
