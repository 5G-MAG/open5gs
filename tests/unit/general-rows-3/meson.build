# Unit tests of the rows of board 84 (open5gs, the UDM and the SMF on the multicast branch); each test carries the id of its row in
# its name.

udm_mbs_data_rows_unit_exe = executable('udm-mbs-data-rows',
    sources : files('udm-mbs-data-rows-test.c'),
    include_directories : include_directories('../../../src/udm'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudm_dep)
test('udm-mbs-data-rows', udm_mbs_data_rows_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_operations_rows_unit_exe = executable('smf-mbs-operations-rows',
    sources : files('smf-mbs-operations-rows-test.c'),
    include_directories : include_directories('../../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libsmf_dep)
test('smf-mbs-operations-rows', smf_mbs_operations_rows_unit_exe, is_parallel : false, suite: 'unit')
