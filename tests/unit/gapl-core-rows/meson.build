# Unit tests whose names carry the ids of the requirement rows they prove (the o5gs core gap lane of 2026-12-30).

nrf_discovery_rows_unit_exe = executable('nrf-discovery-rows',
    sources : files('nrf-discovery-rows-test.c'),
    include_directories : include_directories('../../../src/nrf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_sbi_server_from_stream'],
    dependencies : libnrf_dep)

test('nrf-discovery-rows', nrf_discovery_rows_unit_exe, is_parallel : false, suite: 'unit')

nrf_plmnlist_patch_unit_exe = executable('nrf-plmnlist-patch',
    sources : files('nrf-plmnlist-patch-test.c'),
    include_directories : include_directories('../../../src/nrf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error'],
    dependencies : libnrf_dep)

test('nrf-plmnlist-patch', nrf_plmnlist_patch_unit_exe, is_parallel : false, suite: 'unit')
