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
