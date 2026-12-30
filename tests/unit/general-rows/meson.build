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
