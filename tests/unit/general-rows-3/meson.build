# Unit tests of the rows of board 84 (open5gs, the northbound APIs of the NEF and the rows of the network functions around the
# MB-SMF); each test carries the id of its row in its name.

nef_api_rows_unit_exe = executable('nef-api-rows',
    sources : files('nef-api-rows-test.c', '../nef-rows-harness.c'),
    include_directories : [include_directories('../../../src/nef'), include_directories('..')],
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)
test('nef-api-rows', nef_api_rows_unit_exe, is_parallel : false, suite: 'unit')
