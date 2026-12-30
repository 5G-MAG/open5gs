# Unit tests whose names carry the ids of the requirement rows they prove (MB-UPF, UPF, NRF, UDM, UDR, CHF and SMF rows).

mbs_types_unit_exe = executable('mbs-types',
    sources : files('mbs-types-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('mbs-types', mbs_types_unit_exe, is_parallel : false, suite: 'unit')

pfcp_apply_action_unit_exe = executable('pfcp-apply-action',
    sources : files('pfcp-apply-action-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-apply-action', pfcp_apply_action_unit_exe, is_parallel : false, suite: 'unit')

nef_any_ue_unit_exe = executable('nef-any-ue',
    sources : files('nef-any-ue-test.c'),
    include_directories : include_directories('../../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libnef_dep)

test('nef-any-ue', nef_any_ue_unit_exe, is_parallel : false, suite: 'unit')

amf_dereg_type_unit_exe = executable('amf-dereg-type',
    sources : files('amf-dereg-type-test.c'),
    include_directories : include_directories('../../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-dereg-type', amf_dereg_type_unit_exe, is_parallel : false, suite: 'unit')
