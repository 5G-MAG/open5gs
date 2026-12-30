# Unit tests whose names carry the ids of the requirement rows they prove (rows of general scope or that name several functions).

nef_groupmsg_rows_unit_exe = executable('nef-groupmsg-rows',
    sources : files('nef-groupmsg-rows-test.c'),
    include_directories : include_directories('../../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_server_uri',
                 '-Wl,--wrap=nef_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libnef_dep)

test('nef-groupmsg-rows', nef_groupmsg_rows_unit_exe, is_parallel : false, suite: 'unit')

nef_relay_rows_unit_exe = executable('nef-relay-rows',
    sources : files('nef-relay-rows-test.c'),
    include_directories : include_directories('../../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_server_uri',
                 '-Wl,--wrap=nef_sbi_discover_and_send'],
    dependencies : libnef_dep)

test('nef-relay-rows', nef_relay_rows_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_comm_rows_unit_exe = executable('smf-mbs-comm-rows',
    sources : files('smf-mbs-comm-rows-test.c'),
    include_directories : include_directories('../../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_discover_and_send'],
    dependencies : libsmf_dep)

test('smf-mbs-comm-rows', smf_mbs_comm_rows_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_comm_rows_unit_exe = executable('amf-mbs-comm-rows',
    sources : files('amf-mbs-comm-rows-test.c'),
    include_directories : include_directories('../../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libamf_dep)

test('amf-mbs-comm-rows', amf_mbs_comm_rows_unit_exe, is_parallel : false, suite: 'unit')

nef_extra_rows_unit_exe = executable('nef-extra-rows',
    sources : files('nef-extra-rows-test.c', '../nef-rows-harness.c'),
    include_directories : [include_directories('../../../src/nef'), include_directories('..')],
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-extra-rows', nef_extra_rows_unit_exe, is_parallel : false, suite: 'unit')

openapi_enum_rows_unit_exe = executable('openapi-enum-rows',
    sources : files('openapi-enum-rows-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('openapi-enum-rows', openapi_enum_rows_unit_exe, is_parallel : false, suite: 'unit')
