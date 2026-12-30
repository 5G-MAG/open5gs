# Unit tests whose names carry the ids of the requirement rows they prove (rows of general scope, fourth chunk: the information
# elements of the N4mb interface of the MB-UPF, the Nmbsmf_MBSSession API and the data types of the MB-SMF).

pfcp_ie_rows_unit_exe = executable('pfcp-ie-rows',
    sources : files('pfcp-ie-rows-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-ie-rows', pfcp_ie_rows_unit_exe, is_parallel : false, suite: 'unit')

smf_nmbsmf_type_rows_unit_exe = executable('smf-nmbsmf-type-rows',
    sources : files('smf-nmbsmf-type-rows-test.c'),
    include_directories : include_directories('../../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_pfcp_xact_local_create',
                 '-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=smf_mbs_nrf_session_created',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libsmf_dep)

test('smf-nmbsmf-type-rows', smf_nmbsmf_type_rows_unit_exe, is_parallel : false, suite: 'unit')
